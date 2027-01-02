#pragma once

// Workshop tab: hatches eggs of the chosen kinds, cooks dishes and crafts goods for the trading post.
// - Hatching keeps every hatch stake queue full with eggs of the chosen kinds (locked eggs are kept) and
//   collects finished hatches until stopped.
// - Cooking orders a number of dishes per recipe. Materials keep one quality (the game's own default set
//   for the chosen quality) unless the recipe has its own quality per material group.
// - Goods: a number per good, or each good whose price rises today; raw materials are not goods.
// The game work lives in workshop_native.hpp.
// Runs still going when the game closes are saved with what they have left and picked up in the next session.
// Bind in Load, Draw in Render, Update and Cleanup in Game, Stop in Lifecycle.
#include "workshop_native.hpp"
#include "mill_panel.hpp"
#include "cabbird/plugin_support/spatial.hpp"
#include "cabbird/sdk/localization.hpp"
#include "cabbird/sdk/profile.hpp"
#include "cabbird/sdk/services/il2cpp.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <deque>
#include <exception>
#include <limits>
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
    std::vector<int> stars;              // optional per-star targets, index 0..4 = 1..5 star
    bool operator==(const CookJob&) const = default;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(CookJob, recipe, quality, units, custom, groups, stars)
struct GoodsJob {
    int recipe{}, units{};
    bool operator==(const GoodsJob&) const = default;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(GoodsJob, recipe, units)
struct GoodsPick {
    int recipe{}, item{};  // chosen optional material item id
    bool operator==(const GoodsPick&) const = default;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(GoodsPick, recipe, item)

// Kept apart from the settings so a saved run never changes what the player set.
struct Resume {
    int enabled{1};
    int hatch{0}, cook{0}, goods{0};
    std::vector<GoodsJob> cookLeft, goodsLeft;  // recipe and units each run still had to order
    std::vector<int> rising;                     // rising mode: the rising goods the goods left belong to
    int goodsCategory{-1};                       // 0..5 active goods tab; -1 legacy unfiltered run
    bool operator==(const Resume&) const = default;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Resume, enabled, hatch, cook, goods, cookLeft, goodsLeft, rising, goodsCategory)

struct Settings {
    std::vector<int> eggKinds;  // in priority order
    int hatchCollect{1};
    std::vector<int> eggAffixes;  // hatch only eggs carrying any selected affix; empty = all
    int hatchPrismaticFlash{};    // use the prismatic star card only on eggs with 必定闪光
    std::vector<std::uint32_t> prismaticEggGuids;  // explicitly chosen guaranteed-flash eggs to give the prismatic card
    std::vector<CookJob> cook;
    int facilityPolicy{}, cookWaitMaterials{1}, goodsWaitMaterials{1};
    std::vector<std::uint32_t> disabledBuildings;
    int cookCollect{1};
    int cookAnyQuality{};    // selected recipes keep cooking whichever quality currently has enough materials
    int goodsMode{0};  // 0 manual targets, 1 every good whose price rises today
    int goodsMaterials{};  // legacy persisted field kept for config compatibility; unused
    int charcoalWood{};  // 0 auto; 300000 soft wood, 300001 hard wood (legacy single-recipe pick)
    std::vector<GoodsPick> goodsPicks;  // explicit optional material choice per recipe
    std::vector<GoodsJob> goods;
    std::vector<int> favoriteCook;   // recipe ids marked with the star button
    std::vector<int> favoriteGoods;  // goods/recipes marked with the star button
    int risingUnits{10};
    int goodsCollect{1};
    float interval{2.f};     // seconds between two checks
    float confirmWait{5.f};  // seconds a request may take before it counts as refused
    bool operator==(const Settings&) const = default;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Settings, eggKinds, hatchCollect, eggAffixes, hatchPrismaticFlash, prismaticEggGuids, cook, cookCollect, cookAnyQuality, goodsMode, goodsMaterials, charcoalWood, goodsPicks, goods,
                                                risingUnits, goodsCollect, interval, confirmWait, favoriteCook, favoriteGoods,
                                                facilityPolicy, disabledBuildings, cookWaitMaterials, goodsWaitMaterials)

class Panel final {
    static constexpr std::size_t kLogLines = 80;
    static constexpr std::size_t kMaximumEntries = 256;
    static constexpr std::int64_t kMaximumId = 99999999, kMaximumUnits = 100000;
    static constexpr int kQualities = 5;
    static constexpr int kStarKeyScale = 100000000;  // quality key = quality * scale + recipe
    struct Range2 { float low, high; };
    static constexpr Range2 kInterval{1.f, 30.f}, kConfirmWait{2.f, 30.f};

    enum class Kind { StartHatch, StopHatch, StartCook, StopCook, StartGoods, StopGoods, Refresh, ScanCook, Options };
    struct Command {
        Kind kind{};
        Settings settings;
        int detail{};  // Refresh: the cooking recipe whose materials are shown
        bool resumed{};  // Start: picked up from the last session
        int goodsCategory{};  // goods tab (0..5), resume bitmask (-1..63), or -1 unfiltered
    };
    struct Home { bool seen{}, waiting{}; };  // a run's sites: worked with once; gone now, waiting for the home to load
    struct Shared {
        bool hatching{}, cooking{}, crafting{}, cookWaiting{}, goodsWaiting{};
        bool cookAnyQuality{};
        std::vector<Stake> stakes;
        std::vector<EggKind> kinds;
        std::vector<int> eggAffixes;
        std::map<int, std::string> affixNames;
        std::vector<HatchingEgg> hatchingEggs;
        std::vector<HatchingEgg> guaranteedFlashEggs;
        std::vector<CookRecipe> recipes;
        std::vector<Site> pots;
        std::map<int, int> cookPossible;  // recipe -> units the stock allows with the job's materials
        std::map<int, std::array<int, kQualities>> cookScan;  // recipe -> units per quality, -1 = no such quality
        int detail{};
        std::array<std::vector<Material>, kQualities> detailMaterialsStars;
        std::array<int, kQualities> detailPossible{};
        std::vector<Good> goods;
        std::vector<Site> benches;
        std::map<int, int> cookLeft, goodsLeft;
        std::map<int, int> goodsStoppedLeft;  // remaining targets captured when the user stops a goods category
        std::uint64_t goodsStopVersion{};
        std::uint64_t hatched{}, cooked{}, crafted{}, collected{};
        int cardSkipped{};  // wanted eggs skipped for lack of catch cards at the last check
        std::string error;
        std::deque<std::string> log;
        std::uint64_t version{};
    };

public:
    CabbirdStatusV1 Bind(const CabbirdHostApiV1* host, const Localizer& text, const CabbirdCoreServiceV1* core,
                         std::atomic<std::uint64_t>* materials) {
        materials_ = materials;
        text_ = &text;
        core_ = core;
        const auto status = config_.Bind(host, "home-automation-workshop", Schema());
        if (!Succeeded(status)) return status;
        try {
            if (const auto json = config_.Read()) {
                auto loaded = json->get<Settings>();
                if (loaded.facilityPolicy == 2) loaded.facilityPolicy = 1;
                if (Valid(loaded)) settings_ = std::move(loaded);
            }
        } catch (...) {
            Log("invalid saved workshop settings; using defaults");
        }
        const auto resume = resume_.Bind(host, "home-automation-workshop-resume", ResumeSchema());
        if (!Succeeded(resume)) return resume;
        try {
            if (const auto json = resume_.Read()) Restore(json->get<Resume>());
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
                           read("goodsTabId"), read("goodsItemType")};
                const auto optional = [&](const char* key, int& field) {
                    if (value.layout.contains(key)) field = read(key);
                };
                optional("furnaceGroupId", layout_.furnaceGroup);
                optional("smeltGroupId", layout_.smeltGroup);
                optional("tanneryTableGroupId", layout_.tanneryTableGroup);
                optional("tanneryGroupId", layout_.tanneryGroup);
                optional("spinningWheelGroupId", layout_.spinningWheelGroup);
                optional("textileGroupId", layout_.textileGroup);
                optional("elementFurnaceGroupId", layout_.elementFurnaceGroup);
                optional("resonanceGroupId", layout_.resonanceGroup);
                optional("alchemyGroupId", layout_.alchemyGroup);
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
        const auto now = Clock::now();
        const auto version = materials_->load();
        if (version != seenMaterials_) {
            seenMaterials_ = version;
            // Coalesce burst harvests/collections (e.g. 8 crops in 400ms steps) into one recheck.
            const auto wakeup = now + 3s;
            if (cooking_ && local_.cookWaiting) {
                cookRetry_ = std::min(cookRetry_, wakeup);
                nextTick_ = std::min(nextTick_, wakeup);
            }
            if (crafting_ && local_.goodsWaiting) {
                goodsRetry_ = std::min(goodsRetry_, wakeup);
                nextTick_ = std::min(nextTick_, wakeup);
            }
        }
        // A layout error keeps the last session's runs for a build that can read the home.
        const bool resume = !resumed_.empty() && layoutError_.empty();
        if (work_.empty() && !resume && !(Running() && now >= nextTick_)) return;
        static_cast<void>(il2cpp->with_runtime_v2(il2cpp->user, Work, this));
        std::scoped_lock guard(lock_);
        status_ = local_;
    }
    void Cleanup() {
        hatching_ = cooking_ = crafting_ = false;
        materialRows_.clear();
        pendingCollections_.clear();
        buildingNames_.clear();
        affixCacheLoaded_ = false;
        cachedAffixes_.clear();
        cachedAffixNames_.clear();
        cookRetry_ = goodsRetry_ = {};
        seenMaterials_ = 0;
        work_.clear();
        hatchery_.Reset();
        cook_.Reset();
        goods_.Reset();
        local_.hatching = local_.cooking = local_.crafting = false;
        local_.cookWaiting = local_.goodsWaiting = false;
        local_.cardSkipped = 0;
        ++local_.version;
        std::scoped_lock guard(lock_);
        inbox_.clear();
        status_ = local_;
    }

