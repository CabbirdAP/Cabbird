#include "cabbird/plugin_support/world_hud.hpp"
#include "egg_guide.hpp"
#include "egg_options.hpp"
#include <atomic>
#include <map>
#include <memory>

namespace {
using namespace cabbird::plugins;
using namespace cabbird::plugins::world_hud;

constexpr auto kEggRow = "Azur.Gameplay.Table.TDPetEgg";
constexpr auto kEggTable = "Azur.Gameplay.Table.TDPetEggTable";
constexpr auto kSpawnerRow = "Azur.Gameplay.Table.TDWorldSpawner";
constexpr auto kPetRow = "Azur.Gameplay.Table.TDPet";

constexpr bool SpeciesItem(std::int32_t id) {
    // The species list has a gap at 551125 in both catalogues.
    return id >= 551100 && id <= 551136 && id != 551125;
}

enum class EggGroup { rare, element, region, species, unknown };
struct EggKind { EggGroup group; int index; };

// CN/JP world_reborn_action and world_spawner list the same egg families on both maps.
// Match the spawn IDs: the two fire eggs have identical names and some items share models.
constexpr EggKind EggCategory(std::int32_t spawner) {
    if (SpeciesItem(spawner)) return {EggGroup::species, spawner - 551100};
    // Fire, water, ice, wind, wood, earth, thunder, light and dark, including the
    // fixed spawners that call the wood and earth elements grass and soil.
    for (const int first : {550003, 550020, 552002})
        if (spawner >= first && spawner < first + 9) return {EggGroup::element, spawner - first};
    switch (spawner) {
    case 550012: case 550029: return {EggGroup::rare, 0};
    case 550013: case 550030: return {EggGroup::rare, 1};
    case 550014: case 550031: return {EggGroup::rare, 2};
    case 550015: case 550032: return {EggGroup::rare, 3};
    case 550016: case 550033: return {EggGroup::rare, 4};
    case 550017: case 550034: return {EggGroup::rare, 5};
    case 550001: return {EggGroup::region, 0};
    case 550002: return {EggGroup::region, 1};
    case 550018: return {EggGroup::region, 2};
    case 550019: return {EggGroup::region, 3};
    case 552012: return {EggGroup::species, 6};
    case 552013: return {EggGroup::species, 12};
    default: return {EggGroup::unknown, 0};
    }
}

constexpr bool MatchesResource(std::int32_t spawner, std::int32_t resource) {
    // world_spawner gives fixed map eggs their own IDs, separate from the item.
    if (spawner == 552012) return resource == 551106;
    if (spawner == 552013) return resource == 551112;
    if (spawner >= 552002 && spawner <= 552010) return resource == 551001 + (spawner - 552002);
    return spawner == resource;
}

bool AllEggs(const egg_hud::Options::Settings& settings) {
    using egg_hud::Options;
    return settings.rare == Options::allRare && settings.element == Options::allElement &&
           settings.region == Options::allRegion && settings.species == Options::allSpecies;
}

bool MatchesEgg(const egg_hud::Options::Settings& settings, EggKind kind) {
    switch (kind.group) {
    case EggGroup::rare: return (settings.rare & (1 << kind.index)) != 0;
    case EggGroup::element: return (settings.element & (1 << kind.index)) != 0;
    // Both regions share the ordinary/rare selection, but keep their own inventory names.
    case EggGroup::region: return (settings.region & (1 << (kind.index & 1))) != 0;
    case EggGroup::species: return (settings.species & (std::uint64_t{1} << kind.index)) != 0;
    default: return false;
    }
}

struct Style { std::string name; int quality{}; bool special{}; std::string icon; std::int32_t spawner{}; };
struct EggTemplate { int quality{}, element{}, pet{}; std::string icon, name; };

// Localized spawn labels in world_spawner, including the JP separator and notes.
struct EggLabel {
    std::string_view suffix, shortName;
    bool element{};
};

std::string_view WithoutNote(std::string_view value) {
    return TrimEgg(value.substr(0, std::min(value.find('('), value.find("\uff08"))));
}

EggLabel ParseEggLabel(std::string_view name) {
    using namespace std::string_view_literals;
    for (auto word : {"\u5947\u6ce2\u86cb"sv, "\u30ad\u30dc\u306e\u30bf\u30de\u30b4"sv}) {
        const auto marker = name.find(word);
        if (marker == name.npos) continue;
        auto tail = TrimEgg(name.substr(marker + word.size()));
        for (auto sep : {"-"sv, "\uff0d"sv, "\u2014"sv, "\u30fb"sv}) {
            if (!tail.starts_with(sep)) continue;
            tail.remove_prefix(sep.size());
            tail = WithoutNote(tail);
            auto shortName = tail;
            for (auto end : {"\u7684\u86cb"sv, "\u86cb"sv}) {
                if (shortName.ends_with(end)) { shortName.remove_suffix(end.size()); break; }
            }
            auto attribute = shortName;
            for (auto end : {"\u5c5e\u6027"sv, "\u5c6c\u6027"sv}) {
                if (attribute.ends_with(end)) { attribute.remove_suffix(end.size()); break; }
            }
            constexpr std::array elements{"\u6c34"sv,"\u706b"sv,"\u6697"sv,"\u51b0"sv,"\u98ce"sv,"\u98a8"sv,
                "\u6728"sv,"\u8349"sv,"\u5730"sv,"\u571f"sv,"\u96f7"sv,"\u5149"sv,"\u95c7"sv,"\u6c37"sv};
            return {tail, shortName, std::find(elements.begin(), elements.end(), attribute) != elements.end()};
        }
    }
    return {};
}

class EggHud final {
public:
    static constexpr auto pluginId = "cabbird.egg-hud";
    static constexpr auto title = "Wild Egg HUD";
    static constexpr auto version = "1.0.3";
    static constexpr std::array kinds{"KiboEgg"};
    static constexpr auto interval = std::chrono::milliseconds(900);
    static constexpr float defaultRange = 5000, maxRange = egg_hud::Options::maxRange;
    static constexpr bool uniqueSpecies = false;

