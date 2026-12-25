// Automatic hero favorability gifting through verified public C# IL2CPP APIs.
// Catalog: TDHeroFavorabilityGiftTable, TDHeroFavorabilityExpTable, TDCommonItemTable, TDGameTable.
// State & sending: AzurWorld.get_heroMgr(), get_BagMgr(), get_giftMgr().reqSendgift(CSSendHeroGift).
// Game objects are touched only inside the Game runtime callback; Render reads a locked snapshot.
#include "cabbird/plugin_support/native_runtime.hpp"
#include "cabbird/plugin_support/spatial.hpp"
#include "cabbird/sdk/cpp.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace cabbird::sdk;
using namespace cabbird::plugins;
using Object = native::Object;
using Clock = std::chrono::steady_clock;

constexpr auto kTick = std::chrono::milliseconds(200);
constexpr auto kStepDelay = std::chrono::milliseconds(250);
constexpr auto kReplyTimeout = std::chrono::seconds(6);
constexpr auto kSnapshotRefresh = std::chrono::seconds(2);
constexpr auto kDrawnRecently = std::chrono::seconds(2);
constexpr std::size_t kMaxSelectedHeroes = 512;
constexpr std::size_t kMaxHeroes = 2048;
constexpr std::size_t kMaxTableRows = 100000;
constexpr std::uint32_t kDefaultManualDailyLimit = 10;
constexpr std::uint32_t kMaxDailyLimit = 9999;
constexpr std::uint32_t kMaxReserve = 99999;

enum Strategy : int {
    PreferredOnly = 0,
    PreferredFirst = 1,
    HighestValue = 2,
};

struct Settings final {
    int strategy{PreferredFirst};
    bool anti_overflow{true};
    bool allow_last_overflow{false};
    std::uint32_t reserve_per_gift{0};
    std::uint32_t manual_daily_limit{kDefaultManualDailyLimit};
    std::vector<std::int32_t> heroes;
    bool operator==(const Settings&) const = default;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
    Settings, strategy, anti_overflow, allow_last_overflow, reserve_per_gift, manual_daily_limit, heroes)

Json Schema() {
    return ObjectSchema({
        {"strategy", {{"type", "integer"}, {"minimum", 0}, {"maximum", 2}}},
        {"anti_overflow", {{"type", "boolean"}}},
        {"allow_last_overflow", {{"type", "boolean"}}},
        {"reserve_per_gift", {{"type", "integer"}, {"minimum", 0}, {"maximum", kMaxReserve}}},
        {"manual_daily_limit", {{"type", "integer"}, {"minimum", 0}, {"maximum", kMaxDailyLimit}}},
        {"heroes", {{"type", "array"}, {"maxItems", kMaxSelectedHeroes}, {"uniqueItems", true},
            {"items", {{"type", "integer"}, {"minimum", 1}}}}},
    });
}

struct GiftInfo final {
    std::int32_t id{};
    std::int32_t item_type{};
    std::int32_t normal_value{};
    std::int32_t favour_value{};
    std::int32_t stock{};
    std::string name;
    std::set<std::int32_t> favour_heroes;
};

struct HeroSnapshot final {
    std::uint64_t guid{};
    std::int32_t config_id{};
    std::int32_t level{};
    std::int32_t exp{};
    std::int32_t remaining_exp{};
    std::uint32_t daily_sent{};
    bool is_max{};
    std::string name;
};

struct Counters final {
    std::uint32_t items_sent{};
    std::uint32_t requests_confirmed{};
    std::uint32_t skipped{};
};

struct InFlight final {
    std::int32_t hero_id{};
    std::int32_t gift_id{};
    std::uint32_t sent_num{};
    std::int32_t bag_before{};
    std::uint32_t daily_before{};
    std::int32_t exp_before{};
    std::int32_t level_before{};
    Clock::time_point deadline{};
};

struct RunState final {
    std::deque<std::int32_t> hero_queue;
    std::optional<InFlight> pending;
    Clock::time_point next_send{};
    Clock::time_point began_at{};
};

struct Context final {
    explicit Context(const CabbirdHostApiV1* host) : text(host) {}
    Localizer text;
    ConfigStore config;
    const CabbirdCoreServiceV1* core{};
    const CabbirdUiServiceV1* ui{};
    const CabbirdWindowServiceV1* windows{};
    const CabbirdIl2CppServiceV2* il2cpp{};
    CabbirdGenerationHandleV1 window{};
    native::Cache metadata;
    std::atomic<bool> running{}, start{}, stop{}, scan{true}, active_run{};
    std::atomic<Clock::rep> drawn_at{};
    std::mutex mutex;
    Settings settings;
    std::vector<HeroSnapshot> heroes;
    std::vector<GiftInfo> gifts;
    std::int32_t max_level{};
    std::optional<std::uint32_t> detected_daily_limit;
    bool sending{};
    Counters counters;
    // Game thread only.
    RunState run;
    std::vector<GiftInfo> gift_catalog_cache;
    std::int32_t cached_max_level{};
    Clock::time_point next_tick{}, next_refresh{}, settle_until{};
    bool daily_key_probed{};
    std::string last_diagnostic;
};

void Log(Context& c, std::string_view detail,
         CabbirdCoreLogLevelV1 level = CABBIRD_CORE_LOG_LEVEL_V1_WARNING) noexcept {
    try {
        if (c.core && c.core->log)
            c.core->log(c.core->user, level, StringView(std::string("AutoGift: ").append(detail)));
    } catch (...) {}
}

void Info(Context& c, std::string_view detail) noexcept {
    Log(c, detail, CABBIRD_CORE_LOG_LEVEL_V1_INFO);
}

void Diagnostic(Context& c, std::string_view detail) noexcept {
    try {
        if (detail != c.last_diagnostic) {
            c.last_diagnostic.assign(detail);
            Log(c, detail);
        }
    } catch (...) {}
}

