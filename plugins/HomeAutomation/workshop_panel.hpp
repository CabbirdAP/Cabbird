#pragma once

// Workshop tab: hatches eggs of the chosen kinds, cooks dishes and runs production across every
// processing building of the home.
// - Hatching keeps every hatch stake queue full with eggs of the chosen kinds (locked eggs are kept) and
//   collects finished hatches until stopped.
// - Cooking orders a number of dishes per recipe. Materials keep one quality (the game's own default set
//   for the chosen quality) unless the recipe has its own quality per material group.
// - Production: one table for the workbench, studio, furnace, smelter, tanning table, tannery and
//   weaving shop. Every product shows the stock and the recursive possible count; a
//   target walks the recipe down to raw materials, subtracts what the bag and the queues already
//   hold and orders the missing intermediates first. The old goods tab is merged in.
// The game work lives in workshop_native.hpp, the planning in produce_native.hpp.
// Runs still going when the game closes are saved with what they have left and picked up in the next session.
// Bind in Load, Draw in Render, Update and Cleanup in Game, Stop in Lifecycle.
#include "produce_native.hpp"
#include "ui_items.hpp"
#include "cabbird/plugin_support/spatial.hpp"
#include "cabbird/sdk/localization.hpp"
#include "cabbird/sdk/profile.hpp"
#include "cabbird/sdk/services/il2cpp.h"
#include "cabbird/sdk/services/ui_resources.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace cabbird::plugins::workshop {
using namespace std::chrono_literals;
using sdk::Localizer;
using sdk::StringView;

struct GroupQuality {
    int group{}, quality{};
    bool operator==(const GroupQuality&) const = default;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(GroupQuality, group, quality)
struct CookJob {
    int recipe{}, quality{1}, units{};
    int custom{0};                       // use the per-group qualities below
    std::vector<GroupQuality> groups;
    bool operator==(const CookJob&) const = default;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(CookJob, recipe, quality, units, custom, groups)
struct GoodsJob {
    int recipe{}, units{};
    bool operator==(const GoodsJob&) const = default;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(GoodsJob, recipe, units)
// Which alternative material of a recipe's material group the player picked.
struct ProduceChoice {
    int recipe{}, option{};
    bool operator==(const ProduceChoice&) const = default;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(ProduceChoice, recipe, option)

// Kept apart from the settings so a saved run never changes what the player set.
struct Resume {
    int enabled{1};
    int hatch{0}, cook{0}, produce{0};
    std::vector<GoodsJob> cookLeft;         // cooking: recipe and units the run still had to order
    std::vector<GoodsJob> produceTargets;   // production: the targets the run still had left
    bool operator==(const Resume&) const = default;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Resume, enabled, hatch, cook, produce, cookLeft, produceTargets)

struct Settings {
    std::vector<int> eggKinds;  // in priority order
    int hatchCollect{1};
    std::vector<CookJob> cook;
    int cookCollect{1};
    std::vector<GoodsJob> produce;  // production: units per product of the goods page
    int produceCollect{1};
    int risingUnits{10};  // units the rising-goods button fills in per good
    std::vector<ProduceChoice> choices;  // selected material-group option per recipe
    float interval{2.f};     // seconds between two checks
    float confirmWait{5.f};  // seconds a request may take before it counts as refused
    bool operator==(const Settings&) const = default;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Settings, eggKinds, hatchCollect, cook, cookCollect, produce,
                                                produceCollect, risingUnits, choices, interval, confirmWait)

class Panel final {
    static constexpr std::size_t kLogLines = 80;
    static constexpr std::size_t kMaximumEntries = 256;
    // Element stone furnace conversions are not treated as material supply for other products.
    static constexpr int kElementRegion = 2;
    // The furnace turns stone, element condensate and ores into other stones/ores, so those item
    // ids/types are raw materials for every other product even when the building was not
    // classified into region 2: 尘石 -> 坚岩 and 闪锡矿 -> 镜铁矿 are furnace conversions.
    static bool FurnaceProduct(const Product& product) {
        const int group = product.item / 1000;
        const bool raw = (product.type >= 301 && product.type <= 303) || (group >= 301 && group <= 303);
        const bool particle = ParticleItem(product.item);
        return product.region == kElementRegion || raw || particle;
    }
    int Choice(const Settings& settings, int recipe) const {
        const auto found = std::find_if(settings.choices.begin(), settings.choices.end(),
            [&](const ProduceChoice& choice) { return choice.recipe == recipe; });
        return found == settings.choices.end() ? 0 : found->option;
    }
    void SetChoice(Settings& settings, int recipe, int option) {
        const auto found = std::find_if(settings.choices.begin(), settings.choices.end(),
            [&](const ProduceChoice& choice) { return choice.recipe == recipe; });
        if (found != settings.choices.end()) found->option = option;
        else if (settings.choices.size() < kMaximumEntries) settings.choices.push_back({recipe, option});
    }
    // Replace a grouped recipe's material with the option the player picked.
    void ApplyChoices(const Settings& settings) {
        for (auto& product : local_.produce) {
            if (product.options.empty()) continue;
            const auto option = std::clamp(Choice(settings, product.recipe), 0,
                                           static_cast<int>(product.options.size()) - 1);
            product.materials = {product.options[static_cast<std::size_t>(option)]};
        }
    }
    static constexpr std::int64_t kMaximumId = 99999999, kMaximumUnits = 100000;
    static constexpr int kQualities = 5;
    struct Range2 { float low, high; };
    static constexpr Range2 kInterval{1.f, 30.f}, kConfirmWait{2.f, 30.f};

    enum class Kind { StartHatch, StopHatch, StartCook, StopCook, StartProduce, StopProduce, Refresh, ScanCook,
                      Options };
    struct Command {
        Kind kind{};
        Settings settings;
        int detail{};          // Refresh: the cooking recipe whose materials are shown
        int produceDetail{};   // Refresh: the produced item whose steps are shown
        bool resumed{};        // Start: picked up from the last session
        bool produceTab{};     // Refresh: the production tab is the visible one
    };
    struct Home { bool seen{}, waiting{}; };  // a run's sites: worked with once; gone now, waiting for the home to load
    struct Shared {
        bool hatching{}, cooking{}, producing{};
        std::vector<Stake> stakes;
        std::vector<EggKind> kinds;
        std::vector<CookRecipe> recipes;
        std::vector<Site> pots;
        std::map<int, int> cookPossible;  // recipe -> units the stock allows with the job's materials
        std::map<int, std::array<int, kQualities>> cookScan;  // recipe -> units per quality, -1 = no such quality
        int detail{};
        std::vector<Material> detailMaterials;
        std::vector<Site> benches;           // every production building in the home
        std::map<int, int> cookLeft;
        std::vector<Product> produce;        // every product of the production buildings
        std::map<int, int> producePossible;  // item -> units the stock can make through every step
        std::map<int, int> produceLeft;      // recipe -> units of the run's target still to order
        int produceDetail{};                 // item of the product whose steps are shown
        std::vector<cabbird::plugins::produce::Line> produceSteps;
        std::uint64_t hatched{}, cooked{}, produced{}, collected{};
        int cardSkipped{};  // wanted eggs skipped for lack of catch cards at the last check
        std::string error;
        std::deque<std::string> log;
        std::uint64_t version{};
    };

public:
    // Regions that get a production tab of their own. The file maps a placed building's id or its
    // displayed name to one of them; anything not listed stays on the general production tab.
    struct RegionRule {
        int region{};
        std::vector<int> buildIds;
        std::vector<std::string> names;
    };
    void LoadAssets(const std::filesystem::path& directory) {
        try {
            std::ifstream input(directory / "assets" / "buildings.json", std::ios::binary);
            const auto document = Json::parse(input, nullptr, false);
            if (!document.is_object()) throw std::runtime_error("buildings.json is not an object");
            std::vector<RegionRule> rules;
            for (const auto& entry : document.value("regions", Json::array())) {
                if (!entry.is_object()) continue;
                RegionRule rule;
                rule.region = entry.value("region", 0);
                if (rule.region <= 0) continue;
                for (const auto& id : entry.value("buildIds", Json::array()))
                    if (id.is_number_integer()) rule.buildIds.push_back(id.get<int>());
                for (const auto& name : entry.value("names", Json::array()))
                    if (name.is_string()) rule.names.push_back(name.get<std::string>());
                rules.push_back(std::move(rule));
            }
            regionRules_ = std::move(rules);
        } catch (...) {
            Log("building regions could not be read; every processing building stays on production");
        }
        try {
            std::ifstream input(directory / "assets" / "material_groups.json", std::ios::binary);
            const auto document = Json::parse(input, nullptr, false);
            if (document.is_object()) {
                materialGroups_.clear();
                const auto groups = document.value("groups", Json::object());
                for (const auto& [key, value] : groups.items()) {
                    if (!value.is_array()) continue;
                    std::vector<Material> options;
                    for (const auto& entry : value) {
                        if (!entry.is_object()) continue;
                        Material option;
                        option.item = entry.value("item", 0);
                        option.per = entry.value("per", 0);
                        option.name = entry.value("name", std::string{});
                        if (option.item > 0 && option.per > 0) options.push_back(std::move(option));
                    }
                    try { materialGroups_[std::stoi(key)] = std::move(options); } catch (...) {}
                }
            }
        } catch (...) {}
        Log("assets loaded: regions=" + std::to_string(regionRules_.size()) +
            " materialGroups=" + std::to_string(materialGroups_.size()));
    }