    static std::string Title(const cabbird::sdk::Localizer& text) { return text.Text("window.title", "Wild Egg HUD"); }
    void PrepareLabels(const cabbird::sdk::Localizer& text) { options_.PrepareLabels(text); }
    static void ExtendSchema(Json& schema) { egg_hud::Options::ExtendSchema(schema); }
    void LoadSettings(const Json& config) { options_.LoadSettings(config); }
    // Publish from the full scan, before applying distance, filters or locking.
    void PublishChoices(std::span<const Mark> marks, const cabbird::sdk::Localizer& text) {
        egg_hud::Choices choices;
        for (const auto& mark : marks) {
            const auto kind = EggCategory(mark.spawner);
            if (kind.group != EggGroup::species || choices.species.contains(kind.index)) continue;
            const auto name = SpeciesLabel(mark.name);
            if (!name.empty()) choices.species.emplace(kind.index,
                egg_hud::Options::SpeciesName(text, name) + "##species_" + std::to_string(kind.index));
        }
        if (choices_.load()->species != choices.species)
            choices_.store(std::make_shared<const egg_hud::Choices>(std::move(choices)));
    }
    bool DrawControls(const CabbirdUiServiceV1& ui, const cabbird::sdk::Localizer& text, bool hasIcons,
                      float& range, float& font, int& icons, int& names, int& debug, bool canAdvance) {
        return options_.DrawControls(ui, text, hasIcons, range, font, icons, names, debug, canAdvance, *choices_.load());
    }
    void SaveSettings(Json& config) const { options_.SaveSettings(config); }
    static std::string Summary(const cabbird::sdk::Localizer& text, const Display& display) {
        if (!display.records)
            return display.partial ? text.Text("scan.unavailable", "Could not verify all eggs on this map")
                                   : text.Text("scan.empty", "No confirmed eggs on this map");
        if (display.advanced)
            return Format(text, "scan.filtered", "In range: {0} / Matched: {1} / Marked: {2}",
                {std::to_string(display.inRange), std::to_string(display.matched), std::to_string(display.rows.size())});
        return Format(text, "scan.visible", "Active: {0} / Nearby: {1} / In range: {2} / Marked: {3}",
            {std::to_string(display.records), std::to_string(display.visibleEggs),
             std::to_string(display.inRange), std::to_string(display.rows.size())});
    }
    static std::uint32_t Color(const Mark& mark) {
        constexpr std::array<std::uint32_t, 7> color{0xffc2b5abu, 0xfff5f2f0u, 0xff94ed7au, 0xffffc46bu,
            0xffff94c7u, 0xff4dc4ffu, 0xff6b78ffu};
        return color[static_cast<std::size_t>(std::clamp(mark.quality, 0, 6))];
    }
    static std::string Caption(const cabbird::sdk::Localizer& text, const Mark& mark, double distance) {
        const auto metres = Number(std::floor(distance + 0.5), 0);
        return mark.estimated ? Format(text, "mark.map", "~{0}m", {metres})
                              : Format(text, "mark.live", "{0}m", {metres});
    }
    std::string NamedCaption(const cabbird::sdk::Localizer& text, const Mark& mark) const {
        const auto [group, index] = EggCategory(mark.spawner);
        std::string species;
        std::string_view name = mark.name;
        switch (group) {
        case EggGroup::rare: name = options_.Name(index); break;
        case EggGroup::element: name = options_.ElementName(index); break;
        case EggGroup::region: name = options_.RegionName(index); break;
        case EggGroup::species:
            species = egg_hud::Options::SpeciesName(text, SpeciesLabel(mark.name));
            name = species;
            break;
        default: break;
        }
        if (name.empty()) return mark.caption;
        return Format(text, "mark.named", "{0} · {1}", {name, mark.caption});
    }