void SaveSettings(Context& c) {
    if (!c.config.Queue(Json(c.settings))) Log(c, "settings save could not be queued");
}

bool Visible(const Context& c, Clock::time_point now) {
    return now - Clock::time_point(Clock::duration(c.drawn_at.load())) < kDrawnRecently;
}

std::string ToLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return out;
}

std::optional<std::uint32_t> ParseUInt(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
    if (text.empty()) return std::nullopt;
    std::uint32_t value{};
    const auto* first = text.data();
    const auto* last = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(first, last, value);
    if (ec != std::errc{} || ptr != last) return std::nullopt;
    return value;
}

std::string ReadLangString(native::Runtime& r, Object* lang) {
    if (!lang) return {};
    auto* cls = r.Api().v1.il2cpp_object_get_class(lang);
    auto* value = r.Invoke(r.Method(cls, "get_value", "System.String"), lang);
    return value ? r.View().ReadString(value).value_or(std::string{}) : std::string{};
}

// Compute remaining exp needed to reach max_level.
// Verified in live game: HeroData.favorabilityExp is per-level exp (e.g. lv5 exp=1460 while total(5)=24000, total(10)=72000).
std::int32_t ComputeRemainingExp(native::Runtime& r, std::int32_t level, std::int32_t exp,
                                 std::int32_t max_level) {
    if (max_level <= 0 || level >= max_level) return 0;
    const auto* total_exp_fn = r.Method(
        "Azur.Gameplay.Table.TDHeroFavorabilityExpTable", "getFavorabilityTotalExp",
        "System.Int32", {"System.Int32"}, true);
    std::int32_t max_arg = max_level;
    std::int32_t cur_arg = level;
    const std::int32_t total_max = r.Value<std::int32_t>(r.Invoke(total_exp_fn, nullptr, {&max_arg}));
    const std::int32_t total_cur = r.Value<std::int32_t>(r.Invoke(total_exp_fn, nullptr, {&cur_arg}));
    if (total_max <= 0) return 0;
    const std::int32_t span = std::max(0, total_max - std::max(0, total_cur));
    return std::max(0, span - std::max(0, exp));
}

void ProbeDailyLimitFromGameTable(native::Runtime& r, Context& c) {
    if (c.daily_key_probed) return;
    try {
        bool create = false;
        auto* inst = r.Invoke(
            r.Method("Azur.Gameplay.Table.TDGameTable", "GetInstance", "@ref", {"System.Boolean"}, true),
            nullptr, {&create});
        if (!inst) return;
        auto* inst_cls = r.Api().v1.il2cpp_object_get_class(inst);
        auto* keys = r.Invoke(r.Method(inst_cls, "GetKeysEnumerator", "@value"), inst);
        if (!keys) return;
        auto* enum_cls = r.Api().v1.il2cpp_object_get_class(keys);
        const auto* next = r.Method(enum_cls, "MoveNext", "System.Boolean");
        const auto* current = r.TryMethod(enum_cls, "get_Current", "System.String");
        if (!current) current = r.TryMethod(enum_cls, "get_Current", "@ref");
        if (!current) {
            c.daily_key_probed = true;
            return;
        }
        const auto* get_data_2 = r.TryMethod("Azur.Gameplay.Table.TDGameTable", "GetData", "@value",
            {"System.String", "System.Boolean"}, true);
        const auto* get_data_1 = get_data_2 ? nullptr : r.Method("Azur.Gameplay.Table.TDGameTable", "GetData", "@value",
            {"System.String"}, true);
        std::size_t scanned{};
        std::optional<std::uint32_t> detected;
        std::string detected_key;
        while (scanned < kMaxTableRows && r.Value<bool>(r.Invoke(next, keys))) {
            ++scanned;
            auto* key_obj = r.Invoke(current, keys);
            if (!key_obj) continue;
            const auto key = r.View().ReadString(key_obj).value_or(std::string{});
            const auto lower = ToLowerAscii(key);
            if (lower.find("gift") == std::string::npos) continue;
            Object* row{};
            if (get_data_2) {
                bool create_row = false;
                row = r.Invoke(get_data_2, nullptr, {key_obj, &create_row});
            } else {
                row = r.Invoke(get_data_1, nullptr, {key_obj});
            }
            if (!row) continue;
            auto* row_cls = r.Api().v1.il2cpp_object_get_class(row);
            auto* val_obj = r.Invoke(r.Method(row_cls, "get_value", "System.String"), row);
            const auto val_str = val_obj ? r.View().ReadString(val_obj).value_or(std::string{}) : std::string{};
            Info(c, "TDGameTable gift key: " + key + " = " + val_str);
            const bool looks_daily =
                (lower.find("daily") != std::string::npos || lower.find("day") != std::string::npos ||
                 lower.find("num") != std::string::npos || lower.find("limit") != std::string::npos ||
                 lower.find("max") != std::string::npos || lower.find("count") != std::string::npos ||
                 lower.find("times") != std::string::npos) &&
                lower.find("hero") != std::string::npos;
            if (looks_daily && !detected) {
                if (const auto parsed = ParseUInt(val_str); parsed && *parsed > 0 && *parsed <= kMaxDailyLimit) {
                    detected = *parsed;
                    detected_key = key;
                }
            }
        }
        if (scanned > 0) c.daily_key_probed = true;
        if (detected) {
            std::scoped_lock lock(c.mutex);
            c.detected_daily_limit = detected;
            Info(c, "detected daily gift limit " + std::to_string(*detected) + " from " + detected_key);
        }
    } catch (const std::exception& e) {
        Info(c, std::string("TDGameTable daily limit probe skipped: ") + e.what());
    }
}

struct Managers final {
    Object* hero{};
    Object* bag{};
    Object* gift{};
};