    CabbirdStatusV1 Bind(const CabbirdHostApiV1* host, const Localizer& text, const CabbirdCoreServiceV1* core) {
        text_ = &text;
        core_ = core;
        const auto status = config_.Bind(host, "home-automation-workshop", Schema());
        if (!Succeeded(status)) return status;
        try {
            if (const auto json = config_.Read()) {
                auto loaded = json->get<Settings>();
                // The goods tab was merged into production: its old targets become production targets
                // while the production list is still empty.
                const bool hasProduce = json->contains("produce") && !(*json)["produce"].empty();
                if (!hasProduce && json->contains("goods") && !(*json)["goods"].empty()) {
                    for (const auto& entry : (*json)["goods"]) {
                        const auto recipe = entry.value("recipe", 0);
                        const auto units = entry.value("units", 0);
                        if (recipe > 0 && units > 0 && loaded.produce.size() < kMaximumEntries)
                            loaded.produce.push_back({recipe, units});
                    }
                    if (json->contains("goodsCollect")) loaded.produceCollect = (*json)["goodsCollect"].get<int>();
                }
                if (Valid(loaded)) settings_ = std::move(loaded);
            }
        } catch (...) {
            Log("invalid saved workshop settings; using defaults");
        }
        const auto resume = resume_.Bind(host, "home-automation-workshop-resume", ResumeSchema());
        if (!Succeeded(resume)) return resume;
        try {
            if (const auto json = resume_.Read()) {
                auto saved = json->get<Resume>();
                // A run saved before the goods page was merged still carries its targets there.
                if (saved.produceTargets.empty()) {
                    for (const char* key : {"goodsLeft", "goods"}) {
                        if (!json->contains(key) || !(*json)[key].is_array()) continue;
                        for (const auto& entry : (*json)[key]) {
                            const auto recipe = entry.value("recipe", 0);
                            const auto units = entry.value("units", 0);
                            if (recipe > 0 && units > 0 && saved.produceTargets.size() < kMaximumEntries)
                                saved.produceTargets.push_back({recipe, units});
                        }
                        if (!saved.produceTargets.empty()) break;
                    }
                }
                Restore(saved);
            }
        } catch (...) {
            Log("invalid saved workshop runs; not picking them up");
        }
        const auto profile = sdk::LoadProfile(sdk::Host(host), "compatibility.profile.json",
            {"ap", "GameAssembly.dll", "il2cpp", "cabbird.home.v2"});
        if (profile) {
            try {
                const auto& value = profile.value();
                const auto read = [&](const char* key) { return static_cast<std::int32_t>(value.Value(key, INT32_MAX)); };
                layout_ = {read("cookGroupId"), read("cookShopGroupId"), read("workbenchGroupId"), read("studioGroupId"),
                           read("goodsTabId"), read("goodsItemType"), read("millGroupId")};
            } catch (const std::exception& error) { layoutError_ = error.what(); }
        } else layoutError_ = profile.error();
        return sdk::Ok();
    }

    // Game domain.
    void Update(const CabbirdIl2CppServiceV2* il2cpp) {
        {
            std::scoped_lock guard(lock_);
            work_.insert(work_.end(), inbox_.begin(), inbox_.end());
            inbox_.clear();
        }
        // A layout error keeps the last session's runs for a build that can read the home.
        const bool resume = !resumed_.empty() && layoutError_.empty();
        if (work_.empty() && !resume && !(Running() && Clock::now() >= nextTick_)) return;
        static_cast<void>(il2cpp->with_runtime_v2(il2cpp->user, Work, this));
        std::scoped_lock guard(lock_);
        status_ = local_;
    }
    void Cleanup() {
        hatching_ = cooking_ = producing_ = false;
        work_.clear();
        hatchery_.Reset();
        cook_.Reset();
        produce_.Reset();
        local_.hatching = local_.cooking = local_.producing = false;
        local_.cardSkipped = 0;
        local_.produceLeft.clear();
        ++local_.version;
        std::scoped_lock guard(lock_);
        inbox_.clear();
        status_ = local_;
    }

    // Render domain.
    void Draw(const CabbirdUiServiceV1* ui) {
        if (!ui->begin_tab_bar || !ui->end_tab_bar || !ui->begin_tab_item || !ui->end_tab_item || !ui->begin_table ||
            !ui->table_next_row || !ui->table_next_column || !ui->end_table || !ui->begin_child || !ui->end_child ||
            !ui->button || !ui->button_enabled || !ui->checkbox || !ui->input_uint32 || !ui->input_text || !ui->same_line ||
            !ui->separator || !ui->set_next_item_width || !ui->slider_float || !ui->text || !ui->text_wrapped)
            return;
        ui_ = ui;
        Exchange();
        const auto before = settings_;
        DrawContent();
        if (settings_ == before) return;
        if (!Valid(settings_)) {
            settings_ = before;
            return;
        }
        if (!config_.Queue(Json(settings_))) Log("workshop settings could not be queued for saving");
        // A running task picks up collect toggles, interval and confirm wait now, even if the tab closes next.
        Send(Kind::Options);
        Exchange();
    }

    // Lifecycle domain.
    bool Stop() {
        const bool settings = config_.Stop();
        return resume_.Stop() && settings;
    }

private:
    static Json IntegerSchema(std::int64_t low, std::int64_t high) {
        return {{"type", "integer"}, {"minimum", low}, {"maximum", high}};
    }
    static Json ListSchema(const Json& items) { return {{"type", "array"}, {"maxItems", kMaximumEntries}, {"items", items}}; }
    static Json Schema() {
        const auto id = IntegerSchema(1, kMaximumId);
        const auto group = ObjectSchema({{"group", id}, {"quality", IntegerSchema(1, kQualities)}});
        const auto cook = ObjectSchema({{"recipe", id}, {"quality", IntegerSchema(1, kQualities)},
            {"units", IntegerSchema(0, kMaximumUnits)}, {"custom", ToggleSchema()}, {"groups", ListSchema(group)}});
        const auto produce = ObjectSchema({{"recipe", id}, {"units", IntegerSchema(0, kMaximumUnits)}});
        const auto choice = ObjectSchema({{"recipe", id}, {"option", IntegerSchema(0, 7)}});
        auto schema = ObjectSchema({{"eggKinds", ListSchema(id)}, {"hatchCollect", ToggleSchema()},
                             {"cook", ListSchema(cook)}, {"cookCollect", ToggleSchema()},
                             {"risingUnits", IntegerSchema(1, kMaximumUnits)},
                             {"interval", NumberSchema(kInterval.low, kInterval.high)},
                             {"confirmWait", NumberSchema(kConfirmWait.low, kConfirmWait.high)}});
        // Optional, so a file written before production existed still validates as it is.
        schema["properties"]["produce"] = ListSchema(produce);
        schema["properties"]["produceCollect"] = ToggleSchema();
        schema["properties"]["choices"] = ListSchema(choice);
        // Legacy goods fields stay accepted so an old file reaches the migration below; they are
        // optional and disappear on the next save.
        schema["properties"]["goods"] = Json::object();
        schema["properties"]["goodsMode"] = Json::object();
        schema["properties"]["goodsCollect"] = Json::object();
        schema["properties"]["rising"] = Json::object();
        return schema;
    }
    static Json ResumeSchema() {
        const auto left = ObjectSchema({{"recipe", IntegerSchema(1, kMaximumId)}, {"units", IntegerSchema(1, kMaximumUnits)}});
        auto schema = ObjectSchema({{"enabled", ToggleSchema()}, {"hatch", ToggleSchema()}, {"cook", ToggleSchema()},
                             {"cookLeft", ListSchema(left)}});
        schema["properties"]["produce"] = ToggleSchema();
        schema["properties"]["produceTargets"] = ListSchema(left);
        // Legacy run fields from before production was merged into the goods page.
        schema["properties"]["goods"] = Json::object();
        schema["properties"]["goodsMode"] = Json::object();
        schema["properties"]["goodsCollect"] = Json::object();
        schema["properties"]["goodsLeft"] = Json::object();
        schema["properties"]["rising"] = Json::object();
        return schema;
    }
    // Load: turns the saved runs into starts with the targets they had left.
    void Restore(const Resume& saved) {
        resumeSaved_ = saved;
        resumeEnabled_.store(saved.enabled != 0);
        if (!saved.enabled) return;
        const auto left = [](const std::vector<GoodsJob>& jobs, int recipe) {
            const auto it = std::find_if(jobs.begin(), jobs.end(), [&](const GoodsJob& e) { return e.recipe == recipe; });
            return it == jobs.end() ? 0 : it->units;
        };
        auto run = settings_;
        for (auto& job : run.cook) job.units = left(saved.cookLeft, job.recipe);
        // Production keeps the targets it still had to order; anything collected is not ordered again.
        if (saved.produce) run.produce = saved.produceTargets;
        if (!Valid(run)) return;
        const auto any = [](const auto& jobs) {
            return std::any_of(jobs.begin(), jobs.end(), [](const auto& e) { return e.units > 0; });
        };
        // With nothing left to order, a run that collects still has products to pick up.
        if (saved.hatch && !run.eggKinds.empty()) resumed_.push_back({Kind::StartHatch, run, 0, 0, true});
        if (saved.cook && (any(run.cook) || run.cookCollect)) resumed_.push_back({Kind::StartCook, run, 0, 0, true});
        if (saved.produce && (any(run.produce) || run.produceCollect))
            resumed_.push_back({Kind::StartProduce, run, 0, 0, true});
    }
    // What the runs still going when the game closes need; written from Game whenever it changes.
    void SaveResume() {
        if (!resumed_.empty()) return;  // the last session's runs are not picked up yet: keep them
        const bool enabled = resumeEnabled_.load();
        Resume state{enabled ? 1 : 0, enabled && hatching_, enabled && cooking_, enabled && producing_, {}, {}};
        const auto list = [](const std::map<int, int>& left, std::vector<GoodsJob>& out) {
            for (const auto& [recipe, units] : left)
                if (units > 0 && out.size() < kMaximumEntries)
                    out.push_back({recipe, static_cast<int>(std::min<std::int64_t>(units, kMaximumUnits))});
        };
        if (state.cook) list(local_.cookLeft, state.cookLeft);
        if (state.produce) list(local_.produceLeft, state.produceTargets);
        if (state == resumeSaved_) return;
        if (resume_.Queue(Json(state))) resumeSaved_ = std::move(state);
        else Log("workshop runs could not be queued for saving");
    }
    // A site this run already worked with is gone only while the home loads again (a new login).
    bool WaitForHome(Home& home) {
        if (!home.seen || !resumeEnabled_.load()) return false;
        if (!home.waiting) Note(T("workshop.log.wait_home", "Waiting for the home to load"));
        home.waiting = true;
        return true;
    }
    static bool Valid(const Settings& s) {
        const auto id = [](int value) { return value >= 1 && value <= kMaximumId; };
        const auto quality = [](int value) { return value >= 1 && value <= kQualities; };
        const auto units = [](int value) { return value >= 0 && value <= kMaximumUnits; };
        return s.eggKinds.size() <= kMaximumEntries && std::all_of(s.eggKinds.begin(), s.eggKinds.end(), id) &&
               s.cook.size() <= kMaximumEntries &&
               std::all_of(s.cook.begin(), s.cook.end(), [&](const CookJob& job) {
                   return id(job.recipe) && quality(job.quality) && units(job.units) && Toggle(job.custom) &&
                          job.groups.size() <= kMaximumEntries &&
                          std::all_of(job.groups.begin(), job.groups.end(),
                                      [&](const GroupQuality& g) { return id(g.group) && quality(g.quality); });
               }) &&
               s.produce.size() <= kMaximumEntries &&
               std::all_of(s.produce.begin(), s.produce.end(), [&](const GoodsJob& job) { return id(job.recipe) && units(job.units); }) &&
               s.risingUnits >= 1 && s.risingUnits <= kMaximumUnits &&
               std::all_of(s.choices.begin(), s.choices.end(), [&](const ProduceChoice& choice) {
                   return id(choice.recipe) && choice.option >= 0 && choice.option <= 7;
               }) &&
               Toggle(s.hatchCollect) && Toggle(s.cookCollect) && Toggle(s.produceCollect) &&
               Range(s.interval, kInterval.low, kInterval.high) && Range(s.confirmWait, kConfirmWait.low, kConfirmWait.high);
    }