    // Render domain.
    void Draw(const CabbirdUiServiceV1* ui) {
        if (!ui->begin_tab_bar || !ui->end_tab_bar || !ui->begin_tab_item || !ui->end_tab_item || !ui->begin_table ||
            !ui->table_next_row || !ui->table_next_column || !ui->end_table || !ui->begin_child || !ui->end_child ||
            !ui->button || !ui->button_enabled || !ui->checkbox || !ui->input_text || !ui->input_uint32 || !ui->same_line ||
            !ui->separator || !ui->set_next_item_width || !ui->slider_float || !ui->text || !ui->text_wrapped)
            return;
        ui_ = ui;
        fields_.Measure(ui);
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
        auto cook = ObjectSchema({{"recipe", id}, {"quality", IntegerSchema(1, kQualities)},
            {"units", IntegerSchema(0, kMaximumUnits)}, {"custom", ToggleSchema()}, {"groups", ListSchema(group)},
            {"stars", ListSchema(IntegerSchema(0, kMaximumUnits))}});
        // Existing workshop configs predate per-star targets.
        auto cookRequired = Json::array();
        for (const auto& key : cook["required"]) if (key != "stars") cookRequired.push_back(key);
        cook["required"] = std::move(cookRequired);
        const auto goods = ObjectSchema({{"recipe", id}, {"units", IntegerSchema(0, kMaximumUnits)}});
        const auto pick = ObjectSchema({{"recipe", id}, {"item", id}});
        auto schema = ObjectSchema({{"eggKinds", ListSchema(id)}, {"hatchCollect", ToggleSchema()},
                             {"eggAffixes", ListSchema(IntegerSchema(1, 2147483647))},
                             {"hatchPrismaticFlash", ToggleSchema()},
                             {"prismaticEggGuids", ListSchema(IntegerSchema(1, 4294967295))},
                             {"cook", ListSchema(cook)}, {"cookCollect", ToggleSchema()}, {"cookAnyQuality", ToggleSchema()},
                             {"goodsMode", IntegerSchema(0, 1)}, {"goodsMaterials", IntegerSchema(0, 2)}, {"charcoalWood", IntegerSchema(0, 300001)}, {"goodsPicks", ListSchema(pick)}, {"goods", ListSchema(goods)},
                             {"risingUnits", IntegerSchema(1, kMaximumUnits)}, {"goodsCollect", ToggleSchema()},
                             {"interval", NumberSchema(kInterval.low, kInterval.high)},
                             {"confirmWait", NumberSchema(kConfirmWait.low, kConfirmWait.high)},
                             {"favoriteCook", ListSchema(id)}, {"favoriteGoods", ListSchema(id)}});
        auto& props = schema["properties"];
        props["facilityPolicy"] = IntegerSchema(0, 1);
        props["disabledBuildings"] = ListSchema(IntegerSchema(1, 4294967295));
        props["cookWaitMaterials"] = props["goodsWaitMaterials"] = ToggleSchema();
        return schema;
    }
    static Json ResumeSchema() {
        const auto left = ObjectSchema({{"recipe", IntegerSchema(1, kStarKeyScale * kQualities + kMaximumId)},
                                       {"units", IntegerSchema(1, kMaximumUnits)}});
        auto schema = ObjectSchema({{"enabled", ToggleSchema()}, {"hatch", ToggleSchema()}, {"cook", ToggleSchema()},
                                    {"goods", ToggleSchema()}, {"cookLeft", ListSchema(left)}, {"goodsLeft", ListSchema(left)},
                                    {"rising", ListSchema(IntegerSchema(1, kMaximumId))}, {"goodsCategory", IntegerSchema(-1, 63)}});
        // Old resume files predate goodsCategory; keep the new field optional.
        auto required = Json::array();
        for (const auto& key : schema["required"]) if (key != "goodsCategory") required.push_back(key);
        schema["required"] = std::move(required);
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
        for (auto& job : run.cook) {
            int legacyLeft = -1;
            std::vector<int> stars(kQualities, 0);
            bool qualitySaved{};
            for (const auto& entry : saved.cookLeft) {
                if (StarKeyRecipe(entry.recipe) != job.recipe) continue;
                const int quality = StarKeyQuality(entry.recipe);
                if (quality == 0) legacyLeft = entry.units;
                else if (quality >= 1 && quality <= kQualities) {
                    stars[quality - 1] = entry.units;
                    qualitySaved = true;
                }
            }
            if (qualitySaved || HasStarTargets(job)) {
                job.stars = std::move(stars);
                job.units = 0;
                job.quality = 1;
            } else if (legacyLeft >= 0) {
                job.units = legacyLeft;
            } else {
                job.units = 0;
            }
        }
        if (run.goodsMode == 0)
            for (auto& job : run.goods) job.units = left(saved.goodsLeft, job.recipe);
        if (!Valid(run)) return;
        const auto anyGoods = [](const auto& jobs) {
            return std::any_of(jobs.begin(), jobs.end(), [](const auto& e) { return e.units > 0; });
        };
        const auto anyCook = [](const auto& jobs) {
            return std::any_of(jobs.begin(), jobs.end(), [](const CookJob& e) { return CookTargetUnits(e) > 0; });
        };
        // With nothing left to order, a run that collects still has products to pick up.
        if (saved.hatch && !run.eggKinds.empty()) resumed_.push_back({Kind::StartHatch, run, 0, true});
        if (saved.cook && (anyCook(run.cook) || run.cookCollect)) resumed_.push_back({Kind::StartCook, run, 0, true});
        if (saved.goods && (run.goodsMode == 1 || anyGoods(run.goods) || run.goodsCollect))
            resumed_.push_back({Kind::StartGoods, run, 0, true, saved.goodsCategory});
        if (saved.goods && run.goodsMode == 1) {
            std::map<int, int> goodsLeft;
            for (const auto& job : saved.goodsLeft) goodsLeft[job.recipe] = job.units;
            risingResume_.emplace(std::set<int>(saved.rising.begin(), saved.rising.end()), std::move(goodsLeft));
        }
    }
    // What the runs still going when the game closes need; written from Game whenever it changes.
    void SaveResume() {
        if (!resumed_.empty()) return;  // the last session's runs are not picked up yet: keep them
        const bool enabled = resumeEnabled_.load();
        Resume state{enabled ? 1 : 0, enabled && hatching_, enabled && cooking_, enabled && crafting_, {}, {}, {}, -1};
        int goodsMask = 0;
        for (int category : goodsActive_) goodsMask |= 1 << category;
        state.goodsCategory = crafting_ ? goodsMask : -1;
        const auto list = [](const std::map<int, int>& left, std::vector<GoodsJob>& out) {
            for (const auto& [recipe, units] : left)
                if (units > 0 && out.size() < kMaximumEntries)
                    out.push_back({recipe, static_cast<int>(std::min<std::int64_t>(units, kMaximumUnits))});
        };
        if (state.cook) list(local_.cookLeft, state.cookLeft);
        if (state.goods) list(local_.goodsLeft, state.goodsLeft);
        if (state.goods && goodsRun_.goodsMode == 1) state.rising.assign(rising_.begin(), rising_.end());
        if (state == resumeSaved_) return;
        if (resume_.Queue(Json(state))) resumeSaved_ = std::move(state);
        else Log("workshop runs could not be queued for saving");
    }
    // Preserve a resumed run while the home is still loading.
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
               s.eggAffixes.size() <= kMaximumEntries && std::all_of(s.eggAffixes.begin(), s.eggAffixes.end(),
                   [](int value) { return value > 0; }) &&
               s.prismaticEggGuids.size() <= kMaximumEntries &&
               s.cook.size() <= kMaximumEntries &&
               std::all_of(s.cook.begin(), s.cook.end(), [&](const CookJob& job) {
                   return id(job.recipe) && quality(job.quality) && units(job.units) && Toggle(job.custom) &&
                          (job.stars.empty() || (job.stars.size() == static_cast<std::size_t>(kQualities) &&
                              std::all_of(job.stars.begin(), job.stars.end(), units))) &&
                          job.groups.size() <= kMaximumEntries &&
                          std::all_of(job.groups.begin(), job.groups.end(),
                                      [&](const GroupQuality& g) { return id(g.group) && quality(g.quality); });
               }) &&
               s.goods.size() <= kMaximumEntries &&
               std::all_of(s.goods.begin(), s.goods.end(), [&](const GoodsJob& job) { return id(job.recipe) && units(job.units); }) &&
               s.goodsPicks.size() <= kMaximumEntries &&
               std::all_of(s.goodsPicks.begin(), s.goodsPicks.end(), [&](const GoodsPick& pick) { return id(pick.recipe) && id(pick.item); }) &&
               (s.goodsMode == 0 || s.goodsMode == 1) && s.risingUnits >= 1 && s.risingUnits <= kMaximumUnits &&
               s.facilityPolicy >= 0 && s.facilityPolicy <= 1 && s.disabledBuildings.size() <= kMaximumEntries &&
               Toggle(s.cookWaitMaterials) && Toggle(s.goodsWaitMaterials) &&
               Toggle(s.hatchCollect) && Toggle(s.hatchPrismaticFlash) && Toggle(s.cookCollect) && Toggle(s.goodsCollect) &&
               (s.charcoalWood == 0 || s.charcoalWood == 300000 || s.charcoalWood == 300001) &&
               s.favoriteCook.size() <= kMaximumEntries &&
               std::all_of(s.favoriteCook.begin(), s.favoriteCook.end(), id) &&
               s.favoriteGoods.size() <= kMaximumEntries &&
               std::all_of(s.favoriteGoods.begin(), s.favoriteGoods.end(), id) &&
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
    static bool IsFavorite(const std::vector<int>& favorites, int id) {
        return std::find(favorites.begin(), favorites.end(), id) != favorites.end();
    }
    static void ToggleFavorite(std::vector<int>& favorites, int id) {
        if (const auto it = std::find(favorites.begin(), favorites.end(), id); it != favorites.end())
            favorites.erase(it);
        else if (favorites.size() < kMaximumEntries) favorites.push_back(id);
    }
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
    static int StarKey(int recipe, int quality) { return quality * kStarKeyScale + recipe; }
    static int StarKeyRecipe(int key) { return key >= kStarKeyScale ? key % kStarKeyScale : key; }
    static int StarKeyQuality(int key) { return key >= kStarKeyScale ? key / kStarKeyScale : 0; }
    static bool HasStarTargets(const CookJob& job) {
        return job.stars.size() == static_cast<std::size_t>(kQualities);
    }
    static std::vector<int> StarTargets(const CookJob& job) {
        if (HasStarTargets(job)) return job.stars;
        std::vector<int> result(kQualities);
        if (job.quality >= 1 && job.quality <= kQualities) result[job.quality - 1] = job.units;
        return result;
    }
    static int CookTargetUnits(const CookJob& job) {
        int total{};
        for (const int units : StarTargets(job)) total += units;
        return total;
    }
    static int CookLeftForRecipe(const Shared& shared, int recipe) {
        int total{};
        for (const auto& [key, units] : shared.cookLeft)
            if (StarKeyRecipe(key) == recipe) total += units;
        return total;
    }
    // Each accepted order reduces the saved target too, so stopping and
    // restarting continues from what is still outstanding instead of redoing it.
    static void SyncCookTargets(Settings& settings, const Shared& shared) {
        for (auto& job : settings.cook) {
            if (HasStarTargets(job)) {
                for (int quality = 1; quality <= kQualities; ++quality) {
                    const auto left = shared.cookLeft.find(StarKey(job.recipe, quality));
                    job.stars[quality - 1] = left == shared.cookLeft.end() ? 0 : left->second;
                }
            } else {
                const auto left = shared.cookLeft.find(job.recipe);
                job.units = left == shared.cookLeft.end() ? 0 : left->second;
            }
        }
    }
    static void CollapseCookStars(Settings& settings) {
        for (auto& job : settings.cook) {
            if (!HasStarTargets(job)) continue;
            int total{};
            for (const int units : job.stars)
                total = static_cast<int>(std::min<std::int64_t>(kMaximumUnits, static_cast<std::int64_t>(total) + units));
            job.units = total;
            job.stars.clear();
            job.quality = 1;
        }
    }
    // Goods targets follow the confirmed orders just like cooking. The map in
    // Shared is the source of truth while a run exists; stopping a category
    // snapshots what was left so its target field keeps that remainder too.
    void SyncGoodsTargets(const Shared& shared) {
        if (settings_.goodsMode != 0) {
            goodsLeftSeen_.clear();
            return;
        }
        if (shared.goodsStopVersion != goodsStopVersionSeen_) {
            for (auto& job : settings_.goods) {
                const auto left = shared.goodsStoppedLeft.find(job.recipe);
                if (left != shared.goodsStoppedLeft.end()) job.units = left->second;
            }
            goodsStopVersionSeen_ = shared.goodsStopVersion;
            goodsLeftSeen_.clear();
        }
        if (shared.crafting) {
            std::set<int> nowLeft;
            for (auto& job : settings_.goods) {
                const auto left = shared.goodsLeft.find(job.recipe);
                if (left != shared.goodsLeft.end()) {
                    job.units = left->second;
                    nowLeft.insert(job.recipe);
                } else if (goodsLeftSeen_.contains(job.recipe)) {
                    job.units = 0;  // this target has just been fully accepted
                }
            }
            goodsLeftSeen_ = std::move(nowLeft);
        } else if (!goodsLeftSeen_.empty()) {
            for (auto& job : settings_.goods) {
                if (!goodsLeftSeen_.contains(job.recipe)) continue;
                const auto left = shared.goodsLeft.find(job.recipe);
                job.units = left == shared.goodsLeft.end() ? 0 : left->second;
            }
            goodsLeftSeen_.clear();
        }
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
    bool Running() const { return hatching_ || cooking_ || crafting_; }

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
    std::string GoodName(int recipe) const {
        for (const auto& entry : local_.goods) if (entry.id == recipe) return Label(recipe, entry.name);
        return std::to_string(recipe);
    }
    void Refresh(Runtime& r, int detail, const Settings& settings, bool full = true) {
        if (full || hatching_) {
            local_.stakes = hatchery_.Stakes(r);
            if (!affixCacheLoaded_) {
                cachedAffixes_ = hatchery_.AffixIds(r);
                cachedAffixNames_.clear();
                for (const int affix : cachedAffixes_) cachedAffixNames_[affix] = hatchery_.AffixName(r, affix);
                if (!cachedAffixes_.empty()) affixCacheLoaded_ = true;
            }
            local_.eggAffixes = cachedAffixes_;
            local_.affixNames = cachedAffixNames_;
            if (full) {
                local_.hatchingEggs = hatchery_.Hatching(r);
                local_.guaranteedFlashEggs = hatchery_.GuaranteedFlashEggs(r);
                local_.kinds = hatchery_.Kinds(r, settings.eggAffixes);
                DistinguishEggNames(local_.kinds);
            }
        }
        if (full || cooking_) {
            local_.recipes = CookRecipes(r, layout_, cookSites_, &buildingNames_);
            local_.pots = cook_.Sites(r, CookBuildings(r, layout_, &buildingNames_));
            home::ObserveCollections(local_.pots, pendingCollections_, *materials_);
        }
        if (full || crafting_) {
            std::vector<std::pair<int, int>> goodsChoices;
            for (const auto& pick : settings.goodsPicks) goodsChoices.emplace_back(pick.recipe, pick.item);
            if (settings.charcoalWood == 300000 || settings.charcoalWood == 300001) goodsChoices.emplace_back(301002, settings.charcoalWood);
            local_.goods = Goods(r, layout_, goodsSites_, true, settings.charcoalWood, goodsChoices, materialRows_, &buildingNames_);
            local_.benches = goods_.Sites(r, GoodsBuildings(r, layout_, true, &buildingNames_));
            home::ObserveCollections(local_.benches, pendingCollections_, *materials_);
        }
        if (!full) return;
        local_.cookPossible.clear();
        local_.detail = detail;
        for (auto& materials : local_.detailMaterialsStars) materials.clear();
        local_.detailPossible.fill(-1);
        for (const auto& recipe : local_.recipes) {
            const auto* job = FindCook(settings, recipe.id);
            const bool selected = recipe.id == detail;
            if (!selected && (!job || CookTargetUnits(*job) <= 0)) continue;
            const auto overrides = job ? Overrides(*job) : std::map<int, int>{};
            const auto possibleFor = [](const std::vector<Material>& materials) {
                int possible = materials.empty() ? 0 : INT32_MAX;
                for (const auto& material : materials)
                    possible = std::min(possible, material.per > 0 ? material.have / material.per : 0);
                return possible;
            };
            if (selected) {
                for (int quality = 1; quality <= kQualities; ++quality) {
                    if (!CookProduct(r, recipe.id, quality)) continue;
                    auto materials = CookMaterials(r, recipe, quality, overrides);
                    local_.detailPossible[quality - 1] = possibleFor(materials);
                    local_.detailMaterialsStars[quality - 1] = std::move(materials);
                }
            }
            if (job && !HasStarTargets(*job)) {
                const auto materials = CookMaterials(r, recipe, job->quality, overrides);
                local_.cookPossible[recipe.id] = possibleFor(materials);
            }
        }
    }

    struct Messages {
        const char *noSiteKey, *noSite, *sentKey, *sent, *refusedKey, *refused, *doneKey, *done, *shortKey, *shortage;
    };
    static constexpr Messages kCookMessages{
        "workshop.log.cook_no_site", "Cooking stopped: no compatible cooking facility enabled",
        "workshop.log.cooked", "Cooking {0} x{1}", "workshop.log.cook_refused", "{0} was not taken, skipped this run",
        "workshop.log.cook_done", "Cooking finished: every target is done",
        "workshop.log.cook_short", "Cooking stopped: not enough materials for the remaining targets"};
    static constexpr Messages kGoodsMessages{
        "workshop.log.goods_no_site", "Crafting stopped: no compatible production facility enabled",
        "workshop.log.crafted", "Crafting {0} x{1}", "workshop.log.goods_refused", "{0} was not taken, skipped this run",
        "workshop.log.goods_done", "Goods finished: every target is done",
        "workshop.log.goods_short", "Goods stopped: not enough materials for the remaining targets"};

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

    std::optional<home_schedule::Wake> TickHatch(Runtime& r) {
        hatchery_.SetPrismaticForSelected(r, settingsSeen_.prismaticEggGuids, settingsSeen_.confirmWait);
        const auto [sent, collected, cancelled, skipped, missingCard, cardError, wake] =
            hatchery_.Tick(r, hatchRun_.eggKinds, settingsSeen_.hatchCollect != 0, settingsSeen_.confirmWait,
                           settingsSeen_.eggAffixes);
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
        if (!hatching_ || hatchHome_.waiting) return std::nullopt;
        return wake;
    }

    std::optional<home_schedule::Wake> TickCook(Runtime& r) {
        const auto now = Clock::now();
        if (local_.cookWaiting && now < cookRetry_) return home_schedule::Timed(std::chrono::duration<double>(cookRetry_ - now).count());
        std::vector<std::pair<Order, int>> orders;
        const auto add = [&](const CookJob& job, const CookRecipe& recipe, int quality, int wanted, int key,
                             const std::map<int, int>& overrides, std::optional<int> limit = std::nullopt) {
            const auto product = CookProduct(r, job.recipe, quality);
            if (!product) return;
            Order order{key, job.recipe, product, {}, {}};
            order.limit = limit;
            for (const auto& material : CookMaterials(r, recipe, quality, overrides)) {
                order.items.push_back(material.item);
                order.per.push_back(material.per);
            }
            orders.emplace_back(std::move(order), wanted);
        };
        for (const auto& job : cookRun_.cook) {
            const auto recipe = std::find_if(local_.recipes.begin(), local_.recipes.end(), [&](const CookRecipe& e) { return e.id == job.recipe; });
            if (recipe == local_.recipes.end() || recipe->locked) continue;
            if (HasStarTargets(job)) {
                for (int quality = 1; quality <= kQualities; ++quality) {
                    if (job.stars[quality - 1] <= 0) continue;
                    const auto key = StarKey(job.recipe, quality);
                    const auto left = local_.cookLeft.find(key);
                    if (left == local_.cookLeft.end()) continue;
                    add(job, *recipe, quality, left->second, key, Overrides(job));
                }
                continue;
            }
            const auto left = local_.cookLeft.find(job.recipe);
            if (left == local_.cookLeft.end()) continue;
            int quality = job.quality;
            auto chosen = Overrides(job);
            std::optional<int> limit;
            if (cookRun_.cookAnyQuality) {
                quality = 0;
                int shortageQuality{}, limitedQuality{};
                auto* module = Products(r, Store(r));
                for (int q = kQualities; q >= 1; --q) {
                    const int product = CookProduct(r, job.recipe, q);
                    if (product <= 0) continue;
                    const int available = ProductLimit(r, module, product);
                    if (available <= 0) { limitedQuality = q; continue; }
                    const auto usable = [&](const auto& materials) {
                        if (materials.empty() || std::any_of(materials.begin(), materials.end(),
                            [](const auto& m) { return m.item <= 0 || m.per <= 0; })) return false;
                        shortageQuality = q;
                        limit = available;
                        return true;
                    };
                    if (job.custom) {
                        const auto materials = CookMaterials(r, *recipe, q, chosen);
                        if (!usable(materials)) continue;
                        const bool enough = std::all_of(materials.begin(), materials.end(),
                            [](const auto& m) { return m.have >= m.per; });
                        if (enough) { quality = q; break; }
                        continue;
                    }
                    // Start with the highest grade for every ingredient group, and
                    // when one group runs short, step down only that group's chosen
                    // material quality (the other groups keep their higher grade).
                    std::map<int, int> choices;
                    for (const auto& group : recipe->groups) choices[group.group] = q;
                    for (int attempt = 0; attempt < 32; ++attempt) {
                        const auto materials = CookMaterials(r, *recipe, q, choices);
                        if (!usable(materials)) break;
                        int shortItem{};
                        bool enough = true;
                        for (const auto& material : materials)
                            if (material.have < material.per) {
                                enough = false;
                                shortItem = material.item;
                                break;
                            }
                        if (enough) { quality = q; chosen = choices; break; }
                        bool lowered{};
                        for (const auto& group : recipe->groups) {
                            const auto it = choices.find(group.group);
                            if (it == choices.end() || it->second <= 1) continue;
                            const auto item = group.items.find(it->second);
                            if (item != group.items.end() && item->second == shortItem) {
                                --it->second;
                                lowered = true;
                                break;
                            }
                        }
                        if (!lowered) break;
                    }
                    if (quality) break;
                }
                // Keep a real recipe for Producer to check stock and enabled sites even when no grade fits.
                if (!quality) quality = shortageQuality;
                if (!quality && limitedQuality) { quality = limitedQuality; limit = 0; }
                if (!quality) continue;
            }
            add(job, *recipe, quality, left->second, job.recipe, chosen, limit);
        }
        auto result = cook_.Tick(r, CookBuildings(r, layout_, &buildingNames_), orders,
            cookSites_, settingsSeen_.facilityPolicy, settingsSeen_.disabledBuildings,
            true, settingsSeen_.cookCollect != 0,
            settingsSeen_.confirmWait);
        if (result.outcome == Outcome::Idle)
            for (const auto& [key, left] : local_.cookLeft)
                if (left > 0 && !cookSites_.contains(StarKeyRecipe(key))) result.disabledSite = true;
        Account(result, cook_, local_.cookWaiting, settingsSeen_.cookWaitMaterials != 0, local_.cookLeft, local_.cooked, cooking_, cookHome_, false, local_.pots, settingsSeen_.cookCollect != 0,
            [&](int key) {
                const int quality = StarKeyQuality(key);
                return quality > 0 ? RecipeName(StarKeyRecipe(key)) + " " +
                    F("workshop.cook.star", "{0}-star", {std::to_string(quality)}) : RecipeName(key);
            }, kCookMessages);
        if (!cooking_ || cookHome_.waiting) return std::nullopt;
        if (local_.cookWaiting && result.outcome == Outcome::Idle) {
            cookRetry_ = now + 25s;
            return home_schedule::Timed(25);
        }
        return result.wake;
    }

    std::optional<home_schedule::Wake> TickGoods(Runtime& r) {
        const auto now = Clock::now();
        if (local_.goodsWaiting && now < goodsRetry_) return home_schedule::Timed(std::chrono::duration<double>(goodsRetry_ - now).count());
        if (goodsRun_.goodsMode == 1) {
            std::set<int> rising;
            for (const auto& good : local_.goods)
                if (good.price > 0 && !good.locked && goodsActive_.contains(GoodsCategory(good))) rising.insert(good.id);
            // An empty list is a home not loaded yet, not a day without rising goods.
            if (!local_.goods.empty() && rising != rising_) {
                rising_ = rising;
                local_.goodsLeft.clear();
                goods_.Reset();
                for (const auto id : rising) local_.goodsLeft[id] = goodsRun_.risingUnits;
                std::string names;
                for (const auto id : rising) names += (names.empty() ? "" : ", ") + GoodName(id);
                Note(F("workshop.log.rising", "Rising today: {0}", {names.empty() ? "-" : names}));
            }
        }
        std::vector<std::pair<Order, int>> orders;
        for (const auto& [recipe, left] : local_.goodsLeft) {
            const auto good = std::find_if(local_.goods.begin(), local_.goods.end(), [&](const Good& e) { return e.id == recipe; });
            if (good == local_.goods.end() || good->locked) continue;
            Order order{recipe, recipe, recipe, {}, {}};
            for (const auto& material : good->materials) {
                order.items.push_back(material.item);
                order.per.push_back(material.per);
            }
            order.picks = good->picks;
            orders.emplace_back(std::move(order), left);
        }
        auto result = goods_.Tick(r, GoodsBuildings(r, layout_, true, &buildingNames_), orders,
            goodsSites_, settingsSeen_.facilityPolicy, settingsSeen_.disabledBuildings,
            false, settingsSeen_.goodsCollect != 0,
            settingsSeen_.confirmWait);
        if (result.outcome == Outcome::Idle)
            for (const auto& [key, left] : local_.goodsLeft)
                if (left > 0 && !goodsSites_.contains(key)) result.disabledSite = true;
        // The rising mode keeps running for the next day's goods.
        Account(result, goods_, local_.goodsWaiting, settingsSeen_.goodsWaitMaterials != 0, local_.goodsLeft, local_.crafted, crafting_, goodsHome_, goodsRun_.goodsMode == 1, local_.benches,
            settingsSeen_.goodsCollect != 0, [&](int key) { return GoodName(key); }, kGoodsMessages);
        if (!crafting_) goodsActive_.clear();
        else if (goodsRun_.goodsMode == 0) {
            for (auto it = goodsActive_.begin(); it != goodsActive_.end();) {
                bool hasLeft = false;
                for (const auto& [recipe, left] : local_.goodsLeft) {
                    const auto good = std::find_if(local_.goods.begin(), local_.goods.end(), [&](const Good& e) { return e.id == recipe; });
                    if (good != local_.goods.end() && GoodsCategory(*good) == *it) { hasLeft = true; break; }
                }
                if (hasLeft) ++it; else it = goodsActive_.erase(it);
            }
        }
        if (!crafting_ || goodsHome_.waiting) return std::nullopt;
        if (local_.goodsWaiting && result.outcome == Outcome::Idle) {
            goodsRetry_ = now + 25s;
            return home_schedule::Timed(25);
        }
        return result.wake;
    }

    // Rising goods stay active between days unless their production is unavailable.
    template<class Name>
    void Account(const OrderResult& result, Producer& producer, bool& waiting, bool watch,
                 std::map<int, int>& left, std::uint64_t& ordered, bool& running, Home& home, bool endless,
                 const std::vector<Site>& sites, bool collect, Name&& name, const Messages& m) {
        if (result.collected > 0)
            for (const auto& site : sites)
                if (site.done && !site.left) pendingCollections_[site.guid] = site.done;
        if (waiting && result.outcome == Outcome::Sent)
            Note(T("materials.resumed", "Materials received, ordering resumed"));
        if (result.outcome != Outcome::Idle) waiting = false;
        local_.collected += static_cast<std::uint64_t>(std::max(0, result.collected));
        if (result.outcome == Outcome::NoSite) {
            if (!result.disabledSite && WaitForHome(home)) return;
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
        const bool unavailable = !result.shortOfMaterial && (result.disabledSite || result.productionLimited);
        if (busy > 0 || (endless && !unavailable)) {
            waiting = false;
            return;
        }
        // Producer reports shortages only for unrefused orders with an enabled facility.
        if (watch && !left.empty() && result.shortOfMaterial) {
            if (!waiting) Note(F("materials.waiting", "Waiting for materials ({0} remaining)",
                                 {std::to_string(home::RemainingUnits(left))}));
            waiting = true;
            return;
        }
        waiting = false;
        running = false;
        if (left.empty()) Note(T(m.doneKey, m.done));
        else if (result.shortOfMaterial) Note(T(m.shortKey, m.shortage));
        else if (result.disabledSite) Note(T(m.noSiteKey, m.noSite));
        else if (result.productionLimited) Note(T("workshop.log.limit", "Stopped: production limit reached"));
        else if (!producer.Refused()) Note(T("workshop.log.unavailable", "Stopped: remaining recipes unavailable"));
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
            local_.cookWaiting = false;
            cookRun_ = settingsSeen_ = command.settings;
            local_.cookAnyQuality = cookRun_.cookAnyQuality != 0;
            cook_.Reset();
            nextTick_ = {};
            local_.cookLeft.clear();
            for (const auto& job : cookRun_.cook) {
                if (HasStarTargets(job)) {
                    for (int quality = 1; quality <= kQualities; ++quality)
                        if (job.stars[quality - 1] > 0) local_.cookLeft[StarKey(job.recipe, quality)] = job.stars[quality - 1];
                } else if (job.units > 0) local_.cookLeft[job.recipe] = job.units;
            }
            cooking_ = true;
            cookHome_ = {command.resumed, false};
            Note(command.resumed ? T("workshop.log.cook_resumed", "Cooking picked up from the last session")
                                 : T("workshop.log.cook_start", "Cooking started"));
            break;
        case Kind::StopCook:
            if (cooking_) Note(T("workshop.log.cook_stop", "Cooking stopped"));
            cooking_ = false;
            break;
        case Kind::StartGoods: {
            const bool fresh = !crafting_;
            const int value = command.goodsCategory;
            local_.goodsWaiting = false;
            goodsRun_ = settingsSeen_ = command.settings;
            nextTick_ = {};
            if (fresh) {
                goods_.Reset();
                rising_.clear();
                local_.goodsLeft.clear();
                goodsActive_.clear();
                goodsHome_ = {command.resumed, false};
            }
            if (goodsRun_.goodsMode == 0) {
                for (const auto& job : goodsRun_.goods) if (job.units > 0) {
                    if (command.resumed) {
                        // Restore already reduced these units to the saved goodsLeft.
                        local_.goodsLeft[job.recipe] = job.units;
                    } else {
                        const auto good = std::find_if(local_.goods.begin(), local_.goods.end(), [&](const Good& e) { return e.id == job.recipe; });
                        if (good != local_.goods.end() && GoodsCategory(*good) == value) local_.goodsLeft[job.recipe] = job.units;
                    }
                }
            }
            if (command.resumed) {
                if (value < 0) { for (const auto& good : local_.goods) if (local_.goodsLeft.contains(good.id)) goodsActive_.insert(GoodsCategory(good)); }
                else for (int category = 0; category <= 5; ++category) if (value & (1 << category)) goodsActive_.insert(category);
                if (risingResume_) {
                    // While today's rising goods are the same, only what was left of them is ordered.
                    rising_ = std::move(risingResume_->first);
                    local_.goodsLeft = std::move(risingResume_->second);
                }
                risingResume_.reset();
            } else {
                goodsActive_.insert(value);
            }
            crafting_ = true;
            if (!fresh) goodsHome_ = {true, false};
            if (command.resumed) Note(T("workshop.log.goods_resumed", "Goods picked up from the last session"));
            else Note(goodsRun_.goodsMode == 0 ? T("workshop.log.goods_start", "Goods started: manual targets")
                                          : T("workshop.log.goods_rising", "Goods started: today's rising goods"));
            break;
        }
        case Kind::StopGoods: {
            const int category = command.goodsCategory;
            local_.goodsStoppedLeft.clear();
            for (auto it = local_.goodsLeft.begin(); it != local_.goodsLeft.end();) {
                const auto good = std::find_if(local_.goods.begin(), local_.goods.end(), [&](const Good& e) { return e.id == it->first; });
                if (good != local_.goods.end() && GoodsCategory(*good) == category) {
                    local_.goodsStoppedLeft[it->first] = it->second;
                    it = local_.goodsLeft.erase(it);
                } else ++it;
            }
            ++local_.goodsStopVersion;
            goodsActive_.erase(category);
            if (goodsActive_.empty()) { crafting_ = false; goods_.Reset(); rising_.clear(); }
            if (!crafting_) Note(T("workshop.log.goods_stop", "Goods stopped"));
            break;
        }
        case Kind::ScanCook:
            ScanCook(r);
            break;
        case Kind::Refresh:
            settingsSeen_ = command.settings;
            Refresh(r, command.detail, command.settings);
            break;
        case Kind::Options:
            cookRetry_ = goodsRetry_ = {};
            settingsSeen_ = command.settings;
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
            if (!p.resumed_.empty() && !p.resumeEnabled_.load()) {
                p.resumed_.clear();
                p.risingResume_.reset();
            }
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
                    p.Refresh(runtime, p.local_.detail, p.settingsSeen_, false);
                    double pause = std::numeric_limits<double>::infinity();
                    const auto observe = [&](const std::optional<home_schedule::Wake>& wake) {
                        if (wake) pause = std::min(pause, home_schedule::PauseSeconds(*wake, p.settingsSeen_.interval));
                    };
                    if (p.hatching_) observe(p.TickHatch(runtime));
                    if (p.cooking_) observe(p.TickCook(runtime));
                    if (p.crafting_) observe(p.TickGoods(runtime));
                    if (p.Running() && std::isfinite(pause))
                        p.nextTick_ = Clock::now() +
                            std::chrono::milliseconds(static_cast<long long>(pause * 1000.0 + 0.5));
                    // Every running task waits for the home: look again in a while, not every interval.
                    if (p.Running() && (!p.hatching_ || p.hatchHome_.waiting) && (!p.cooking_ || p.cookHome_.waiting) &&
                        (!p.crafting_ || p.goodsHome_.waiting))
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
            p.local_.crafting = p.crafting_;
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

    void Send(Kind kind) { outbox_.push_back({kind, settings_, detail_, false, goodsView_}); }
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
        return ui_->struct_size >= offsetof(CabbirdUiServiceV1, button_selected) + sizeof(ui_->button_selected) &&
               ui_->button_selected ? ui_->button_selected(ui_->user, StringView(label), 0, 0, selected, 1) != 0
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
        {
            const auto header = std::string(hatchPrismaticOpen_ ? "- " : "+ ") +
                T("workshop.hatch.prismatic_section", "Eggs assigned prismatic star cards") + " (" +
                std::to_string(shown_.guaranteedFlashEggs.size()) + ")##hatch-prismatic-toggle";
            if (Button(header)) hatchPrismaticOpen_ = !hatchPrismaticOpen_;
            if (hatchPrismaticOpen_) {
                if (shown_.guaranteedFlashEggs.empty()) {
                    Text(T("workshop.hatch.prismatic_none", "No hatchable eggs have the guaranteed-shiny or shiny-rate affix"));
                } else {
                    Text(T("workshop.hatch.prismatic_select", "Choose eggs to use prismatic star cards on:"));
                    for (const auto& egg : shown_.guaranteedFlashEggs) {
                        const bool chosen = std::find(s.prismaticEggGuids.begin(), s.prismaticEggGuids.end(), egg.guid) !=
                            s.prismaticEggGuids.end();
                        int selected = chosen ? 1 : 0;
                        std::string affixTag;
                        if (std::find(egg.affixes.begin(), egg.affixes.end(), 6) != egg.affixes.end())
                            affixTag += T("workshop.hatch.affix_guaranteed_shiny", "[Guaranteed shiny]");
                        if (std::find(egg.affixes.begin(), egg.affixes.end(), 5) != egg.affixes.end())
                            affixTag += T("workshop.hatch.affix_shiny_rate", "[Shiny rate+]");
                        auto label = egg.name + affixTag + (egg.card == 1000091
                            ? T("workshop.hatch.current_prismatic", " [prismatic star card]") : std::string{}) +
                            "##prismatic-egg-" + std::to_string(egg.guid);
                        if (ui_->checkbox(ui_->user, StringView(label), &selected) != 0) {
                            if (selected && !chosen && s.prismaticEggGuids.size() < kMaximumEntries)
                                s.prismaticEggGuids.push_back(egg.guid);
                            if (!selected && chosen) std::erase(s.prismaticEggGuids, egg.guid);
                        }
                    }
                    if (Button(T("workshop.hatch.prismatic_clear", "Clear prismatic star card selection"))) s.prismaticEggGuids.clear();
                }
            }
        }
        {
            const auto header = std::string(hatchHatchingOpen_ ? "- " : "+ ") +
                T("workshop.hatch.current_section", "Eggs currently hatching") + " (" +
                std::to_string(shown_.hatchingEggs.size()) + ")##hatch-current-toggle";
            if (Button(header)) hatchHatchingOpen_ = !hatchHatchingOpen_;
            if (hatchHatchingOpen_) {
                if (shown_.hatchingEggs.empty()) {
                    Text(T("workshop.hatch.current_none", "No eggs are currently hatching"));
                } else {
                    Text(F("workshop.hatch.current", "Currently hatching: {0} eggs",
                        {std::to_string(shown_.hatchingEggs.size())}));
                    for (std::size_t i = 0; i < shown_.hatchingEggs.size(); ++i) {
                        const auto& egg = shown_.hatchingEggs[i];
                        Text(F("workshop.hatch.current_item", "  {0}. {1}{2}",
                            {std::to_string(i + 1), egg.name,
                             egg.card == 1000091 ? T("workshop.hatch.current_prismatic", " [prismatic star card]") : std::string{}}));
                        if (!egg.description.empty())
                            Text(F("workshop.hatch.current_possible", "      {0}", {egg.description}));
                        if (!egg.poolProbability.empty())
                            Text(F("workshop.hatch.current_pool_probability", "      Egg probability: {0}", {egg.poolProbability}));
                        if (!egg.possible.empty()) {
                            std::string possible;
                            for (const auto& name : egg.possible)
                                possible += (possible.empty() ? "" : ", ") + name;
                            Text(F("workshop.hatch.current_hatchable", "      Hatchable: {0}", {possible}));
                        }
                    }
                }
            }
        }
        if (!shown_.eggAffixes.empty()) {
            const auto header = std::string(hatchAffixOpen_ ? "- " : "+ ") +
                T("workshop.hatch.affix_section", "Affix filter") + " (" +
                std::to_string(s.eggAffixes.size()) + ")##hatch-affix-toggle";
            if (Button(header)) hatchAffixOpen_ = !hatchAffixOpen_;
            if (hatchAffixOpen_) {
                Text(T("workshop.hatch.affix_filter", "Only hatch eggs with selected affixes (multi-select):"));
                for (const int affix : shown_.eggAffixes) {
                    const bool chosen = std::find(s.eggAffixes.begin(), s.eggAffixes.end(), affix) != s.eggAffixes.end();
                    int selected = chosen ? 1 : 0;
                    const auto affixName = shown_.affixNames.find(affix);
                    const auto display = affixName != shown_.affixNames.end() && !affixName->second.empty()
                        ? affixName->second : std::to_string(affix);
                    const auto label = T("workshop.col.affix", "Affix") + " " + display + "##egg-affix-" + std::to_string(affix);
                    if (ui_->checkbox(ui_->user, StringView(label), &selected) != 0) {
                        if (selected && !chosen && s.eggAffixes.size() < kMaximumEntries) s.eggAffixes.push_back(affix);
                        if (!selected && chosen) std::erase(s.eggAffixes, affix);
                    }
                }
            }
        }
        {
            const auto header = std::string(hatchEggKindsOpen_ ? "- " : "+ ") +
                T("workshop.hatch.kinds_section", "Hatchable egg types") + " (" +
                std::to_string(shown_.kinds.size()) + ")##hatch-kinds-toggle";
            if (Button(header)) hatchEggKindsOpen_ = !hatchEggKindsOpen_;
            if (!hatchEggKindsOpen_) return;
        }
        if (shown_.kinds.empty()) {
            if (!s.eggAffixes.empty()) Text(T("workshop.hatch.no_match", "No hatchable eggs match the selected affixes"));
            return;
        }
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
        if (running || cookingWasVisible_) SyncCookTargets(s, shown_);
        cookingWasVisible_ = running;
        if (s.cookAnyQuality) CollapseCookStars(s);
        const bool any = std::any_of(s.cook.begin(), s.cook.end(), [](const CookJob& job) { return CookTargetUnits(job) > 0; });
        StartStop(running, Kind::StartCook, Kind::StopCook, any);
        if (running) {
            SameLine();
            if (shown_.cookWaiting)
                Text(F("materials.waiting", "Waiting for materials ({0} remaining)",
                       {std::to_string(home::RemainingUnits(shown_.cookLeft))}));
            else Text(F("workshop.cook.running", "Running, {0} dishes ordered", {std::to_string(shown_.cooked)}));
        }
        if (!running) {
            SameLine();
            if (Button(T("workshop.action.scan", "Scan"), !shown_.recipes.empty())) Send(Kind::ScanCook);
            SameLine();
            if (Button(T("workshop.action.clear_targets", "Clear targets"))) s.cook.clear();
        }
        if (shown_.pots.empty()) Text(T("workshop.cook.no_site", "No cooking pot in the home"));
        DrawFacilities(shown_.pots);
        Check(T("workshop.collect", "Collect finished products"), s.cookCollect);
        Check(T("materials.watch", "Wait for materials"), s.cookWaitMaterials);
        {
            int anyQuality = s.cookAnyQuality ? 1 : 0;
            Check(T("workshop.cook.any_quality", "Any quality: auto-pick highest-star materials; if short, downgrade only that material's quality"),
                  anyQuality);
            if (running) anyQuality = s.cookAnyQuality ? 1 : 0;  // keep the running snapshot unchanged
            else if (anyQuality && !s.cookAnyQuality) CollapseCookStars(s);
            s.cookAnyQuality = anyQuality != 0;
        }
        if (shown_.recipes.empty()) return;
        if (Selected(T("workshop.list.all", "All"), !cookFavoritesOnly_)) cookFavoritesOnly_ = false;
        SameLine();
        if (Selected(T("workshop.list.favorites", "Favorites"), cookFavoritesOnly_)) cookFavoritesOnly_ = true;
        if (cookFavoritesOnly_ && std::none_of(shown_.recipes.begin(), shown_.recipes.end(), [&](const CookRecipe& recipe) {
                return !recipe.locked && IsFavorite(s.favoriteCook, recipe.id);
            })) {
            Text(T("workshop.fav.empty", "No favorite recipes yet; press the star after a recipe name."));
            return;
        }
        if (!ui_->begin_child(ui_->user, StringView("workshop-cook"), 0, 0, 0)) {
            ui_->end_child(ui_->user);
            return;
        }
        if (ui_->begin_table(ui_->user, StringView("workshop-cook-table"), 6, fields_.TargetTable(6), 0, 0)) {
            ui_->table_next_row(ui_->user);
            if (Column()) Text(T("workshop.col.recipe", "Recipe"));
            if (Column()) Text(T("workshop.col.price", "Price"));
            if (Column()) Text(T("workshop.col.quality", "Quality"));
            if (Column()) Text(T("workshop.col.possible", "Possible"));
            if (Column()) Text(T("workshop.col.target", "Target"));
            if (Column()) Text(T("workshop.col.left", "Left"));
            for (const auto& recipe : shown_.recipes) {
                if (recipe.locked) continue;
                if (cookFavoritesOnly_ && !IsFavorite(s.favoriteCook, recipe.id)) continue;
                const auto* job = FindCook(s, recipe.id);
                const auto id = std::to_string(recipe.id);
                ui_->table_next_row(ui_->user);
                if (Column()) {
                    if (Selected(Label(recipe.id, recipe.name) + "##cook-pick-" + id, detail_ == recipe.id)) {
                        detail_ = detail_ == recipe.id ? 0 : recipe.id;
                        detailQuality_ = 1;
                        if (detail_) {
                            const auto* picked = FindCook(s, recipe.id);
                            if (picked) {
                                const auto targets = StarTargets(*picked);
                                for (int q = 1; q <= kQualities; ++q)
                                    if (targets[q - 1] > 0) { detailQuality_ = q; break; }
                            }
                        }
                    }
                    SameLine();
                    if (Button((IsFavorite(s.favoriteCook, recipe.id) ? "★" : "☆") + std::string("##cook-fav-") + id))
                        ToggleFavorite(s.favoriteCook, recipe.id);
                }
                if (Column()) Text(Price(recipe.price));
                const auto scan = shown_.cookScan.find(recipe.id);
                const auto* counts = scan == shown_.cookScan.end() ? nullptr : &scan->second;
                int quality = job ? job->quality : 1;
                if (Column()) {
                    if (job && HasStarTargets(*job)) Text(T("workshop.col.star", "Stars"));
                    else if (s.cookAnyQuality) Text(T("workshop.cook.auto_quality", "Auto"));
                    else if (running) Text(job && job->custom ? T("workshop.cook.custom", "Custom") : std::to_string(quality));
                    else if (QualityButtons("cook-quality-" + id, quality, counts)) {
                        if (auto* edit = EditCook(s, recipe.id)) edit->quality = quality;
                    }
                }
                job = FindCook(s, recipe.id);
                if (Column()) {
                    if (job && HasStarTargets(*job)) {
                        if (!counts) Text(std::string{"-"});
                        else {
                            const auto targets = StarTargets(*job);
                            long long total = 0;
                            bool available{};
                            for (int q = 0; q < kQualities; ++q)
                                if (targets[q] > 0 && (*counts)[q] > 0) { total += (*counts)[q]; available = true; }
                            Text(available ? std::to_string(total) : std::string{"-"});
                        }
                    } else if (const bool autoQuality = running ? shown_.cookAnyQuality : s.cookAnyQuality != 0;
                               autoQuality && job && job->units > 0) {
                        if (counts) {
                            long long total = 0;
                            for (int q = 0; q < kQualities; ++q) if ((*counts)[q] > 0) total += (*counts)[q];
                            Text(std::to_string(total));
                        } else Text(std::string{"-"});
                    } else {
                        const auto possible = shown_.cookPossible.find(recipe.id);
                        Text(possible != shown_.cookPossible.end() ? std::to_string(possible->second)
                             : counts && (*counts)[quality - 1] >= 0 ? std::to_string((*counts)[quality - 1]) : std::string{"-"});
                    }
                }
                if (Column()) {
                    if (running) Text(std::to_string(CookLeftForRecipe(shown_, recipe.id)));
                    else if (job && HasStarTargets(*job)) Text(std::to_string(CookTargetUnits(*job)));
                    else {
                        int units = job ? job->units : 0;
                        if (fields_.Quantity("##cook-units-" + id, units, kMaximumUnits)) {
                            if (auto* edit = EditCook(s, recipe.id)) edit->units = units;
                        }
                    }
                }
                if (Column()) {
                    Text(running ? std::to_string(CookLeftForRecipe(shown_, recipe.id)) : std::string{"-"});
                }
                if (detail_ == recipe.id) {
                    ui_->table_next_row(ui_->user);
                    if (Column()) DrawCookDetail(running);
                }
            }
            ui_->end_table(ui_->user);
        }
        ui_->end_child(ui_->user);
        std::erase_if(s.cook, [](const CookJob& job) { return CookTargetUnits(job) == 0 && !job.custom; });
    }
    // The picked recipe: its materials at the chosen quality and, when custom, a quality per material group.
    void DrawCookDetail(bool running) {
        const auto recipe = std::find_if(shown_.recipes.begin(), shown_.recipes.end(), [&](const CookRecipe& e) { return e.id == detail_; });
        if (recipe == shown_.recipes.end()) return;
        auto& s = settings_;
        if (running) {
            if (shown_.detail == detail_) {
                Text(F("workshop.cook.detail", "{0} materials:", {Label(recipe->id, recipe->name)}));
                for (const auto& material : shown_.detailMaterialsStars[std::clamp(detailQuality_, 1, kQualities) - 1])
                    Text(F("workshop.material", "  {0} x{1} (have {2})",
                           {Label(material.item, material.name), std::to_string(material.per), std::to_string(material.have)}));
            }
            return;
        }
        auto* job = EditCook(s, recipe->id);
        if (!job) return;
        if (s.cookAnyQuality) {
            Text(T("workshop.cook.any_quality_hint",
                "Any-quality mode: enter the total in the Target column above. The highest-star ingredients make the highest-star dish first; if they run short, it steps down one quality."));
        } else {
            Text(T("workshop.cook.detail_hint", "Enter a quantity at a star level to see that level's ingredients"));
            for (int q = 1; q <= kQualities; ++q) {
                const auto star = F("workshop.cook.star", "{0}-star", {std::to_string(q)}) +
                    "##cook-star-" + std::to_string(recipe->id) + "-" + std::to_string(q);
                ui_->table_next_row(ui_->user);
                if (Column() && Selected(star, detailQuality_ == q)) detailQuality_ = q;
                Column();  // price
                Column();  // quality
                const int possible = shown_.detail == detail_ ? shown_.detailPossible[q - 1] : -1;
                if (Column()) Text(possible >= 0 ? std::to_string(possible) : std::string{"-"});
                if (!Column()) continue;  // target
                auto targets = StarTargets(*job);
                int units = targets[q - 1];
                if (fields_.Quantity("##cook-star-units-" + std::to_string(recipe->id) + "-" + std::to_string(q), units, kMaximumUnits)) {
                    if (!HasStarTargets(*job)) {
                        job->stars = targets;
                        job->units = 0;
                        job->quality = 1;
                    }
                    job->stars[q - 1] = units;
                    detailQuality_ = q;
                }
            }
            ui_->table_next_row(ui_->user);
            if (!Column()) return;
            if (shown_.detail == detail_) {
                const auto quality = std::clamp(detailQuality_, 1, kQualities);
                Text(F("workshop.cook.detail", "{0} materials:", {Label(recipe->id, recipe->name)}));
                for (const auto& material : shown_.detailMaterialsStars[quality - 1])
                    Text(F("workshop.material", "  {0} x{1} (have {2})",
                           {Label(material.item, material.name), std::to_string(material.per), std::to_string(material.have)}));
            }
        }
        int custom = job->custom;
        if (ui_->checkbox(ui_->user, StringView(T("workshop.cook.custom_toggle", "Set a quality per material")), &custom)) {
            job->custom = custom;
            if (custom && job->groups.empty())
                for (const auto& group : recipe->groups) job->groups.push_back({group.group, detailQuality_});
        }
        if (!custom) return;
        for (const auto& group : recipe->groups) {
            auto it = std::find_if(job->groups.begin(), job->groups.end(), [&](const GroupQuality& g) { return g.group == group.group; });
            if (it == job->groups.end()) {
                job->groups.push_back({group.group, detailQuality_});
                it = job->groups.end() - 1;
            }
            // Named after the group's material in the list above.
            std::string name = std::to_string(group.group);
            if (shown_.detail == detail_)
                for (const auto& materials : shown_.detailMaterialsStars)
                    for (const auto& material : materials)
                        if (std::any_of(group.items.begin(), group.items.end(),
                                [&](const auto& pair) { return pair.second == material.item; }))
                            name = Label(material.item, material.name);
            Text(name);
            SameLine();
            QualityButtons("cook-group-" + std::to_string(group.group), it->quality, nullptr);
        }
    }

    void DrawFacilities(const std::vector<Site>& sites, const std::set<int>* visible = nullptr) {
        auto& policy = settings_.facilityPolicy;
        const auto hovered = [&] {
            float fraction{};
            return ui_->struct_size >= offsetof(CabbirdUiServiceV1, item_hover_fraction) + sizeof(ui_->item_hover_fraction) &&
                   ui_->item_hover_fraction && ui_->item_hover_fraction(ui_->user, &fraction);
        };
        if (Selected(T("facility.only", "Protect high-tier capacity"), policy == 0)) policy = 0;
        const bool protectHovered = hovered();
        SameLine();
        if (Selected(T("facility.low", "Allow overflow"), policy == 1)) policy = 1;
        const bool overflowHovered = hovered();
        if (protectHovered || (!overflowHovered && policy == 0))
            Wrapped(T("facility.protect_hint", "Use the lowest capable tier. Reserve higher tiers for exclusive recipes even when lower queues are full"));
        else
            Wrapped(T("facility.overflow_hint", "Give each recipe its lowest capable tier first. Move blocked orders up only when no exclusive order can be placed"));
        auto& disabled = settings_.disabledBuildings;
        for (const auto& site : sites) {
            if (visible && !visible->contains(site.building)) continue;
            const auto it = std::find(disabled.begin(), disabled.end(), site.guid);
            int enabled = it == disabled.end();
            const auto tier = site.tier ? T("facility.upper", "High") : T("facility.lower", "Low");
            Check(site.name + " · " + tier + "##facility-" + std::to_string(site.guid), enabled);
            if (!enabled && it == disabled.end()) disabled.push_back(site.guid);
            else if (enabled && it != disabled.end()) disabled.erase(it);
            SameLine();
            Text(F("workshop.site", "Queue {0}/{1}, {2} in production, {3} ready",
                   {std::to_string(site.queued), std::to_string(site.max), std::to_string(site.left), std::to_string(site.done)}));
        }
    }
    int GoodsCategory(const Good& good) const {
        const auto hasGroup = [&](int group) { return group > 0 && good.groups.contains(group); };
        if (good.out == 313001 || good.out == 313002) return 1;
        if (good.out == 313011 || good.out == 313013) return 2;
        if (hasGroup(layout_.tanneryTableGroup) || hasGroup(layout_.tanneryGroup)) return 1;
        if (hasGroup(layout_.spinningWheelGroup) || hasGroup(layout_.textileGroup)) return 2;
        if (hasGroup(layout_.furnaceGroup) || hasGroup(layout_.smeltGroup)) return 3;
        if (hasGroup(layout_.elementFurnaceGroup)) return 4;
        if (hasGroup(layout_.resonanceGroup)) return 5;
        if (good.out == 350000 || good.out == 350001 || good.type == layout_.goodsItemType) return 0;
        return -1;
    }
    void DrawGoods() {
        auto& s = settings_;
        SyncGoodsTargets(shown_);
        std::set<int> visibleBuildings;
        for (const auto& good : shown_.goods) if (GoodsCategory(good) == goodsView_)
            visibleBuildings.insert(good.buildings.begin(), good.buildings.end());
        const bool anyRunning = shown_.crafting;
        bool running = false;
        if (anyRunning) for (const auto& [recipe, units] : shown_.goodsLeft) {
            const auto good = std::find_if(shown_.goods.begin(), shown_.goods.end(), [&](const Good& e) { return e.id == recipe; });
            if (good != shown_.goods.end() && GoodsCategory(*good) == goodsView_) { running = true; break; }
        }
        const bool any = s.goodsMode == 1 || std::any_of(s.goods.begin(), s.goods.end(), [&](const GoodsJob& job) {
            if (job.units <= 0) return false;
            const auto good = std::find_if(shown_.goods.begin(), shown_.goods.end(), [&](const Good& e) { return e.id == job.recipe; });
            return good != shown_.goods.end() && GoodsCategory(*good) == goodsView_;
        });
        StartStop(running, Kind::StartGoods, Kind::StopGoods, any);
        if (running) {
            SameLine();
            if (shown_.goodsWaiting)
                Text(F("materials.waiting", "Waiting for materials ({0} remaining)",
                       {std::to_string(home::RemainingUnits(shown_.goodsLeft))}));
            else Text(F("workshop.goods.running", "Running, {0} goods ordered", {std::to_string(shown_.crafted)}));
        }
        if (shown_.benches.empty()) Text(T("workshop.goods.no_site", "No crafting facility available"));
        DrawFacilities(shown_.benches, &visibleBuildings);
        if (!running) {
            if (Selected(T("workshop.goods.manual", "Manual targets"), s.goodsMode == 0)) s.goodsMode = 0;
            SameLine();
            if (Selected(T("workshop.goods.rising", "Today's rising goods"), s.goodsMode == 1)) s.goodsMode = 1;
            if (s.goodsMode == 1) {
                const auto field = fields_.Field(T("workshop.goods.rising_units", "Units of each rising good"), fields_.Input());
                auto units = static_cast<std::uint32_t>(s.risingUnits);
                if (ui_->input_uint32(ui_->user, StringView(field), &units, 1, 10))
                    s.risingUnits = static_cast<int>(std::clamp<std::int64_t>(units, 1, kMaximumUnits));
            }
        }
        Check(T("workshop.collect", "Collect finished products"), s.goodsCollect);
        if (s.goodsMode == 0) Check(T("materials.watch", "Wait for materials"), s.goodsWaitMaterials);
        if (Selected(T("workshop.list.all", "All"), !goodsFavoritesOnly_)) goodsFavoritesOnly_ = false;
        SameLine();
        if (Selected(T("workshop.list.favorites", "Favorites"), goodsFavoritesOnly_)) goodsFavoritesOnly_ = true;
        if (shown_.goods.empty()) return;
        if (goodsFavoritesOnly_ && std::none_of(shown_.goods.begin(), shown_.goods.end(), [&](const Good& good) {
                return GoodsCategory(good) == goodsView_ && !good.locked && IsFavorite(s.favoriteGoods, good.id);
            })) {
            const char* key = goodsView_ == 1 ? "workshop.leather.fav.empty" : goodsView_ == 2 ? "workshop.textile.fav.empty"
                            : goodsView_ == 3 ? "workshop.smelt.fav.empty" : "workshop.goods.fav.empty";
            Text(T(key, "No favorite recipes yet; press the star after a recipe name."));
            return;
        }
        const bool manual = s.goodsMode == 0;
        if (!ui_->begin_child(ui_->user, StringView("workshop-goods"), 0, 0, 0)) {
            ui_->end_child(ui_->user);
            return;
        }
        if (ui_->begin_table(ui_->user, StringView("workshop-goods-table"), 6, fields_.TargetTable(6), 0, 0)) {
            ui_->table_next_row(ui_->user);
            if (Column()) Text(T("workshop.col.good", "Good"));
            if (Column()) Text(T("workshop.col.price", "Price"));
            if (Column()) Text(T("workshop.col.materials", "Materials"));
            if (Column()) Text(T("workshop.col.possible", "Possible"));
            if (Column()) Text(T("workshop.col.target", "Target"));
            if (Column()) Text(T("workshop.col.left", "Left"));
            for (const auto& good : shown_.goods) {
                if (GoodsCategory(good) != goodsView_) continue;
                if (goodsFavoritesOnly_ && !IsFavorite(s.favoriteGoods, good.id)) continue;
                ui_->table_next_row(ui_->user);
                const auto id = std::to_string(good.id);
                if (Column()) {
                    Text(Label(good.out, good.name));
                    SameLine();
                    if (Button((IsFavorite(s.favoriteGoods, good.id) ? "★" : "☆") + std::string("##goods-fav-") + id))
                        ToggleFavorite(s.favoriteGoods, good.id);
                }
                if (Column()) Text(Price(good.price));
                int possible = good.materials.empty() ? 0 : INT32_MAX;
                std::string materials;
                for (const auto& material : good.materials) {
                    materials += (materials.empty() ? "" : ", ") + Label(material.item, material.name) + " x" + std::to_string(material.per);
                    possible = std::min(possible, material.per > 0 ? material.have / material.per : 0);
                }
                if (Column()) {
                    if (good.optionItems.size() > 1) {
                        if (Button(materials + T("workshop.goods.material_switch", " [Change materials]") + "##goods-mat-" + id)) {
                            int current = good.materials.empty() ? 0 : good.materials.back().item;
                            auto at = std::find(good.optionItems.begin(), good.optionItems.end(), current);
                            int next = good.optionItems.front();
                            if (at != good.optionItems.end()) next = good.optionItems[(at - good.optionItems.begin() + 1) % good.optionItems.size()];
                            auto entry = std::find_if(s.goodsPicks.begin(), s.goodsPicks.end(), [&](const GoodsPick& pick) { return pick.recipe == good.id; });
                            if (entry != s.goodsPicks.end()) entry->item = next;
                            else if (s.goodsPicks.size() < kMaximumEntries) s.goodsPicks.push_back({good.id, next});
                            if (good.id == 301002) s.charcoalWood = next;
                            nextRefresh_ = {};
                        }
                    } else Text(materials);
                }
                if (Column()) Text(good.locked ? T("workshop.locked", "Locked") : std::to_string(possible));
                if (Column()) {
                    auto it = std::find_if(s.goods.begin(), s.goods.end(), [&](const GoodsJob& job) { return job.recipe == good.id; });
                    int units = it == s.goods.end() ? 0 : it->units;
                    if (!manual) Text(good.price > 0 ? std::to_string(s.risingUnits) : std::string{"-"});
                    else if (running) {
                        const auto left = shown_.goodsLeft.find(good.id);
                        Text(std::to_string(left != shown_.goodsLeft.end() ? left->second : units));
                    } else if (good.locked) Text(std::to_string(units));
                    else if (fields_.Quantity("##goods-units-" + id, units, kMaximumUnits)) {
                        if (it != s.goods.end()) it->units = units;
                        else if (units > 0 && s.goods.size() < kMaximumEntries) s.goods.push_back({good.id, units});
                    }
                }
                if (Column()) {
                    const auto left = shown_.goodsLeft.find(good.id);
                    Text(running && left != shown_.goodsLeft.end() ? std::to_string(left->second) : std::string{"-"});
                }
            }
            ui_->end_table(ui_->user);
        }
        ui_->end_child(ui_->user);
        std::erase_if(s.goods, [](const GoodsJob& job) { return job.units == 0; });
    }

    void DrawOptions() {
        auto& s = settings_;
        const auto interval = fields_.Field(T("workshop.option.interval", "Fallback check interval (s)"), 180.f * fields_.scale);
        ui_->slider_float(ui_->user, StringView(interval), &s.interval, kInterval.low, kInterval.high);
        s.interval = std::clamp(s.interval, kInterval.low, kInterval.high);
        const auto confirm = fields_.Field(T("workshop.option.confirm", "Request confirm wait (s)"), 180.f * fields_.scale);
        ui_->slider_float(ui_->user, StringView(confirm), &s.confirmWait, kConfirmWait.low, kConfirmWait.high);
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
        if (now >= nextRefresh_ || detail_ != sentDetail_) {
            nextRefresh_ = now + 3s;
            sentDetail_ = detail_;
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
        tab(T("workshop.tab.goods", "Goods"), [&] { if (goodsView_ != 0) { goodsView_ = 0; nextRefresh_ = {}; } DrawGoods(); });
        tab(T("workshop.tab.leather", "Leather"), [&] { if (goodsView_ != 1) { goodsView_ = 1; nextRefresh_ = {}; } DrawGoods(); });
        tab(T("workshop.tab.cloth", "Cloth"), [&] { if (goodsView_ != 2) { goodsView_ = 2; nextRefresh_ = {}; } DrawGoods(); });
        tab(T("workshop.tab.furnace", "Furnace"), [&] { if (goodsView_ != 3) { goodsView_ = 3; nextRefresh_ = {}; } DrawGoods(); });
        tab(T("workshop.tab.element_furnace", "Elemental Furnace"), [&] { if (goodsView_ != 4) { goodsView_ = 4; nextRefresh_ = {}; } DrawGoods(); });
        tab(T("workshop.tab.resonance", "Resonance Altar"), [&] { if (goodsView_ != 5) { goodsView_ = 5; nextRefresh_ = {}; } DrawGoods(); });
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
    std::optional<std::pair<std::set<int>, std::map<int, int>>> risingResume_;  // Load fills, StartGoods takes
    std::map<std::uint32_t, int> pendingCollections_;
    std::map<int, std::string> buildingNames_;
    bool affixCacheLoaded_{};
    std::vector<int> cachedAffixes_;
    std::map<int, std::string> cachedAffixNames_;
    Clock::time_point cookRetry_{}, goodsRetry_{};
    Home hatchHome_, cookHome_, goodsHome_;
    bool hatchCardWarned_{};  // the unreadable catch cards were logged for this hatching run
    Layout layout_;  // from the package Profile, immutable after Bind
    std::string layoutError_;

    // Render-owned.
    home_ui::Fields fields_;
    Settings settings_;
    std::vector<Command> outbox_;
    Shared shown_;
    Clock::time_point nextRefresh_{};
    int detail_{}, sentDetail_{-1};
    int detailQuality_{1};
    int goodsView_{};  // render-only selected goods tab: 0 goods, 1 leather, 2 cloth, 3 furnace, 4 element furnace, 5 resonance altar
    bool cookFavoritesOnly_{};
    bool goodsFavoritesOnly_{};
    bool hatchPrismaticOpen_{};
    bool hatchHatchingOpen_{};
    bool hatchAffixOpen_{};
    bool hatchEggKindsOpen_{};
    bool cookingWasVisible_{};
    std::set<int> goodsLeftSeen_;
    std::uint64_t goodsStopVersionSeen_{};

    // Shared; render only try_locks.
    std::mutex lock_;
    std::vector<Command> inbox_;
    Shared status_;

    // Game-owned.
    native::Cache metadata_;
    std::map<std::pair<int, int>, int> materialRows_;
    Hatchery hatchery_;
    Producer cook_, goods_;
    std::map<int, std::set<int>> cookSites_, goodsSites_;
    std::set<int> rising_;
    std::set<int> goodsActive_;  // goods tabs currently being produced (0 goods, 1 leather, 2 cloth, 3 furnace, 4 element, 5 resonance)
    std::vector<Command> work_;
    Shared local_;
    Settings hatchRun_, cookRun_, goodsRun_, settingsSeen_;
    bool hatching_{}, cooking_{}, crafting_{};
    std::atomic<std::uint64_t>* materials_{};
    std::uint64_t seenMaterials_{};
    Clock::time_point nextTick_{};
};
} // namespace cabbird::plugins::workshop