Managers GetManagers(native::Runtime& r) {
    constexpr const char* kWorld = "Lens.Gameplay.Modules.Azur.AzurWorld";
    Managers m;
    m.hero = r.Invoke(r.Method(kWorld, "get_heroMgr", "Azur.Gameplay.PlayerModule.HeroManager", {}, true));
    m.bag = r.Invoke(r.Method(kWorld, "get_BagMgr", "Azur.Gameplay.PlayerModule.BagManager", {}, true));
    m.gift = r.Invoke(r.Method(kWorld, "get_giftMgr", "Azur.Gameplay.PlayerModule.GiftManager", {}, true));
    return m;
}

std::int32_t ReadBagNum(native::Runtime& r, Object* bag_mgr, std::int32_t item_id) {
    auto* cls = r.Api().v1.il2cpp_object_get_class(bag_mgr);
    const auto* fn = r.Method(cls, "getItemNum", "System.Int32", {"System.Int32"});
    return std::max(0, r.Value<std::int32_t>(r.Invoke(fn, bag_mgr, {&item_id})));
}

void EnsureGiftCatalog(native::Runtime& r, Context& c) {
    if (!c.gift_catalog_cache.empty()) return;
    auto* key_list = r.Invoke(r.Method(
        "Azur.Gameplay.Table.TDHeroFavorabilityGiftTable", "getAllDataKeys", "@ref", {}, true));
    if (!key_list) return;
    const auto gift_ids = r.Ints(key_list);
    const auto* get_gift = r.Method("Azur.Gameplay.Table.TDHeroFavorabilityGiftTable", "GetData",
        "@value", {"System.Int32", "System.Boolean"}, true);
    const auto* get_item = r.Method("Azur.Gameplay.Table.TDCommonItemTable", "GetData",
        "@value", {"System.Int32", "System.Boolean"}, true);
    std::vector<GiftInfo> out;
    out.reserve(gift_ids.size());
    for (std::int32_t id : gift_ids) {
        if (id <= 0) continue;
        bool create = false;
        auto* row = r.Invoke(get_gift, nullptr, {&id, &create});
        if (!row) continue;
        auto* row_cls = r.Api().v1.il2cpp_object_get_class(row);
        GiftInfo g;
        g.id = id;
        g.normal_value = r.Value<std::int32_t>(r.Invoke(r.Method(row_cls, "get_normalValue", "System.Int32"), row));
        g.favour_value = r.Value<std::int32_t>(r.Invoke(r.Method(row_cls, "get_favourValue", "System.Int32"), row));
        if (g.normal_value <= 0 && g.favour_value <= 0) continue;
        g.name = ReadLangString(r, r.Invoke(r.Method(row_cls, "get_name", "@ref"), row));
        if (auto* fav_list = r.Invoke(r.Method(row_cls, "get_favourHero", "@ref"), row)) {
            for (std::int32_t hid : r.Ints(fav_list)) g.favour_heroes.insert(hid);
        }
        if (auto* item_row = r.Invoke(get_item, nullptr, {&id, &create})) {
            auto* item_cls = r.Api().v1.il2cpp_object_get_class(item_row);
            g.item_type = r.Value<std::int32_t>(r.Invoke(r.Method(item_cls, "get_type", "System.Int32"), item_row));
        }
        if (g.name.empty()) g.name = "Gift #" + std::to_string(id);
        out.push_back(std::move(g));
    }
    c.gift_catalog_cache = std::move(out);
}

void RefreshGiftStocks(native::Runtime& r, Object* bag_mgr, Context& c) {
    EnsureGiftCatalog(r, c);
    for (auto& g : c.gift_catalog_cache) {
        g.stock = ReadBagNum(r, bag_mgr, g.id);
    }
}

std::vector<HeroSnapshot> LoadHeroes(native::Runtime& r, Object* hero_mgr, std::int32_t max_level) {
    auto* mgr_cls = r.Api().v1.il2cpp_object_get_class(hero_mgr);
    auto* dict = r.Invoke(r.Method(mgr_cls, "GetHero", "@ref"), hero_mgr);
    if (!dict) return {};
    auto* dict_cls = r.Api().v1.il2cpp_object_get_class(dict);
    auto* enumerator = r.Invoke(r.Method(dict_cls, "GetEnumerator", "@value"), dict);
    if (!enumerator) return {};
    auto* enum_cls = r.Api().v1.il2cpp_object_get_class(enumerator);
    const auto* move_next = r.Method(enum_cls, "MoveNext", "System.Boolean");
    const auto* get_current = r.Method(enum_cls, "get_Current", "@value");
    const auto* name_fn = r.TryMethod(mgr_cls, "GetHeroNameWithDefault", "System.String",
        {"System.UInt64", "System.Int32"});
    const auto* name_fallback = r.TryMethod(mgr_cls, "GetHeroName", "System.String", {"System.UInt64"});

    std::vector<HeroSnapshot> heroes;
    std::size_t guard_count{};
    while (guard_count < kMaxHeroes && r.Value<bool>(r.Invoke(move_next, enumerator))) {
        ++guard_count;
        auto* pair = r.Invoke(get_current, enumerator);
        if (!pair) continue;
        auto* pair_cls = r.Api().v1.il2cpp_object_get_class(pair);
        auto* hero_obj = r.Invoke(r.Method(pair_cls, "get_Value", "@ref"), pair);
        if (!hero_obj) continue;

        HeroSnapshot h;
        h.guid = r.Read<std::uint64_t>(hero_obj, "guid", "System.UInt64");
        h.config_id = r.Read<std::int32_t>(hero_obj, "configId", "System.Int32");
        if (h.config_id <= 0) continue;
        h.level = r.Read<std::int32_t>(hero_obj, "favorabilityLevel", "System.Int32");
        h.exp = r.Read<std::int32_t>(hero_obj, "favorabilityExp", "System.Int32");
        h.daily_sent = r.Read<std::uint32_t>(hero_obj, "dailyGiftNum", "System.UInt32");
        h.is_max = max_level > 0 && h.level >= max_level;
        h.remaining_exp = ComputeRemainingExp(r, h.level, h.exp, max_level);

        Object* name_obj{};
        if (name_fn) {
            auto guid_arg = h.guid;
            auto cfg_arg = h.config_id;
            name_obj = r.Invoke(name_fn, hero_mgr, {&guid_arg, &cfg_arg});
        } else if (name_fallback) {
            auto guid_arg = h.guid;
            name_obj = r.Invoke(name_fallback, hero_mgr, {&guid_arg});
        }
        h.name = name_obj ? r.View().ReadString(name_obj).value_or(std::string{}) : std::string{};
        if (h.name.empty()) h.name = "Hero #" + std::to_string(h.config_id);
        heroes.push_back(std::move(h));
    }
    std::sort(heroes.begin(), heroes.end(), [](const HeroSnapshot& a, const HeroSnapshot& b) {
        if (a.is_max != b.is_max) return !a.is_max;
        if (a.level != b.level) return a.level > b.level;
        return a.config_id < b.config_id;
    });
    return heroes;
}