    std::string T(std::string_view key, std::string_view english) const { return text_->Text(key, english); }
    std::string F(std::string_view key, std::string_view english, std::initializer_list<std::string_view> arguments) const {
        return text_->Format(key, english, std::span<const std::string_view>(arguments.begin(), arguments.size()));
    }
    void Log(std::string_view message, CabbirdCoreLogLevelV1 level = CABBIRD_CORE_LOG_LEVEL_V1_WARNING) const noexcept {
        if (!core_ || !core_->log) return;
        try {
            const auto line = "HomeAutomation: " + std::string(message);
            core_->log(core_->user, level, StringView(line));
        } catch (...) {}
    }
    static std::string Label(int id, const std::string& name) { return name.empty() ? std::to_string(id) : name; }
    // Distinct egg kinds can share a localized name. Only qualify rows that would look identical.
    static void DistinguishEggNames(std::vector<EggKind>& kinds) {
        std::map<std::string, int> counts;
        for (const auto& kind : kinds) ++counts[kind.name];
        for (auto& kind : kinds)
            if (!kind.name.empty() && counts.at(kind.name) > 1)
                kind.name += " (" + std::to_string(kind.id) + ")";
    }
    static const CookJob* FindCook(const Settings& s, int recipe) {
        const auto it = std::find_if(s.cook.begin(), s.cook.end(), [&](const CookJob& job) { return job.recipe == recipe; });
        return it == s.cook.end() ? nullptr : &*it;
    }
    // null when the list is full: the setting would no longer pass the schema.
    static CookJob* EditCook(Settings& s, int recipe) {
        auto it = std::find_if(s.cook.begin(), s.cook.end(), [&](const CookJob& job) { return job.recipe == recipe; });
        if (it != s.cook.end()) return &*it;
        if (s.cook.size() >= kMaximumEntries) return nullptr;
        s.cook.push_back({recipe, 1, 0, 0, {}});
        return &s.cook.back();
    }
    static std::map<int, int> Overrides(const CookJob& job) {
        std::map<int, int> result;
        if (job.custom)
            for (const auto& group : job.groups) result[group.group] = group.quality;
        return result;
    }
    bool Running() const { return hatching_ || cooking_ || producing_; }

    // ------------------------------------------------------------------------------------------
    // Game domain