    void ResetGuide() noexcept { guide_.Reset(); }
    std::span<const Candidate> Select(std::span<const Candidate> candidates, Display& display, std::int32_t scene,
                                      const CabbirdUnityPlayerSnapshotV1& player) {
        const auto settings = options_.Snapshot();
        display.advanced = settings.advanced != 0;
        if (settings != previous_) {
            previous_ = settings;
            ResetGuide();
        }
        if (!settings.advanced) return candidates;

        // The unfiltered span already has distance order and includes unrecognized eggs.
        if (!AllEggs(settings)) {
            matches_.clear();
            for (const auto& candidate : candidates)
                if (MatchesEgg(settings, EggCategory(candidate.mark->spawner))) matches_.push_back(candidate);
            candidates = matches_;
        }
        display.matched = candidates.size();
        if (settings.lock) return guide_.Select(candidates, scene, player, options_.TakeNext());
        return candidates;
    }

    void OnSceneChange() { nextUnits_ = {}; loaded_.clear(); current_ = last_ = {}; choices_.store(emptyChoices_); }
    void OnScanComplete() { last_ = std::exchange(current_, {}); }
    std::size_t VisibleCount() const { return last_; }
    std::string Statistics() const {
        return " loaded_eggs=" + std::to_string(last_);
    }

    // Loaded units may reach the scene before their map record is published.
    // The loaded-unit scan shares the same per-frame budget as the map lists.
    std::vector<std::int32_t> LoadedIds(Runtime& r, const Scene& scene, Clock::time_point now) {
        if (!scene.manager) return {};
        if (now < nextUnits_) return std::exchange(loaded_, {});
        nextUnits_ = now + std::chrono::milliseconds(2700);
        loaded_.clear();
        if (!scene.units) return {};
        // Dictionary keys are read from a stable snapshot per scan. This only
        // copies native integer IDs; engine objects never survive the callback.
        return CopyIds(r, Ref(r, scene.units, "get_Keys", "@ref"));
    }
    bool ReadLoaded(Runtime& r, const Scene& scene, std::vector<Mark>& pending, std::int32_t id,
                    std::int32_t kind, bool mapListed) {
        const auto egg = ReadWorldEgg(r, scene, id, kind, mapListed);
        if (!egg) return false;
        if (egg->visible) {
            loaded_.push_back(id);
            ++current_;
        }
        const auto& style = SpawnStyle(r, egg->spawner);
        pending.push_back({id, egg->position, style.name, 0, 0, style.quality, !egg->visible, style.special, style.icon});
        pending.back().spawner = style.spawner;
        return egg->visible;
    }