std::optional<HeroSnapshot> ReadSingleHero(native::Runtime& r, Object* hero_mgr,
                                           std::int32_t config_id, std::int32_t max_level) {
    auto* mgr_cls = r.Api().v1.il2cpp_object_get_class(hero_mgr);
    const auto* get_by_id = r.Method(mgr_cls, "GetHeroByConfigId", "Azur.Gameplay.PlayerModule.HeroData",
        {"System.Int32"});
    auto* hero_obj = r.Invoke(get_by_id, hero_mgr, {&config_id});
    if (!hero_obj) return std::nullopt;
    HeroSnapshot h;
    h.guid = r.Read<std::uint64_t>(hero_obj, "guid", "System.UInt64");
    h.config_id = config_id;
    h.level = r.Read<std::int32_t>(hero_obj, "favorabilityLevel", "System.Int32");
    h.exp = r.Read<std::int32_t>(hero_obj, "favorabilityExp", "System.Int32");
    h.daily_sent = r.Read<std::uint32_t>(hero_obj, "dailyGiftNum", "System.UInt32");
    h.is_max = max_level > 0 && h.level >= max_level;
    h.remaining_exp = ComputeRemainingExp(r, h.level, h.exp, max_level);
    return h;
}

void RefreshSnapshot(native::Runtime& r, Context& c) {
    const auto m = GetManagers(r);
    if (!m.hero || !m.bag || !m.gift) return;
    ProbeDailyLimitFromGameTable(r, c);
    if (c.cached_max_level <= 0) {
        c.cached_max_level = r.Value<std::int32_t>(r.Invoke(r.Method(
            "Azur.Gameplay.Table.TDHeroFavorabilityExpTable", "getMaxFavorabilityLevel", "System.Int32", {}, true)));
    }
    RefreshGiftStocks(r, m.bag, c);
    auto heroes = LoadHeroes(r, m.hero, c.cached_max_level);
    std::scoped_lock lock(c.mutex);
    c.max_level = c.cached_max_level;
    c.gifts = c.gift_catalog_cache;
    c.heroes = std::move(heroes);
}

std::uint32_t ActiveDailyLimit(const Context& c, const Settings& s) {
    if (c.detected_daily_limit) return *c.detected_daily_limit;
    return s.manual_daily_limit;
}

struct PlannedSend final {
    std::int32_t gift_id{};
    std::int32_t item_type{};
    std::uint32_t count{};
    std::int32_t value_each{};
    bool preferred{};
};

std::optional<PlannedSend> PickNextGift(const HeroSnapshot& hero, const std::vector<GiftInfo>& gifts,
                                        const Settings& settings, std::uint32_t daily_limit) {
    if (hero.is_max || hero.remaining_exp <= 0) return std::nullopt;
    std::uint32_t remaining_daily = kMaxDailyLimit;
    if (daily_limit > 0) {
        if (hero.daily_sent >= daily_limit) return std::nullopt;
        remaining_daily = daily_limit - hero.daily_sent;
    }

    struct Candidate {
        const GiftInfo* gift{};
        std::uint32_t available{};
        std::int32_t value{};
        bool preferred{};
    };
    std::vector<Candidate> candidates;
    for (const auto& g : gifts) {
        if (g.item_type <= 0) continue;
        if (static_cast<std::uint32_t>(std::max(0, g.stock)) <= settings.reserve_per_gift) continue;
        const std::uint32_t avail = static_cast<std::uint32_t>(g.stock) - settings.reserve_per_gift;
        const bool preferred = g.favour_heroes.contains(hero.config_id);
        if (settings.strategy == PreferredOnly && !preferred) continue;
        const std::int32_t val = preferred ? g.favour_value : g.normal_value;
        if (val <= 0) continue;
        candidates.push_back({&g, avail, val, preferred});
    }
    if (candidates.empty()) return std::nullopt;

    auto cmp_primary = [&](const Candidate& a, const Candidate& b) {
        if (settings.strategy == PreferredFirst && a.preferred != b.preferred)
            return a.preferred;
        if (a.value != b.value) return a.value > b.value;
        return a.gift->id < b.gift->id;
    };
    std::sort(candidates.begin(), candidates.end(), cmp_primary);

    if (!settings.anti_overflow) {
        const auto& top = candidates.front();
        const std::uint32_t need = static_cast<std::uint32_t>((hero.remaining_exp + top.value - 1) / top.value);
        const std::uint32_t count = std::min({top.available, remaining_daily, std::max<std::uint32_t>(1, need)});
        if (count > 0) return PlannedSend{top.gift->id, top.gift->item_type, count, top.value, top.preferred};
        return std::nullopt;
    }

    // Pass 1 (anti-overflow): find a gift that fits within remaining_exp without overflowing.
    for (const auto& cand : candidates) {
        const std::uint32_t fit = static_cast<std::uint32_t>(hero.remaining_exp / cand.value);
        if (fit > 0) {
            const std::uint32_t count = std::min({cand.available, remaining_daily, fit});
            if (count > 0) return PlannedSend{cand.gift->id, cand.gift->item_type, count, cand.value, cand.preferred};
        }
    }

    // Pass 2: remaining_exp is smaller than every candidate gift's value.
    if (settings.allow_last_overflow) {
        // Pick the smallest-value candidate (still honoring preference order for PreferredFirst)
        // to minimize wasted favorability exp.
        auto best = std::min_element(candidates.begin(), candidates.end(), [&](const Candidate& a, const Candidate& b) {
            if (settings.strategy == PreferredFirst && a.preferred != b.preferred)
                return a.preferred;
            if (a.value != b.value) return a.value < b.value;
            return a.gift->id < b.gift->id;
        });
        if (best != candidates.end() && remaining_daily >= 1 && best->available >= 1) {
            return PlannedSend{best->gift->id, best->gift->item_type, 1, best->value, best->preferred};
        }
    }
    return std::nullopt;
}