    void Note(std::string line) {
        const auto now = std::time(nullptr);
        std::tm local{};
        char stamp[16]{};
        if (localtime_s(&local, &now) == 0 && std::strftime(stamp, sizeof(stamp), "%H:%M:%S  ", &local) > 0)
            line.insert(0, stamp);
        local_.log.push_back(std::move(line));
        while (local_.log.size() > kLogLines) local_.log.pop_front();
    }
    std::string RecipeName(int recipe) const {
        for (const auto& entry : local_.recipes) if (entry.id == recipe) return Label(recipe, entry.name);
        return std::to_string(recipe);
    }
    std::string ProduceName(int recipe) const {
        for (const auto& entry : local_.produce)
            if (entry.recipe == recipe) return Label(entry.item, entry.name);
        return std::to_string(recipe);
    }
    int ProduceCount(int recipe) const {
        for (const auto& entry : local_.produce)
            if (entry.recipe == recipe) return std::max(1, entry.count);
        return 1;
    }
    // A rising good shows the larger pre-rendered price with a red outline; anything else stays plain text.
    void PriceBadge(int percent) {
        // A rising good gets the accent-coloured badge; no packaged art is needed for the number.
        if (percent > 0) {
            const auto label = Price(percent);
            if (ui_->button_selected)
                static_cast<void>(ui_->button_selected(ui_->user, StringView(label), 0, 0, 1, 1));
            else Text(label);
            return;
        }
        Text(Price(percent));
    }
    // Production buildings are discovered once per home: every building whose production group is
    // not the cooking pot or the mill and whose page returns at least one product. The furnace, the
    // tannery, the tanning table and the weaving shop are found this way without their group ids.
    void Discover(Runtime& r) {
        const auto homes = HomeBuildings(r);
        const auto now = Clock::now();
        // A building whose page was not loaded yet when it was tried is retried every so often.
        if (!productionGroups_.empty() && homes.size() == buildingsSeen_ && now < nextDiscover_) return;
        nextDiscover_ = now + 20s;
        buildingsSeen_ = homes.size();
        std::set<std::int32_t> groups{layout_.workbenchGroup, layout_.studioGroup};
        auto* module = Products(r, Store(r));
        for (const auto& building : homes) {
            const auto group = ProductionGroup(r, building.id);
            if (group <= 0 || group == layout_.cookGroup || group == layout_.cookShopGroup ||
                group == layout_.millGroup)
                continue;
            if (!groups.contains(group)) {
                try {
                    const auto configs = PageList(r, module, building.id, -1);
                    if (std::none_of(configs.begin(), configs.end(), [](Object* config) { return config != nullptr; }))
                        continue;
                } catch (...) {
                    continue;
                }
                groups.insert(group);
            }
            if (!regionByGroup_.contains(group)) regionByGroup_[group] = RegionOf(r, building);
        }
        if (groups != productionGroups_) {
            std::string found;
            for (const auto group : groups) found += (found.empty() ? "" : ", ") + std::to_string(group);
            Log("production groups: " + found, CABBIRD_CORE_LOG_LEVEL_V1_INFO);
        }
        productionGroups_ = std::move(groups);
    }
    std::vector<Building> ProductionBuildings(Runtime& r) { return Buildings(r, productionGroups_); }
    int RegionOf(Runtime& r, const Building& building) const {
        for (const auto& rule : regionRules_)
            if (std::find(rule.buildIds.begin(), rule.buildIds.end(), building.id) != rule.buildIds.end())
                return rule.region;
        const auto name = BuildName(r, building.data);
        if (!name.empty())
            for (const auto& rule : regionRules_)
                for (const auto& known : rule.names)
                    if (!known.empty() && name.find(known) != std::string::npos) return rule.region;
        return 0;
    }
    void Refresh(Runtime& r, int detail, int produceDetail, const Settings& settings) {
        Discover(r);
        local_.stakes = hatchery_.Stakes(r);
        local_.kinds = hatchery_.Kinds(r);
        DistinguishEggNames(local_.kinds);
        local_.recipes = CookRecipes(r, layout_, cookSites_);
        // The dish item of each quality only changes with a game update; read it once per recipe.
        for (auto& recipe : local_.recipes) {
            auto found = cookProducts_.find(recipe.id);
            if (found == cookProducts_.end()) {
                std::array<int, kQualities> products{};
                for (int quality = 1; quality <= kQualities; ++quality)
                    if (const auto product = CookProduct(r, recipe.id, quality); product)
                        products[quality - 1] = RewardItem(r, product);
                found = cookProducts_.emplace(recipe.id, products).first;
            }
            recipe.products = found->second;
        }
        local_.pots = cook_.Sites(r, CookBuildings(r, layout_));
        // The product catalogue is only read while a production run needs it or its tab is open.
        if (producing_ || produceTabSeen_) local_.produce = Catalog(r, layout_, productionGroups_, regionByGroup_, materialGroups_, productSites_);
        local_.benches = produce_.Sites(r, ProductionBuildings(r));
        local_.cookPossible.clear();
        local_.detail = detail;
        local_.detailMaterials.clear();
        for (const auto& recipe : local_.recipes) {
            const auto* job = FindCook(settings, recipe.id);
            if (recipe.id != detail && (!job || job->units <= 0)) continue;
            const auto materials = CookMaterials(r, recipe, job ? job->quality : 1, job ? Overrides(*job) : std::map<int, int>{});
            int possible = materials.empty() ? 0 : INT32_MAX;
            for (const auto& material : materials) possible = std::min(possible, material.per > 0 ? material.have / material.per : 0);
            local_.cookPossible[recipe.id] = possible;
            if (recipe.id == detail) local_.detailMaterials = materials;
        }
        RefreshProduce(produceDetail, settings);
    }
    // The production table: what the stock makes through every step and the step table of the
    // picked product. ProduceLeft belongs to the running task and is not touched here.
    void RefreshProduce(int produceDetail, const Settings& settings) {
        local_.produceDetail = produceDetail;
        local_.produceSteps.clear();
        if (!producing_ && !produceTabSeen_) return;
        ApplyChoices(settingsSeen_);
        local_.producePossible.clear();
        if (local_.produce.empty()) return;
        std::map<int, int> stock;
        std::map<int, std::string> names;
        for (const auto& product : local_.produce) {
            stock[product.item] = product.stock;
            names[product.item] = product.name;
            for (const auto& material : product.materials) {
                stock[material.item] = material.have;
                names[material.item] = material.name;
            }
        }
        const auto products = produce::Index(local_.produce);
        const auto productsWithoutFurnace = produce::Index(local_.produce,
            [](const Product& product) { return !FurnaceProduct(product); });
        for (const auto& product : local_.produce) {
            if (local_.producePossible.size() >= kMaximumEntries) break;
            std::map<int, const Product*> special;
            const std::map<int, const Product*>* recipes = &productsWithoutFurnace;
            if (FurnaceProduct(product)) {
                special = productsWithoutFurnace;
                special[product.item] = &product;
                recipes = &special;
            }
            local_.producePossible[product.item] =
                produce::MaxCraft(*recipes, product, stock, static_cast<int>(kMaximumUnits), product.item);
        }
        const auto& targets = producing_ ? produceRun_ : settings;
        if (produceDetail <= 0) return;
        const auto product = std::find_if(local_.produce.begin(), local_.produce.end(),
            [&](const Product& entry) { return entry.item == produceDetail; });
        if (product == local_.produce.end()) return;
        int units = 1;
        for (const auto& job : targets.produce)
            if (job.recipe == product->recipe) units = std::max(1, job.units);
        std::map<int, const Product*> special;
        const std::map<int, const Product*>* detailRecipes = &productsWithoutFurnace;
        if (FurnaceProduct(*product)) {
            special = productsWithoutFurnace;
            special[product->item] = &*product;
            detailRecipes = &special;
        }
        auto detailStock = stock;
        detailStock.erase(product->item);
        produce::Breakdown(*detailRecipes, names, product->item, units, 0, detailStock, local_.produceSteps, 96);
    }

    struct Messages {
        const char *noSiteKey, *noSite, *sentKey, *sent, *refusedKey, *refused, *doneKey, *done, *shortKey, *shortage;
    };
    static constexpr Messages kCookMessages{
        "workshop.log.cook_no_site", "Cooking stopped: no cooking pot in the home",
        "workshop.log.cooked", "Cooking {0} x{1}", "workshop.log.cook_refused", "{0} was not taken, skipped this run",
        "workshop.log.cook_done", "Cooking finished: every target is done",
        "workshop.log.cook_short", "Cooking stopped: not enough materials for the remaining targets"};

    // Units of every unlocked recipe the stock allows at each quality with same-quality materials.
    void ScanCook(Runtime& r) {
        local_.cookScan.clear();
        for (const auto& recipe : local_.recipes) {
            if (recipe.locked) continue;
            auto& row = local_.cookScan[recipe.id];
            for (int quality = 1; quality <= kQualities; ++quality) {
                row[quality - 1] = -1;
                if (!CookProduct(r, recipe.id, quality)) continue;
                const auto materials = CookMaterials(r, recipe, quality, {});
                int possible = materials.empty() ? 0 : INT32_MAX;
                for (const auto& material : materials) possible = std::min(possible, material.per > 0 ? material.have / material.per : 0);
                row[quality - 1] = possible;
            }
        }
    }

    void TickHatch(Runtime& r) {
        const auto [sent, collected, cancelled, skipped, missingCard, cardError] =
            hatchery_.Tick(r, hatchRun_.eggKinds, settingsSeen_.hatchCollect != 0, settingsSeen_.confirmWait);
        if (!cardError.empty() && !hatchCardWarned_) {
            hatchCardWarned_ = true;
            Log("catch cards unreadable, hatching without the card check: " + cardError);
        }
        local_.hatched += static_cast<std::uint64_t>(sent);
        local_.collected += static_cast<std::uint64_t>(collected);
        if (sent > 0) Note(F("workshop.log.hatch_sent", "Queued {0} eggs", {std::to_string(sent)}));
        if (collected > 0) Note(F("workshop.log.hatch_collected", "Collected {0} hatches", {std::to_string(collected)}));
        if (cancelled > 0)
            Note(F("workshop.log.hatch_cancelled", "Detected {0} manually canceled eggs. They will not be queued again this run",
                {std::to_string(cancelled)}));
        // Eggs without cards are skipped and the run goes on collecting; they go out once cards are added.
        // Counted only with the home loaded, and logged once each time skipping starts, not every check.
        if (!local_.stakes.empty()) {
            if (skipped > 0 && local_.cardSkipped == 0) {
                Note(F("workshop.hatch.card_skipped", "{0} eggs skipped for lack of catch cards. Change the default capture card",
                    {std::to_string(skipped)}));
                Log("skipping " + std::to_string(skipped) + " eggs: no catch card " + std::to_string(missingCard) + " left",
                    CABBIRD_CORE_LOG_LEVEL_V1_INFO);
            }
            local_.cardSkipped = skipped;
            hatchHome_ = {true, false};
        } else if (!WaitForHome(hatchHome_)) {
            hatching_ = false;
            Note(T("workshop.log.no_stake", "Hatching stopped: no hatch stake in the home"));
        }
    }

    void TickCook(Runtime& r) {
        std::vector<std::pair<Order, int>> orders;
        for (const auto& job : cookRun_.cook) {
            const auto left = local_.cookLeft.find(job.recipe);
            if (left == local_.cookLeft.end()) continue;
            const auto recipe = std::find_if(local_.recipes.begin(), local_.recipes.end(), [&](const CookRecipe& e) { return e.id == job.recipe; });
            if (recipe == local_.recipes.end() || recipe->locked) continue;
            const auto product = CookProduct(r, job.recipe, job.quality);
            if (!product) continue;
            Order order{job.recipe, job.recipe, product, {}, {}};
            for (const auto& material : CookMaterials(r, *recipe, job.quality, Overrides(job))) {
                order.items.push_back(material.item);
                order.per.push_back(material.per);
            }
            orders.emplace_back(std::move(order), left->second);
        }
        const auto result = cook_.Tick(r, CookBuildings(r, layout_), orders,
            [&](int building, int recipe) { return cookSites_[recipe].contains(building); }, true, settingsSeen_.cookCollect != 0,
            settingsSeen_.confirmWait);
        Account(result, local_.cookLeft, local_.cooked, cooking_, cookHome_, false, local_.pots, settingsSeen_.cookCollect != 0,
            [&](int key) { return RecipeName(key); }, kCookMessages);
    }