    bool Prepare(Runtime& r) {
        if (portraitsReady_) return true;
        constexpr auto petTable = "Azur.Gameplay.Table.TDPetTable";
        if (keys_.empty()) {
            const auto type = qualityReady_ ? petTable : kEggTable;
            keys_ = TableIds(r, type);
            if (keys_.empty()) return true;
        }
        const auto deadline = Clock::now() + std::chrono::microseconds(650);
        for (int rows{}; rows < 12 && cursor_ < keys_.size() && (!rows || Clock::now() < deadline); ++rows) {
            const auto id = keys_[cursor_++];
            if (qualityReady_) {
                auto* pet = TableRow(r, petTable, kPetRow, id);
                if (!pet || Get<int>(r, pet, "get_id") != id) continue;
                const auto name = Name(r, pet);
                const auto icon = IconPath(r, pet, "get_petIcon", "UI/Icon/Pet/");
                if (name.empty() || icon.empty()) continue;
                auto [found, inserted] = portraits_.try_emplace(name, icon);
                if (!inserted && found->second != icon) found->second.clear();
                continue;
            }
            auto* row = TableRow(r, kEggTable, kEggRow, id);
            if (!row || Get<std::int32_t>(r, row, "get_id") != id) continue;
            const auto item = Get<std::int32_t>(r, row, "get_worldItemId");
            if (item <= 0) continue;
            auto* possibilities = Ref(r, row, "get_petProb", "System.Collections.Generic.Dictionary<System.Int32,System.Int32>");
            int pet{};
            if (possibilities && Get<int>(r, possibilities, "get_Count") == 1) {
                const auto keys = r.Keys(possibilities, 1);
                if (!keys.empty()) pet = r.Value<int>(keys.front());
            }
            const auto rarity = Get<int>(r, row, "get_rarity");
            EggTemplate next{rarity >= 1 && rarity <= 6 ? rarity : 0, Get<int>(r, row, "get_element"), pet,
                IconPath(r, row, "get_eggImg", "UI/Icon/PetEgg/")};
            if (SpeciesItem(item)) next.name = Name(r, row);
            if (next.element > 0 && !next.icon.empty()) {
                auto [best, added] = elementIcons_.try_emplace(next.element, next);
                if (!added && std::tie(next.quality, next.icon) < std::tie(best->second.quality, best->second.icon))
                    best->second = next;
            }
            const auto [match, inserted] = templates_.try_emplace(item, next);
            if (!inserted) {
                auto& known = match->second;
                if (known.quality != next.quality) known.quality = 0;
                if (known.element != next.element) known.element = 0;
                if (known.pet != next.pet) known.pet = 0;
                if (known.icon != next.icon) known.icon.clear();
                if (known.name != next.name) known.name.clear();
            }
        }
        if (cursor_ == keys_.size()) {
            keys_.clear();
            cursor_ = 0;
            if (qualityReady_) portraitsReady_ = true;
            else qualityReady_ = true;
            styles_.clear();
        }
        return qualityReady_;
    }

private:
    // Keep inventory names, stripping placement notes from fallback spawner labels.
    static std::string_view SpeciesLabel(std::string_view name) {
        const auto label = ParseEggLabel(name);
        return label.suffix.empty() ? WithoutNote(name) : label.suffix;
    }

    egg_hud::Guide guide_;
    egg_hud::Options options_;
    const std::shared_ptr<const egg_hud::Choices> emptyChoices_{std::make_shared<const egg_hud::Choices>()};
    std::atomic<std::shared_ptr<const egg_hud::Choices>> choices_{emptyChoices_};
    egg_hud::Options::Settings previous_;
    std::vector<Candidate> matches_;
    int current_{}, last_{};
    const Style& SpawnStyle(Runtime& r, std::int32_t spawnerId) {
        auto style = styles_.find(spawnerId);
        if (style == styles_.end()) {
            Style next{};
            auto resourceId = spawnerId;
            if (spawnerId > 0) {
                auto* row = TableRow(r, "Azur.Gameplay.Table.TDWorldSpawnerTable", kSpawnerRow, spawnerId);
                if (row && Get<std::int32_t>(r, row, "get_id") == spawnerId) {
                    next.name = Name(r, row);
                    next.special = IsSpecialEgg(next.name);
                    resourceId = Get<std::int32_t>(r, row, "get_resourceId");
                    if (MatchesResource(spawnerId, resourceId)) next.spawner = spawnerId;
                }
            }
            const auto label = ParseEggLabel(next.name);
            if (!label.element && !label.suffix.empty() && portraitsReady_) {
                auto portrait = portraits_.find(label.suffix);
                if (portrait == portraits_.end()) portrait = portraits_.find(label.shortName);
                if (portrait != portraits_.end()) next.icon = portrait->second;
            }
            if (const auto found = templates_.find(resourceId); found != templates_.end()) {
                const auto& item = found->second;
                if (EggCategory(next.spawner).group == EggGroup::species && !item.name.empty()) next.name = item.name;
                next.quality = item.quality;
                if (label.suffix.empty() && item.pet > 0) {
                    auto* pet = TableRow(r, "Azur.Gameplay.Table.TDPetTable", kPetRow, item.pet);
                    if (pet && Get<std::int32_t>(r, pet, "get_id") == item.pet)
                        next.icon = IconPath(r, pet, "get_petIcon", "UI/Icon/Pet/");
                }
                if (next.icon.empty() && item.element > 0) next.icon = item.icon;
                if (const auto element = elementIcons_.find(item.element); next.icon.empty() && element != elementIcons_.end())
                    next.icon = element->second.icon;
            }
            style = styles_.emplace(spawnerId, std::move(next)).first;
        }
        return style->second;
    }


    std::unordered_map<std::int32_t, Style> styles_;
    std::unordered_map<std::int32_t, EggTemplate> templates_, elementIcons_;
    std::vector<int> keys_;
    std::vector<std::int32_t> loaded_;
    Clock::time_point nextUnits_{};
    std::size_t cursor_{};
    std::map<std::string, std::string, std::less<>> portraits_;
    bool qualityReady_{}, portraitsReady_{};
};
} // namespace

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1* descriptor) {
    return Plugin<EggHud>::Entry(descriptor);
}