void SendGiftProto(native::Runtime& r, Object* gift_mgr, std::int32_t hero_id,
                   std::int32_t item_id, std::int32_t item_type, std::uint32_t num) {
    auto* proto = r.New("Protocal.Cs.CSSendHeroGift");
    auto* cls = r.Api().v1.il2cpp_object_get_class(proto);
    auto u_item = static_cast<std::uint32_t>(item_id);
    auto u_num = num;
    auto u_hero = static_cast<std::uint32_t>(hero_id);
    auto u_type = static_cast<std::uint32_t>(item_type);
    r.Invoke(r.Method(cls, "set_itemId", "System.Void", {"System.UInt32"}), proto, {&u_item});
    r.Invoke(r.Method(cls, "set_num", "System.Void", {"System.UInt32"}), proto, {&u_num});
    r.Invoke(r.Method(cls, "set_heroId", "System.Void", {"System.UInt32"}), proto, {&u_hero});
    r.Invoke(r.Method(cls, "set_itemType", "System.Void", {"System.UInt32"}), proto, {&u_type});
    auto* mgr_cls = r.Api().v1.il2cpp_object_get_class(gift_mgr);
    r.Invoke(r.Method(mgr_cls, "reqSendgift", "System.Void", {"Protocal.Cs.CSSendHeroGift"}), gift_mgr, {proto});
}

void FinishRun(Context& c, std::string_view reason) {
    const auto began = c.run.began_at;
    c.run = {};
    Counters counters;
    {
        std::scoped_lock lock(c.mutex);
        if (!c.sending) return;
        counters = c.counters;
        c.sending = false;
    }
    c.active_run.store(false);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - began).count();
    Info(c, "run ended (" + std::string(reason) + "): items_sent=" + std::to_string(counters.items_sent) +
        " requests=" + std::to_string(counters.requests_confirmed) + " skipped=" +
        std::to_string(counters.skipped) + " elapsed=" + std::to_string(ms) + "ms");
}

void BeginRun(Context& c) {
    std::vector<std::int32_t> selected;
    {
        std::scoped_lock lock(c.mutex);
        selected = c.settings.heroes;
        c.counters = {};
        c.sending = !selected.empty();
    }
    c.active_run.store(!selected.empty());
    c.run = {};
    c.run.hero_queue.assign(selected.begin(), selected.end());
    if (!selected.empty()) {
        c.run.began_at = Clock::now();
        Info(c, "run started for " + std::to_string(selected.size()) + " selected hero(es)");
    }
}