    // Orders the recipes the plan still needs, materials first, so a missing board or ingot is made
    // before the product that needs it. Stock plus the units already queued count as covered. The
    // target asks for new units: copies already in the bag do not shorten the order.
    void TickProduce(Runtime& r) {
        ApplyChoices(settingsSeen_);
        const auto products = produce::Index(local_.produce);
        std::map<int, int> stock, inflight;
        for (const auto& product : local_.produce) {
            stock[product.item] = product.stock;
            for (const auto& material : product.materials) stock[material.item] = material.have;
        }
        bool working{};
        const auto buildings = ProductionBuildings(r);
        for (const auto& building : buildings)
            for (auto* entry : QueueItems(r, building.data)) {
                const auto recipe = static_cast<int>(r.Read<std::uint32_t>(entry, "productId", "System.UInt32"));
                inflight[recipe] += static_cast<int>(r.Read<std::uint32_t>(entry, "totalCount", "System.UInt32"));
                if (r.Read<std::uint32_t>(entry, "totalCount", "System.UInt32") >
                    r.Read<std::uint32_t>(entry, "finishCount", "System.UInt32"))
                    working = true;
            }
        const auto now = ServerNow(r);
        for (const auto& building : buildings) {
            const auto queue = mill::Progress(r, building.data, now);
            if (queue.left > 0 || (settingsSeen_.produceCollect != 0 && queue.done > 0)) working = true;
        }
        auto planned = stock;
        for (const auto& product : local_.produce) {
            // A target's own queued units are not supply for its remaining target: that would cancel
            // the rest of the order. Intermediate inflight still counts as already planned.
            if (local_.produceLeft.contains(product.recipe)) continue;
            planned[product.item] += inflight[product.recipe] * std::max(1, product.count);
        }
        std::set<int> excluded;
        for (const auto& product : local_.produce)
            if (FurnaceProduct(product)) excluded.insert(product.item);
        produce::Planner planner(products, std::move(planned), std::move(excluded));
        for (const auto& [recipe, units] : local_.produceLeft) {
            if (units <= 0) continue;
            const auto product = std::find_if(local_.produce.begin(), local_.produce.end(),
                [&](const Product& entry) { return entry.recipe == recipe; });
            if (product != local_.produce.end() && !product->locked) planner.Add(product->item, units);
        }
        std::vector<std::pair<Order, int>> orders;
        for (const int item : planner.Order()) {
            const auto product = products.find(item);
            if (product == products.end() || product->second->locked) continue;
            const int wanted = planner.Crafts().at(item);
            if (wanted <= 0) continue;
            Order order{product->second->recipe, product->second->recipe, product->second->recipe, {}, {}};
            for (const auto& material : product->second->materials) {
                order.items.push_back(material.item);
                order.per.push_back(material.per);
            }
            if (order.items.empty()) continue;
            if (!product->second->options.empty()) order.choice.push_back(order.items.front());
            orders.emplace_back(std::move(order), wanted);
        }
        const bool collect = settingsSeen_.produceCollect != 0;
        const auto result = produce_.Tick(r, buildings, orders,
            [&](int building, int recipe) { return productSites_[recipe].contains(building); }, false, collect,
            settingsSeen_.confirmWait);
        AccountProduce(result, working);
    }

    void AccountProduce(const OrderResult& result, bool working) {
        local_.collected += static_cast<std::uint64_t>(std::max(0, result.collected));
        if (result.outcome == Outcome::NoSite) {
            if (WaitForHome(produceHome_)) return;
            producing_ = false;
            Note(T("produce.log.no_site", "Production stopped: no production building in the home"));
            return;
        }
        produceHome_ = {true, false};
        if (const int key = result.confirmedKey; key > 0) {
            const int units = result.confirmedUnits * ProduceCount(key);
            Note(F("produce.log.crafted", "Crafted {0} x{1}", {ProduceName(key), std::to_string(units)}));
            // Only the targets count on the running line; intermediates are only logged.
            if (auto it = local_.produceLeft.find(key); it != local_.produceLeft.end()) {
                local_.produced += static_cast<std::uint64_t>(std::max(0, units));
                if ((it->second -= units) <= 0) local_.produceLeft.erase(it);
            }
        }
        if (const int key = result.refusedKey; key > 0)
            Note(F("produce.log.refused", "{0} was not taken, skipped this run", {ProduceName(key)}));
        if (local_.produceLeft.empty()) {
            // Everything was ordered: stay until the queues are collected, then finish.
            if (working) return;
            producing_ = false;
            Note(T("produce.log.done", "Production finished: every target is done"));
            return;
        }
        // Nothing is being made and nothing could be ordered: the remaining targets lack materials,
        // or every recipe left was refused. Whatever could still be made was ordered before this.
        if (result.outcome == Outcome::Idle && !working) {
            producing_ = false;
            Note(T("produce.log.short", "Production stopped: not enough materials for the remaining targets"));
        }
    }

    // Applies one order tick to a cooking or goods run and stops it when it is done or stuck (endless: never).
    template<class Name>
    void Account(const OrderResult& result, std::map<int, int>& left, std::uint64_t& ordered, bool& running, Home& home, bool endless,
                 const std::vector<Site>& sites, bool collect, Name&& name, const Messages& m) {
        local_.collected += static_cast<std::uint64_t>(std::max(0, result.collected));
        if (result.outcome == Outcome::NoSite) {
            if (WaitForHome(home)) return;
            running = false;
            Note(T(m.noSiteKey, m.noSite));
            return;
        }
        home = {true, false};
        if (const int key = result.confirmedKey; key > 0) {
            ordered += static_cast<std::uint64_t>(std::max(0, result.confirmedUnits));
            if (auto it = left.find(key); it != left.end() && (it->second -= result.confirmedUnits) <= 0) left.erase(it);
            Note(F(m.sentKey, m.sent, {name(key), std::to_string(result.confirmedUnits)}));
        }
        if (const int key = result.refusedKey; key > 0) Note(F(m.refusedKey, m.refused, {name(key)}));
        // Full with no target left: the queues may only hold finished products nobody collects.
        if (result.outcome != Outcome::Idle && !(result.outcome == Outcome::Full && left.empty())) return;
        int busy = 0;
        for (const auto& site : sites) busy += site.left + (collect ? site.done : 0);
        if (busy > 0 || endless) return;
        running = false;
        Note(left.empty() ? T(m.doneKey, m.done) : T(m.shortKey, m.shortage));
    }

    void Execute(Runtime& r, const Command& command) {
        switch (command.kind) {
        case Kind::StartHatch:
            hatchRun_ = settingsSeen_ = command.settings;
            hatchery_.Begin();
            local_.cardSkipped = 0;
            hatchCardWarned_ = false;
            nextTick_ = {};
            hatching_ = true;
            hatchHome_ = {command.resumed, false};
            Note(command.resumed ? T("workshop.log.hatch_resumed", "Hatching picked up from the last session")
                                 : T("workshop.log.hatch_start", "Hatching started"));
            break;
        case Kind::StopHatch:
            if (hatching_) Note(T("workshop.log.hatch_stop", "Hatching stopped"));
            hatching_ = false;
            local_.cardSkipped = 0;
            break;
        case Kind::StartCook:
            cookRun_ = settingsSeen_ = command.settings;
            cook_.Reset();
            nextTick_ = {};
            local_.cookLeft.clear();
            for (const auto& job : cookRun_.cook) if (job.units > 0) local_.cookLeft[job.recipe] = job.units;
            cooking_ = true;
            cookHome_ = {command.resumed, false};
            Note(command.resumed ? T("workshop.log.cook_resumed", "Cooking picked up from the last session")
                                 : T("workshop.log.cook_start", "Cooking started"));
            break;
        case Kind::StopCook:
            if (cooking_) Note(T("workshop.log.cook_stop", "Cooking stopped"));
            cooking_ = false;
            break;
        case Kind::StartProduce:
            produceRun_ = settingsSeen_ = command.settings;
            produce_.Reset();
            nextTick_ = {};
            local_.produceLeft.clear();
            local_.produced = 0;
            for (const auto& job : produceRun_.produce)
                if (job.units > 0) local_.produceLeft[job.recipe] = job.units;
            producing_ = true;
            produceHome_ = {command.resumed, false};
            Note(command.resumed ? T("produce.log.resumed", "Production picked up from the last session")
                                 : T("produce.log.start", "Production started"));
            break;
        case Kind::StopProduce:
            if (producing_) Note(T("produce.log.stop", "Production stopped"));
            producing_ = false;
            local_.produceLeft.clear();
            break;
        case Kind::ScanCook:
            ScanCook(r);
            break;
        case Kind::Refresh:
            settingsSeen_ = command.settings;
            produceTabSeen_ = command.produceTab;
            Refresh(r, command.detail, command.produceDetail, command.settings);
            break;
        case Kind::Options:
            settingsSeen_ = command.settings;
            produceTabSeen_ = command.produceTab;
            // A shorter interval applies from now instead of after the tick already planned.
            if (Running())
                nextTick_ = std::min(nextTick_, Clock::now() +
                    std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(settingsSeen_.interval)));
            break;
        }
    }
    static CabbirdStatusV1 CABBIRD_CALL Work(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
        auto& p = *static_cast<Panel*>(raw);
        try {
            if (!api || api->struct_size < sizeof(*api) || api->api_version != 2) return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
            Runtime runtime(*api, &p.metadata_);
            const auto now = Clock::now();
            // Ahead of the layout check: unticking resume is saved even while the layout data is broken.
            if (!p.resumed_.empty() && !p.resumeEnabled_.load()) p.resumed_.clear();
            try {
                native::Require(p.layoutError_.empty(), p.layoutError_);
                if (!p.resumed_.empty()) {
                    // Ahead of anything the player asked meanwhile, so a start or stop of theirs still wins.
                    p.work_.insert(p.work_.begin(), p.resumed_.begin(), p.resumed_.end());
                    p.resumed_.clear();
                }
                // One by one: a failed refresh must not drop a stop queued behind it.
                std::exception_ptr failed;
                for (const auto& command : p.work_)
                    try { p.Execute(runtime, command); } catch (...) { if (!failed) failed = std::current_exception(); }
                if (failed) std::rethrow_exception(failed);
                if (p.Running() && now >= p.nextTick_) {
                    // Collect toggles, interval and confirm wait follow the latest settings; targets stay as started.
                    p.nextTick_ = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(p.settingsSeen_.interval));
                    p.Refresh(runtime, p.local_.detail, p.local_.produceDetail, p.settingsSeen_);
                    if (p.hatching_) p.TickHatch(runtime);
                    if (p.cooking_) p.TickCook(runtime);
                    if (p.producing_) p.TickProduce(runtime);
                    // Every running task waits for the home: look again in a while, not every interval.
                    if (p.Running() && (!p.hatching_ || p.hatchHome_.waiting) && (!p.cooking_ || p.cookHome_.waiting) &&
                        (!p.producing_ || p.produceHome_.waiting))
                        p.nextTick_ = std::max(p.nextTick_, now + 10s);
                }
                p.local_.error.clear();
            } catch (const std::exception& error) {
                if (p.local_.error != error.what()) p.Log(error.what());
                p.local_.error = error.what();
                if (p.Running()) p.nextTick_ = now + 3s;
            }
            p.work_.clear();
            p.local_.hatching = p.hatching_;
            p.local_.cooking = p.cooking_;
            p.local_.producing = p.producing_;
            p.SaveResume();
            ++p.local_.version;
            return sdk::Ok();
        } catch (...) {
            p.work_.clear();
            return Status(CABBIRD_STATUS_V1_FAILED);
        }
    }

    // ------------------------------------------------------------------------------------------
    // Render domain

    void Send(Kind kind) { outbox_.push_back({kind, settings_, detail_, produceDetail_, false, produceTab_}); }
    void Exchange() {
        std::unique_lock guard(lock_, std::try_to_lock);
        if (!guard) return;
        inbox_.insert(inbox_.end(), outbox_.begin(), outbox_.end());
        outbox_.clear();
        if (status_.version != shown_.version) shown_ = status_;
    }
    void Text(const std::string& text) { ui_->text(ui_->user, StringView(text)); }
    void Wrapped(const std::string& text) { ui_->text_wrapped(ui_->user, StringView(text)); }
    void SameLine() { ui_->same_line(ui_->user, 0, -1); }
    bool Button(const std::string& label, bool enabled = true) {
        return ui_->button_enabled(ui_->user, StringView(label), 0, 0, enabled) != 0;
    }
    bool Selected(const std::string& label, bool selected) {
        return ui_->button_selected ? ui_->button_selected(ui_->user, StringView(label), 0, 0, selected, 1) != 0
                                    : ui_->button(ui_->user, StringView((selected ? "> " : "") + label), 0, 0) != 0;
    }
    void Check(const std::string& label, int& value) { ui_->checkbox(ui_->user, StringView(label), &value); }
    bool Column() { return ui_->table_next_column(ui_->user) != 0; }
    static std::string Price(int percent) {
        return percent > 0 ? "+" + std::to_string(percent) + "%" : percent < 0 ? std::to_string(percent) + "%" : "-";
    }
    // Quality 1..5 as buttons, the chosen one highlighted; counts (from a scan) follow each quality.
    bool QualityButtons(const std::string& id, int& quality, const std::array<int, kQualities>* counts) {
        bool changed{}, first{true};
        for (int q = 1; q <= kQualities; ++q) {
            if (counts && (*counts)[q - 1] < 0) continue;
            if (!std::exchange(first, false)) SameLine();
            const auto label = (counts ? std::to_string(q) + ":" + std::to_string((*counts)[q - 1]) : std::to_string(q)) +
                               "##" + id + "-" + std::to_string(q);
            if (Selected(label, quality == q) && quality != q) {
                quality = q;
                changed = true;
            }
        }
        return changed;
    }
    void StartStop(bool running, Kind start, Kind stop, bool ready) {
        if (running) {
            if (Button(T("workshop.action.stop", "Stop"))) Send(stop);
        } else if (Button(T("workshop.action.start", "Start"), ready && layoutError_.empty())) {
            Send(start);
        }
    }

    void DrawHatch() {
        auto& s = settings_;
        const bool running = shown_.hatching;
        StartStop(running, Kind::StartHatch, Kind::StopHatch, !s.eggKinds.empty());
        if (running) {
            SameLine();
            Text(F("workshop.hatch.running", "Running, {0} eggs queued", {std::to_string(shown_.hatched)}));
            if (shown_.cardSkipped > 0) {
                SameLine();
                Text(F("workshop.hatch.card_skipped", "{0} eggs skipped for lack of catch cards. Change the default capture card",
                    {std::to_string(shown_.cardSkipped)}));
            }
        }
        if (shown_.stakes.empty()) Text(T("workshop.hatch.no_stake", "No hatch stake in the home"));
        for (const auto& stake : shown_.stakes)
            Text(F("workshop.hatch.stake", "Hatch stake queue {0}/{1}, {2} hatched",
                   {std::to_string(stake.queued), std::to_string(stake.max), std::to_string(stake.ready)}));
        Check(T("workshop.hatch.collect", "Collect hatched kibo"), s.hatchCollect);
        if (shown_.kinds.empty()) return;
        if (!ui_->begin_table(ui_->user, StringView("workshop-eggs"), 3, CABBIRD_UI_TABLE_V1_SIZING_STRETCH_PROP, 0, 0)) return;
        ui_->table_next_row(ui_->user);
        if (Column()) Text(T("workshop.col.egg", "Egg"));
        if (Column()) Text(T("workshop.col.free", "Free"));
        if (Column()) Text(T("workshop.col.hatch", "Hatch"));
        for (const auto& kind : shown_.kinds) {
            ui_->table_next_row(ui_->user);
            if (Column()) Text(Label(kind.id, kind.name));
            if (Column()) Text(std::to_string(kind.free));
            if (Column()) {
                const auto at = std::find(s.eggKinds.begin(), s.eggKinds.end(), kind.id);
                int value = at != s.eggKinds.end();
                const auto label = (value ? std::to_string(at - s.eggKinds.begin() + 1) : std::string{}) + "##egg-" + std::to_string(kind.id);
                if (!running && ui_->checkbox(ui_->user, StringView(label), &value)) {
                    if (value && at == s.eggKinds.end() && s.eggKinds.size() < kMaximumEntries) s.eggKinds.push_back(kind.id);
                    if (!value) std::erase(s.eggKinds, kind.id);
                } else if (running) {
                    Text(value ? std::to_string(at - s.eggKinds.begin() + 1) : std::string{"-"});
                }
            }
        }
        ui_->end_table(ui_->user);
    }