CabbirdStatusV1 CABBIRD_CALL Tick(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        if (!api || api->struct_size < sizeof(*api) || api->api_version != 2)
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        const auto now = Clock::now();
        if (c.stop.exchange(false)) {
            if (c.run.pending) c.settle_until = std::max(c.settle_until, c.run.pending->deadline);
            FinishRun(c, "stopped");
        }

        bool sending{};
        {
            std::scoped_lock lock(c.mutex);
            sending = c.sending;
        }
        c.active_run.store(sending);

        native::Runtime r(*api, &c.metadata);
        bool refreshed_this_tick = false;
        if (c.scan.exchange(false) || (!sending && Visible(c, now) && now >= c.next_refresh)) {
            c.next_refresh = now + kSnapshotRefresh;
            RefreshSnapshot(r, c);
            refreshed_this_tick = true;
        }

        if (c.start.load() && now >= c.settle_until) {
            c.start.store(false);
            RefreshSnapshot(r, c);
            refreshed_this_tick = true;
            BeginRun(c);
            std::scoped_lock lock(c.mutex);
            sending = c.sending;
        }

        if (!sending) return Ok();

        const auto m = GetManagers(r);
        if (!m.hero || !m.bag || !m.gift) {
            FinishRun(c, "game managers unavailable");
            return Ok();
        }

        std::int32_t max_level{};
        Settings settings;
        std::uint32_t daily_limit{};
        {
            std::scoped_lock lock(c.mutex);
            max_level = c.max_level;
            settings = c.settings;
            daily_limit = ActiveDailyLimit(c, settings);
        }

        // 1. Check in-flight reply confirmation.
        if (c.run.pending) {
            const auto& inflight = *c.run.pending;
            const auto hero_now = ReadSingleHero(r, m.hero, inflight.hero_id, max_level);
            const std::int32_t bag_now = ReadBagNum(r, m.bag, inflight.gift_id);
            const bool confirmed =
                bag_now < inflight.bag_before ||
                (hero_now && (hero_now->daily_sent > inflight.daily_before ||
                              hero_now->level > inflight.level_before ||
                              hero_now->exp != inflight.exp_before));
            if (confirmed) {
                {
                    std::scoped_lock lock(c.mutex);
                    c.counters.items_sent += inflight.sent_num;
                    ++c.counters.requests_confirmed;
                }
                c.run.pending.reset();
                c.run.next_send = now + kStepDelay;
                RefreshSnapshot(r, c);
                return Ok();
            }
            if (now >= inflight.deadline) {
                Log(c, "gift reply timed out for hero=" + std::to_string(inflight.hero_id) +
                    " gift=" + std::to_string(inflight.gift_id) + "; skipping hero");
                {
                    std::scoped_lock lock(c.mutex);
                    ++c.counters.skipped;
                }
                c.run.pending.reset();
                if (!c.run.hero_queue.empty() && c.run.hero_queue.front() == inflight.hero_id)
                    c.run.hero_queue.pop_front();
                c.run.next_send = now + kStepDelay;
                RefreshSnapshot(r, c);
            }
            return Ok();
        }

        if (now < c.run.next_send) return Ok();

        // 2. Pick next hero and plan next gift send.
        if (!refreshed_this_tick) {
            RefreshGiftStocks(r, m.bag, c);
        }
        while (!c.run.hero_queue.empty()) {
            const std::int32_t hero_id = c.run.hero_queue.front();
            const auto hero_now = ReadSingleHero(r, m.hero, hero_id, max_level);
            if (!hero_now) {
                c.run.hero_queue.pop_front();
                std::scoped_lock lock(c.mutex);
                ++c.counters.skipped;
                continue;
            }
            const auto planned = PickNextGift(*hero_now, c.gift_catalog_cache, settings, daily_limit);
            if (!planned) {
                c.run.hero_queue.pop_front();
                continue;
            }
            const std::int32_t bag_before = ReadBagNum(r, m.bag, planned->gift_id);
            if (bag_before < static_cast<std::int32_t>(planned->count)) {
                c.run.hero_queue.pop_front();
                continue;
            }
            Info(c, "sending hero=" + std::to_string(hero_id) + " item=" + std::to_string(planned->gift_id) +
                " type=" + std::to_string(planned->item_type) + " num=" + std::to_string(planned->count) +
                " pref=" + std::to_string(planned->preferred ? 1 : 0) +
                " remainExp=" + std::to_string(hero_now->remaining_exp));
            SendGiftProto(r, m.gift, hero_id, planned->gift_id, planned->item_type, planned->count);
            c.run.pending = InFlight{
                hero_id, planned->gift_id, planned->count, bag_before,
                hero_now->daily_sent, hero_now->exp, hero_now->level, now + kReplyTimeout};
            return Ok();
        }

        RefreshSnapshot(r, c);
        FinishRun(c, "completed");
        return Ok();
    } catch (const std::exception& e) {
        Diagnostic(c, e.what());
        FinishRun(c, "error");
        return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
    } catch (...) {
        FinishRun(c, "unexpected error");
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

void CABBIRD_CALL Update(void* raw, double) noexcept {
    auto& c = *static_cast<Context*>(raw);
    if (!c.running.load()) return;
    try {
        const auto now = Clock::now();
        if (now < c.next_tick) return;
        const bool idle = !c.active_run.load() && !c.start.load() && !c.stop.load() && !c.scan.load() &&
            !(Visible(c, now) && now >= c.next_refresh);
        if (idle) return;
        c.next_tick = now + kTick;
        static_cast<void>(c.il2cpp->with_runtime_v2(c.il2cpp->user, Tick, &c));
    } catch (...) {}
}

void CABBIRD_CALL Draw(void* raw, const CabbirdUiServiceV1* ui) noexcept {
    auto& c = *static_cast<Context*>(raw);
    if (!ui || !c.window.id) return;
    try {
        std::int32_t visible{};
        if (!Succeeded(c.windows->begin(c.windows->user, c.window, 0, &visible))) return;
        struct End {
            Context& c;
            ~End() { static_cast<void>(c.windows->end(c.windows->user, c.window)); }
        } end{c};
        if (!visible) return;
        c.drawn_at.store(Clock::now().time_since_epoch().count());

        struct RenderSnapshot final {
            bool busy{};
            Counters counters;
            std::uint32_t gift_types{};
            std::uint64_t gift_total{};
            std::int32_t max_level{};
            std::optional<std::uint32_t> detected_daily_limit;
            Settings settings;
            std::vector<HeroSnapshot> heroes;
        };
        RenderSnapshot snap;
        {
            std::scoped_lock lock(c.mutex);
            snap.busy = c.sending;
            snap.counters = c.counters;
            for (const auto& g : c.gifts) {
                if (g.stock > 0) {
                    ++snap.gift_types;
                    snap.gift_total += static_cast<std::uint64_t>(g.stock);
                }
            }
            snap.max_level = c.max_level;
            snap.detected_daily_limit = c.detected_daily_limit;
            snap.settings = c.settings;
            snap.heroes = c.heroes;
        }

        bool settings_changed = false;
        const auto persist_settings = [&]() {
            if (!settings_changed) return;
            std::scoped_lock lock(c.mutex);
            c.settings = std::move(snap.settings);
            SaveSettings(c);
        };

        // Top action bar
        if (ui->button_enabled(ui->user, StringView(c.text.Text("action.start", "Start")), 0, 0,
                !snap.busy && !c.start.load() && !snap.settings.heroes.empty() && !snap.heroes.empty())) {
            c.start.store(true);
        }
        ui->same_line(ui->user, 0, -1);
        if (ui->button_enabled(ui->user, StringView(c.text.Text("action.stop", "Stop")), 0, 0, snap.busy)) {
            c.stop.store(true);
        }
        ui->same_line(ui->user, 0, -1);
        if (ui->button_enabled(ui->user, StringView(c.text.Text("action.scan", "Refresh")), 0, 0, !snap.busy)) {
            c.scan.store(true);
        }

        // Counters & bag summary
        {
            const std::string s0 = std::to_string(snap.counters.items_sent);
            const std::string s1 = std::to_string(snap.counters.requests_confirmed);
            const std::string s2 = std::to_string(snap.counters.skipped);
            const std::array<std::string_view, 3> args{s0, s1, s2};
            ui->text(ui->user, StringView(c.text.Format("run.counters", "Sent {0}  Confirmed {1}  Skipped {2}", args)));
        }
        {
            const std::string a0 = std::to_string(snap.gift_types);
            const std::string a1 = std::to_string(snap.gift_total);
            const std::array<std::string_view, 2> args{a0, a1};
            ui->text(ui->user, StringView(c.text.Format("summary.bag", "Bag gifts: {0} types / {1} total", args)));
        }
        ui->separator(ui->user);

        // Strategy selector
        ui->text(ui->user, StringView(c.text.Text("strategy.label", "Strategy")));
        auto strat_btn = [&](Strategy value, const char* key, const char* english) {
            const auto label = c.text.Text(key, english);
            if (ui->button_selected(ui->user, StringView(label), 0, 0, snap.settings.strategy == value, 1) &&
                snap.settings.strategy != value) {
                snap.settings.strategy = value;
                settings_changed = true;
            }
        };
        strat_btn(PreferredOnly, "strategy.preferred_only", "Preferred only");
        ui->same_line(ui->user, 0, -1);
        strat_btn(PreferredFirst, "strategy.preferred_first", "Preferred first");
        ui->same_line(ui->user, 0, -1);
        strat_btn(HighestValue, "strategy.highest_value", "Highest value");

        // Anti-overflow & reserve & daily limit settings
        int anti_overflow = snap.settings.anti_overflow ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.text.Text("settings.anti_overflow", "Anti-overflow at max level")), &anti_overflow)) {
            snap.settings.anti_overflow = anti_overflow != 0;
            settings_changed = true;
        }
        if (snap.settings.anti_overflow) {
            int allow_last = snap.settings.allow_last_overflow ? 1 : 0;
            if (ui->checkbox(ui->user, StringView(c.text.Text("settings.allow_last_overflow", "Allow final 1 gift to finish max level")), &allow_last)) {
                snap.settings.allow_last_overflow = allow_last != 0;
                settings_changed = true;
            }
        }

        ui->text(ui->user, StringView(c.text.Text("settings.reserve", "Reserve per gift")));
        ui->same_line(ui->user, 0, -1);
        ui->set_next_item_width(ui->user, 110);
        if (ui->input_uint32(ui->user, StringView("##reserve"), &snap.settings.reserve_per_gift, 1, 10)) {
            snap.settings.reserve_per_gift = std::min(snap.settings.reserve_per_gift, kMaxReserve);
            settings_changed = true;
        }

        if (snap.detected_daily_limit) {
            const std::string lim = std::to_string(*snap.detected_daily_limit);
            const std::array<std::string_view, 1> args{lim};
            ui->text(ui->user, StringView(c.text.Format("summary.daily_auto", "Daily limit: {0} (table)", args)));
        } else {
            ui->text(ui->user, StringView(c.text.Text("settings.daily_limit", "Daily limit per hero")));
            ui->same_line(ui->user, 0, -1);
            ui->set_next_item_width(ui->user, 110);
            if (ui->input_uint32(ui->user, StringView("##daily-limit"), &snap.settings.manual_daily_limit, 1, 5)) {
                snap.settings.manual_daily_limit = std::min(snap.settings.manual_daily_limit, kMaxDailyLimit);
                settings_changed = true;
            }
            ui->same_line(ui->user, 0, -1);
            if (snap.settings.manual_daily_limit == 0) {
                ui->text(ui->user, StringView(c.text.Text("summary.daily_unlimited", "Daily limit: unlimited (manual)")));
            } else {
                const std::string lim = std::to_string(snap.settings.manual_daily_limit);
                const std::array<std::string_view, 1> args{lim};
                ui->text(ui->user, StringView(c.text.Format("summary.daily_manual", "Daily limit: {0} (manual)", args)));
            }
        }

        ui->separator(ui->user);

        // Quick selection buttons
        if (ui->button(ui->user, StringView(c.text.Text("action.select_unfinished", "Select unfinished")), 0, 0)) {
            snap.settings.heroes.clear();
            for (const auto& h : snap.heroes) {
                if (!h.is_max && snap.settings.heroes.size() < kMaxSelectedHeroes)
                    snap.settings.heroes.push_back(h.config_id);
            }
            settings_changed = true;
        }
        ui->same_line(ui->user, 0, -1);
        if (ui->button(ui->user, StringView(c.text.Text("action.clear_selection", "Clear")), 0, 0)) {
            snap.settings.heroes.clear();
            settings_changed = true;
        }

        // Hero list
        if (!ui->begin_child(ui->user, StringView("auto-gift.heroes"), 0, 0, 0)) {
            ui->end_child(ui->user);
            persist_settings();
            return;
        }
        if (snap.heroes.empty()) {
            ui->text(ui->user, StringView(c.text.Text("hero.empty", "No heroes loaded yet; click Refresh in game")));
        } else if (ui->begin_table(ui->user, StringView("##auto-gift-heroes"), 2,
                       CABBIRD_UI_TABLE_V1_SIZING_FIXED_FIT, 0, 0)) {
            const std::uint32_t lim = snap.detected_daily_limit
                ? *snap.detected_daily_limit : snap.settings.manual_daily_limit;
            for (const auto& h : snap.heroes) {
                ui->table_next_row(ui->user);
                ui->table_next_column(ui->user);
                const std::string lv = std::to_string(h.level);
                const std::string max_lv = std::to_string(snap.max_level);
                const std::string daily = std::to_string(h.daily_sent);
                std::string label;
                if (lim > 0) {
                    const std::string lim_s = std::to_string(lim);
                    const std::array<std::string_view, 5> args{h.name, lv, max_lv, daily, lim_s};
                    label = c.text.Format("hero.row", "{0}  Lv.{1}/{2}  Today {3}/{4}", args);
                } else {
                    const std::array<std::string_view, 4> args{h.name, lv, max_lv, daily};
                    label = c.text.Format("hero.row_unlimited", "{0}  Lv.{1}/{2}  Today {3}", args);
                }
                if (h.is_max) {
                    label += "  [" + c.text.Text("hero.max", "Max") + "]";
                } else {
                    const std::string rem = std::to_string(h.remaining_exp);
                    const std::array<std::string_view, 1> rem_args{rem};
                    label += "  (" + c.text.Format("hero.need_exp", "Need {0}", rem_args) + ")";
                }
                ui->text(ui->user, StringView(label));

                ui->table_next_column(ui->user);
                auto& selected = snap.settings.heroes;
                const auto found = std::find(selected.begin(), selected.end(), h.config_id);
                int checked = found != selected.end() ? 1 : 0;
                if (ui->checkbox(ui->user, StringView("##hero-" + std::to_string(h.config_id)), &checked)) {
                    if (checked && found == selected.end() && selected.size() < kMaxSelectedHeroes)
                        selected.push_back(h.config_id);
                    else if (!checked && found != selected.end())
                        selected.erase(found);
                    settings_changed = true;
                }
            }
            ui->end_table(ui->user);
        }
        ui->end_child(ui->user);
        persist_settings();
    } catch (...) {}
}

CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output) return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        c->core = Query<CabbirdCoreServiceV1>(host, CABBIRD_CORE_SERVICE_V1_ID);
        c->ui = Query<CabbirdUiServiceV1>(host, CABBIRD_UI_SERVICE_V1_ID);
        c->windows = Query<CabbirdWindowServiceV1>(host, CABBIRD_WINDOW_SERVICE_V1_ID);
        const auto runtime = Host(host).Query<CabbirdIl2CppServiceV2>(CABBIRD_IL2CPP_SERVICE_V2_ID, 2);
        if (runtime && runtime->struct_size >= sizeof(CabbirdIl2CppServiceV2)) c->il2cpp = runtime.get();
        if (!c->core || !c->ui || !c->ui->text || !c->ui->button || !c->ui->button_enabled || !c->ui->button_selected ||
            !c->ui->checkbox || !c->ui->input_uint32 || !c->ui->set_next_item_width || !c->ui->same_line ||
            !c->ui->separator || !c->ui->begin_child || !c->ui->end_child || !c->ui->begin_table ||
            !c->ui->table_next_row || !c->ui->table_next_column || !c->ui->end_table ||
            !c->windows || !c->windows->register_window || !c->windows->release_window || !c->windows->begin ||
            !c->windows->end || !c->windows->state || !c->il2cpp || !c->il2cpp->with_runtime_v2) {
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        }
        const auto config_status = c->config.Bind(host, "auto-gift-settings", Schema());
        if (!Succeeded(config_status)) return config_status;
        try {
            if (const auto value = c->config.Read()) {
                auto saved = value->get<Settings>();
                std::erase_if(saved.heroes, [](std::int32_t id) { return id <= 0; });
                std::sort(saved.heroes.begin(), saved.heroes.end());
                saved.heroes.erase(std::unique(saved.heroes.begin(), saved.heroes.end()), saved.heroes.end());
                if (saved.strategy >= PreferredOnly && saved.strategy <= HighestValue &&
                    saved.reserve_per_gift <= kMaxReserve && saved.manual_daily_limit <= kMaxDailyLimit &&
                    saved.heroes.size() <= kMaxSelectedHeroes) {
                    c->settings = std::move(saved);
                }
            }
        } catch (const std::exception& error) {
            Log(*c, std::string("saved settings ignored: ") + error.what());
        }
        *output = c.release();
        return Ok();
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