    void DrawCook() {
        auto& s = settings_;
        const bool running = shown_.cooking;
        const bool any = std::any_of(s.cook.begin(), s.cook.end(), [](const CookJob& job) { return job.units > 0; });
        StartStop(running, Kind::StartCook, Kind::StopCook, any);
        if (running) {
            SameLine();
            Text(F("workshop.cook.running", "Running, {0} dishes ordered", {std::to_string(shown_.cooked)}));
        }
        if (!running) {
            SameLine();
            if (Button(T("workshop.action.scan", "Scan"), !shown_.recipes.empty())) Send(Kind::ScanCook);
            SameLine();
            if (Button(T("workshop.action.clear_targets", "Clear targets"))) s.cook.clear();
        }
        if (shown_.pots.empty()) Text(T("workshop.cook.no_site", "No cooking pot in the home"));
        for (const auto& pot : shown_.pots)
            Text(F("workshop.site", "Queue {0}/{1}, {2} in production, {3} ready",
                   {std::to_string(pot.queued), std::to_string(pot.max), std::to_string(pot.left), std::to_string(pot.done)}));
        Check(T("workshop.collect", "Collect finished products"), s.cookCollect);
        if (shown_.recipes.empty()) return;
        DrawCookDetail(running);
        std::vector<const CookRecipe*> visible;
        for (const auto& recipe : shown_.recipes)
            if (!recipe.locked) visible.push_back(&recipe);
        if (!ui_->begin_child(ui_->user, StringView("workshop-cook"), 0, 0, 0)) {
            ui_->end_child(ui_->user);
            return;
        }
        ui_items::Grid(ui_, "cook-grid", 320.f, visible.size(),
                       [&](std::size_t index) { CookCard(*visible[index], running); });
        ui_->end_child(ui_->user);
        std::erase_if(s.cook, [](const CookJob& job) { return job.units == 0 && job.quality == 1 && !job.custom; });
    }
    // One recipe card: the dish icon at the chosen quality, the name, the quality buttons, the
    // possible count, the target and what is left. No star glyph here.
    void CookCard(const CookRecipe& recipe, bool running) {
        auto& s = settings_;
        const auto* job = FindCook(s, recipe.id);
        int qualities{};
        for (const int product : recipe.products)
            if (product != 0) ++qualities;
        const bool single = qualities <= 1;
        int quality = single ? 1 : job ? std::clamp(job->quality, 1, kQualities) : 1;
        if (!single && recipe.products[static_cast<std::size_t>(quality - 1)] == 0) {
            // Fall back to the first grade this dish actually has, not blindly to grade 1.
            for (int grade = 1; grade <= kQualities; ++grade)
                if (recipe.products[static_cast<std::size_t>(grade - 1)] != 0) {
                    quality = grade;
                    break;
                }
        }
        if (job && job->quality != quality)
            if (auto* edit = EditCook(s, recipe.id)) edit->quality = quality;
        if (single && job && job->custom)
            if (auto* edit = EditCook(s, recipe.id)) edit->custom = 0;
        const auto id = std::to_string(recipe.id);
        if (Selected(Label(recipe.id, recipe.name) + "##cook-pick-" + id, detail_ == recipe.id))
            detail_ = detail_ == recipe.id ? 0 : recipe.id;
        PriceBadge(recipe.price);
        const auto scan = shown_.cookScan.find(recipe.id);
        const auto* scanned = scan == shown_.cookScan.end() ? nullptr : &scan->second;
        std::array<int, kQualities> valid{};
        for (int q = 1; q <= kQualities; ++q)
            valid[static_cast<std::size_t>(q - 1)] = recipe.products[static_cast<std::size_t>(q - 1)] == 0
                ? -1 : scanned ? (*scanned)[static_cast<std::size_t>(q - 1)] : 0;
        if (!single) {
            if (running) {
                Text(job && job->custom ? T("workshop.cook.custom", "Custom") : std::to_string(quality));
            } else if (QualityButtons("cook-quality-" + id, quality, &valid)) {
                if (auto* edit = EditCook(s, recipe.id)) edit->quality = quality;
            }
        }
        const auto possible = shown_.cookPossible.find(recipe.id);
        Text(F("produce.possible_line", "Possible {0}",
               {possible != shown_.cookPossible.end() ? std::to_string(possible->second)
                 : valid[static_cast<std::size_t>(quality - 1)] >= 0
                     ? std::to_string(valid[static_cast<std::size_t>(quality - 1)]) : std::string{"-"}}));
        if (running) {
            const auto left = shown_.cookLeft.find(recipe.id);
            if (left != shown_.cookLeft.end())
                Text(F("produce.left_line", "Left {0}", {std::to_string(left->second)}));
        } else {
            int units = job ? job->units : 0;
            if (ui_items::NumberField(ui_, T("produce.col.target", "Target") + "##cook-units-" + id, units, kMaximumUnits)) {
                if (auto* edit = EditCook(s, recipe.id)) edit->units = units;
            }
        }
    }
    // The picked recipe: its materials at the chosen quality and, when custom, a quality per material group.
    void DrawCookDetail(bool running) {
        const auto recipe = std::find_if(shown_.recipes.begin(), shown_.recipes.end(), [&](const CookRecipe& e) { return e.id == detail_; });
        if (recipe == shown_.recipes.end()) return;
        auto& s = settings_;
        Text(F("workshop.cook.detail", "{0} materials:", {Label(recipe->id, recipe->name)}));
        if (shown_.detail == detail_)
            for (const auto& material : shown_.detailMaterials)
                Text(F("workshop.material", "  {0} x{1} (have {2})",
                       {Label(material.item, material.name), std::to_string(material.per), std::to_string(material.have)}));
        if (running) return;
        const auto* job = FindCook(s, recipe->id);
        int custom = job ? job->custom : 0;
        if (ui_->checkbox(ui_->user, StringView(T("workshop.cook.custom_toggle", "Set a quality per material")), &custom)) {
            auto* edit = EditCook(s, recipe->id);
            if (!edit) return;
            edit->custom = custom;
            if (custom && edit->groups.empty())
                for (const auto& group : recipe->groups) edit->groups.push_back({group.group, edit->quality});
        }
        if (!custom) return;
        auto* found = EditCook(s, recipe->id);
        if (!found) return;
        auto& edit = *found;
        for (const auto& group : recipe->groups) {
            auto it = std::find_if(edit.groups.begin(), edit.groups.end(), [&](const GroupQuality& g) { return g.group == group.group; });
            if (it == edit.groups.end()) {
                edit.groups.push_back({group.group, edit.quality});
                it = edit.groups.end() - 1;
            }
            // Named after the group's material in the list above.
            std::string name = std::to_string(group.group);
            for (const auto& material : shown_.detailMaterials)
                if (std::any_of(group.items.begin(), group.items.end(), [&](const auto& pair) { return pair.second == material.item; }))
                    name = Label(material.item, material.name);
            Text(name);
            SameLine();
            QualityButtons("cook-group-" + std::to_string(group.group), it->quality, nullptr);
        }
    }

    // One card per product, laid out in as many columns as the window has room for. Region 0 is
    // the general production tab; 1..3 are the resonance stone table, the element stone furnace and
    // the alchemy table. All regions share the one production task and its target list.
    void DrawProduce(int region) {
        produceActive_ = true;
        auto& s = settings_;
        const bool running = shown_.producing;
        std::vector<const Product*> products;
        for (const auto& product : shown_.produce)
            if (product.region == region) products.push_back(&product);
        const bool any = std::any_of(s.produce.begin(), s.produce.end(), [](const GoodsJob& job) { return job.units > 0; });
        StartStop(running, Kind::StartProduce, Kind::StopProduce, any);
        if (running) {
            SameLine();
            Text(F("produce.run.running", "Running, {0} crafted", {std::to_string(shown_.produced)}));
        }
        if (!running) {
            if (Button(T("workshop.action.clear_targets", "Clear targets"))) s.produce.clear();
            SameLine();
            ui_items::NumberField(ui_, T("produce.option.rising_units", "Units per rising good") + "##rising-units", s.risingUnits, kMaximumUnits);
            s.risingUnits = std::max(1, s.risingUnits);
            SameLine();
            if (Button(T("produce.action.rising", "Fill rising goods"), !products.empty())) {
                for (const auto* product : products) {
                    if (product->price <= 0 || product->locked || product->materials.empty()) continue;
                    auto it = std::find_if(s.produce.begin(), s.produce.end(),
                        [&](const GoodsJob& job) { return job.recipe == product->recipe; });
                    if (it != s.produce.end()) it->units = s.risingUnits;
                    else if (s.produce.size() < kMaximumEntries) s.produce.push_back({product->recipe, s.risingUnits});
                }
            }
        }
        if (region == 0) {
            if (shown_.benches.empty()) Text(T("produce.no_site", "No production building in the home"));
            // Only buildings with something in their queue are listed; an idle home would otherwise
            // repeat one line per processing building above the cards.
            for (const auto& bench : shown_.benches)
                if (bench.queued > 0 || bench.left > 0 || bench.done > 0)
                    Text(F("workshop.site", "Queue {0}/{1}, {2} in production, {3} ready",
                           {std::to_string(bench.queued), std::to_string(bench.max), std::to_string(bench.left), std::to_string(bench.done)}));
        }
        Check(T("workshop.collect", "Collect finished products"), s.produceCollect);
        if (products.empty()) {
            if (region != 0) Text(T("produce.no_region", "No matching building in the home"));
            return;
        }
        DrawProduceSteps();
        const auto child = "workshop-produce-" + std::to_string(region);
        if (!ui_->begin_child(ui_->user, StringView(child), 0, 0, 0)) {
            ui_->end_child(ui_->user);
            return;
        }
        const auto grid = "produce-grid-" + std::to_string(region);
        ui_items::Grid(ui_, grid.c_str(), 300.f, products.size(),
                       [&](std::size_t index) { ProductCard(*products[index], running); });
        ui_->end_child(ui_->user);
        std::erase_if(s.produce, [](const GoodsJob& job) { return job.units == 0; });
    }
    void ProductCard(const Product& product, bool running) {
        auto& s = settings_;
        const auto id = std::to_string(product.recipe);
        if (Selected(Label(product.item, product.name) + "##produce-pick-" + id, produceDetail_ == product.item))
            produceDetail_ = produceDetail_ == product.item ? 0 : product.item;
        Text(F("produce.stock_line", "Stock {0}", {std::to_string(product.stock)}));
        SameLine();
        PriceBadge(product.price);
        if (!product.options.empty()) {
            const auto total = static_cast<int>(product.options.size());
            const auto selected = std::clamp(Choice(settings_, product.recipe), 0, total - 1);
            const auto& option = product.options[static_cast<std::size_t>(selected)];
            if (!running && Button("<##produce-option-prev-" + id))
                SetChoice(settings_, product.recipe, (selected + total - 1) % total);
            Text(F("produce.option.source", "{0} x{1}", {Label(option.item, option.name), std::to_string(option.per)}));
            SameLine();
            if (!running && Button(">##produce-option-next-" + id))
                SetChoice(settings_, product.recipe, (selected + 1) % total);
        }
        const auto possible = shown_.producePossible.find(product.item);
        Text(F("produce.possible_line", "Possible {0}",
               {possible != shown_.producePossible.end() ? std::to_string(possible->second) : std::string{"-"}}));
        if (running) {
            const auto left = shown_.produceLeft.find(product.recipe);
            if (left != shown_.produceLeft.end())
                Text(F("produce.left_line", "Left {0}", {std::to_string(left->second)}));
        } else if (product.locked) {
            Text(T("workshop.locked", "Locked"));
        } else if (!product.materials.empty() || !product.options.empty()) {
            auto it = std::find_if(s.produce.begin(), s.produce.end(),
                [&](const GoodsJob& job) { return job.recipe == product.recipe; });
            int units = it == s.produce.end() ? 0 : it->units;
            if (ui_items::NumberField(ui_, T("produce.col.target", "Target") + "##produce-units-" + id, units, kMaximumUnits)) {
                if (it != s.produce.end()) it->units = units;
                else if (units > 0 && s.produce.size() < kMaximumEntries) s.produce.push_back({product.recipe, units});
            }
        }
    }

    // The picked product: its price, its materials per craft and the full step table of the target.
    void DrawProduceSteps() {
        if (produceDetail_ <= 0) return;
        const auto product = std::find_if(shown_.produce.begin(), shown_.produce.end(),
            [&](const Product& entry) { return entry.item == produceDetail_; });
        if (product == shown_.produce.end()) return;
        Text(F("produce.detail.title", "{0} in steps", {Label(product->item, product->name)}));
        if (product->price != 0) {
            Text(T("produce.detail.price_label", "Today's price"));
            SameLine();
            PriceBadge(product->price);
        }
        for (const auto& material : product->materials)
            Text(F("workshop.material", "  {0} x{1} (have {2})",
                   {Label(material.item, material.name), std::to_string(material.per), std::to_string(material.have)}));
        if (shown_.produceDetail != produceDetail_ || shown_.produceSteps.empty()) return;
        if (!ui_->begin_child(ui_->user, StringView("produce-steps"), 0, 160, 0)) {
            ui_->end_child(ui_->user);
            return;
        }
        if (ui_->begin_table(ui_->user, StringView("produce-steps-table"), 4, CABBIRD_UI_TABLE_V1_SIZING_STRETCH_PROP, 0, 0)) {
            ui_->table_next_row(ui_->user);
            if (Column()) Text(T("produce.detail.material", "Material"));
            if (Column()) Text(T("produce.detail.need", "Needed"));
            if (Column()) Text(T("produce.col.stock", "Stock"));
            if (Column()) Text(T("produce.detail.short", "Short"));
            for (const auto& line : shown_.produceSteps) {
                ui_->table_next_row(ui_->user);
                if (Column())
                    Text(std::string(static_cast<std::size_t>(std::max(0, line.depth)) * 2, ' ') + Label(line.item, line.name));
                if (Column()) Text(std::to_string(line.need));
                if (Column()) Text(std::to_string(line.have));
                if (Column()) Text(line.craftable ? std::string{} : std::to_string(std::max(0, line.need - line.have)));
            }
            ui_->end_table(ui_->user);
        }
        ui_->end_child(ui_->user);
    }

    void DrawOptions() {
        auto& s = settings_;
        ui_->set_next_item_width(ui_->user, 160);
        ui_->slider_float(ui_->user, StringView(T("workshop.option.interval", "Check interval (s)")), &s.interval, kInterval.low, kInterval.high);
        s.interval = std::clamp(s.interval, kInterval.low, kInterval.high);
        ui_->set_next_item_width(ui_->user, 160);
        ui_->slider_float(ui_->user, StringView(T("workshop.option.confirm", "Request confirm wait (s)")), &s.confirmWait,
                          kConfirmWait.low, kConfirmWait.high);
        s.confirmWait = std::clamp(s.confirmWait, kConfirmWait.low, kConfirmWait.high);
    }
    void DrawLog() {
        if (!ui_->begin_child(ui_->user, StringView("workshop-log"), 0, 0, 0)) {
            ui_->end_child(ui_->user);
            return;
        }
        for (auto it = shown_.log.rbegin(); it != shown_.log.rend(); ++it) Wrapped(*it);
        ui_->end_child(ui_->user);
    }
    void DrawContent() {
        const auto now = Clock::now();
        produceTab_ = produceActive_;
        produceActive_ = false;
        if (now >= nextRefresh_ || detail_ != sentDetail_ || produceDetail_ != sentProduceDetail_ ||
            produceTab_ != sentProduceTab_) {
            nextRefresh_ = now + 3s;
            sentDetail_ = detail_;
            sentProduceDetail_ = produceDetail_;
            sentProduceTab_ = produceTab_;
            Send(Kind::Refresh);
        }
        if (!layoutError_.empty()) Wrapped(F("workshop.status.error", "Error: {0}", {layoutError_}));
        else if (!shown_.error.empty()) Wrapped(F("workshop.status.error", "Error: {0}", {shown_.error}));
        int resume = resumeEnabled_.load() ? 1 : 0;
        if (ui_->checkbox(ui_->user, StringView(T("workshop.option.resume", "Continue running tasks after the next login")), &resume)) {
            resumeEnabled_.store(resume != 0);
            Send(Kind::Options);  // the game side saves the new choice
            Exchange();
        }
        if (!ui_->begin_tab_bar(ui_->user, StringView("workshop-tabs"), 0)) return;
        const auto tab = [&](const std::string& label, auto&& body) {
            if (ui_->begin_tab_item(ui_->user, StringView(label), nullptr, 0, 1)) {
                body();
                ui_->end_tab_item(ui_->user);
            }
        };
        tab(T("workshop.tab.hatch", "Hatching"), [&] { DrawHatch(); });
        tab(T("workshop.tab.cook", "Cooking"), [&] { DrawCook(); });
        tab(T("workshop.tab.produce", "Production"), [&] { DrawProduce(0); });
        tab(T("workshop.tab.resonance", "Resonance"), [&] { DrawProduce(1); });
        tab(T("workshop.tab.element", "Element"), [&] { DrawProduce(2); });
        tab(T("workshop.tab.alchemy", "Alchemy"), [&] { DrawProduce(3); });
        tab(T("workshop.tab.options", "Options"), [&] { DrawOptions(); });
        tab(T("workshop.tab.log", "Log"), [&] { DrawLog(); });
        ui_->end_tab_bar(ui_->user);
    }

    const Localizer* text_{};
    const CabbirdCoreServiceV1* core_{};
    const CabbirdUiServiceV1* ui_{};
    ConfigStore config_;
    ConfigStore resume_;
    std::atomic_bool resumeEnabled_{true};  // Render writes, Game reads
    Resume resumeSaved_;                    // Game: last state written
    std::vector<Command> resumed_;          // Load fills, Game sends once: the last session's runs
    Home hatchHome_, cookHome_, produceHome_;
    bool hatchCardWarned_{};  // the unreadable catch cards were logged for this hatching run
    Layout layout_;  // from the package Profile, immutable after Bind
    std::string layoutError_;

    // Render-owned.
    Settings settings_;
    std::vector<Command> outbox_;
    Shared shown_;
    Clock::time_point nextRefresh_{};
    int detail_{}, sentDetail_{-1};
    int produceDetail_{}, sentProduceDetail_{-1};
    bool produceActive_{}, produceTab_{}, sentProduceTab_{};

    // Shared; render only try_locks.
    std::mutex lock_;
    std::vector<Command> inbox_;
    Shared status_;

    // Game-owned.
    native::Cache metadata_;
    Hatchery hatchery_;
    Producer cook_, produce_;
    std::map<int, std::set<int>> cookSites_, productSites_;
    std::map<int, std::array<int, kQualities>> cookProducts_;
    std::map<int, std::vector<Material>> materialGroups_;
    std::set<std::int32_t> productionGroups_;
    std::map<std::int32_t, int> regionByGroup_;
    std::vector<RegionRule> regionRules_;
    std::size_t buildingsSeen_{};
    Clock::time_point nextDiscover_{};
    bool produceTabSeen_{};
    std::vector<Command> work_;
    Shared local_;
    Settings hatchRun_, cookRun_, produceRun_, settingsSeen_;
    bool hatching_{}, cooking_{}, producing_{};
    Clock::time_point nextTick_{};
};
} // namespace cabbird::plugins::workshop