CabbirdStatusV1 CABBIRD_CALL Start(void* raw) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        const auto title = c.text.Text("window.title", "Auto Gift");
        CabbirdWindowSpecV1 spec{};
        spec.struct_size = sizeof(spec);
        spec.id = StringView("auto-gift");
        spec.title = StringView(title);
        spec.initial_width = 520;
        spec.initial_height = 560;
        spec.minimum_width = 340;
        spec.minimum_height = 280;
        spec.maximum_width = 8192;
        spec.maximum_height = 8192;
        spec.default_open = 1;
        const auto status = c.windows->register_window(c.windows->user, &spec, &c.window);
        if (Succeeded(status)) {
            c.scan.store(true);
            c.running.store(true);
        }
        return status;
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

CabbirdStatusV1 CABBIRD_CALL Stop(void* raw, std::uint32_t) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        c.running.store(false);
        c.start.store(false);
        c.stop.store(false);
        c.active_run.store(false);
        {
            std::scoped_lock lock(c.mutex);
            c.sending = false;
        }
        const bool saved = c.config.Stop();
        auto result = saved ? Ok() : Status(CABBIRD_STATUS_V1_FAILED);
        if (c.window.id) {
            const auto status = c.windows->release_window(c.windows->user, c.window);
            if (Succeeded(status) || status.code == CABBIRD_STATUS_V1_NOT_FOUND) c.window = {};
            else if (Succeeded(result)) result = status;
        }
        return result;
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

void CABBIRD_CALL Unload(void* raw) noexcept {
    try {
        delete static_cast<Context*>(raw);
    } catch (...) {}
}
} // namespace

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1* d) {
    if (!d || d->struct_size < sizeof(*d) || d->api_major != CABBIRD_PLUGIN_API_V1_MAJOR)
        return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *d = {sizeof(*d), CABBIRD_PLUGIN_API_V1_MAJOR, CABBIRD_PLUGIN_API_V1_MINOR,
        StringView("cabbird.auto-gift"), StringView("Auto Gift"),
        StringView("Cabbird / mowuwuwu"), StringView("1.0.0"),
        Load, Start, Stop, Unload, Update, Draw};
    return Ok();
}
