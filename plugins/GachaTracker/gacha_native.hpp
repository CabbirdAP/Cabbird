#pragma once

// Game access for GachaTracker. Every function runs inside one Game with_runtime_v2 callback and
// returns plain values. History pages are asked for through the game's own GachaManager, the same
// call its history page makes: ReqGachaHistory(type, cursor of the previous page, 5).
#include "cabbird/plugin_support/inventory_native.hpp"
#include "cabbird/plugin_support/native_reply.hpp"
#include "gacha_data.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace gachatracker::game {
using cabbird::plugins::native::Object;
using cabbird::plugins::native::Runtime;
namespace inventory = cabbird::plugins::inventory;

constexpr auto kManager = "Azur.Gameplay.PlayerModule.GachaManager";
constexpr auto kLangString = "Lens.Gameplay.Modules.BigWorld.Config.LangString";
// The history page asks for five records a page; the tracker asks the same.
constexpr std::int32_t kPageSize = 5;
// Gacha type ids probed in the type table; the JP client uses 1, 2, 8, 9 and 10.
constexpr std::int32_t kMaxGachaType = 32;

inline bool TablesReady(Runtime& r) {
    return r.Value<bool>(r.Invoke(r.Method("Azur.Gameplay.Core.Table.TableMgr", "TableLoadReady", "System.Boolean", {}, true)));
}
inline Object* Manager(Runtime& r) { return inventory::Static(r, inventory::World, "get_GachaMgr", kManager); }

// The game keeps the history reply in its manager and reads it again frames later; it must not be
// a pooled protocol object that is recycled after the network callback.
inline void RequireRetainedReply(Runtime& r) {
    for (const auto* id : {"CSProtoGachaHistory", "CSProtoGachaHistoryNtf"})
        cabbird::plugins::native::RequireUnpooledReply(r, r.Enum("Protocal.ProtoID.CSProtoIDType", id));
}

// True while the game's own gacha detail and history page is open; it uses the same reply slot.
inline bool HistoryPageOpen(Runtime& r) {
    auto* name = r.Static<Object*>(r.Field("Gameplay.Manager.UIManager.UIPageName", "pageGachaInfo", "System.String", true));
    cabbird::plugins::native::Require(name != nullptr, "Gacha page identifier unavailable");
    return r.Value<bool>(r.Invoke(r.Method("Azur.Gameplay.UI.UIManager", "IsPageOpeningOrOpened", "System.Boolean",
        {"System.String"}, true), nullptr, {name}));
}

template<class T> T Get(Runtime& r, Object* object, const char* getter) {
    return r.Value<T>(inventory::Call(r, object, getter, cabbird::plugins::native::ScalarName<T>().data()));
}

struct Pity {
    std::uint32_t id{}, count{};
    bool completed{};
};
struct Pool {
    std::uint32_t id{}, draws{};
    std::vector<Pity> pities;
};
// The pools the server reported at login and after every pull, with their pity counters.
inline std::vector<Pool> Pools(Runtime& r, Object* manager) {
    std::vector<Pool> result;
    auto* info = inventory::Call(r, manager, "GetGachaInfo", "Protocal.Cs.SCGetGachaInfo");
    if (!info) return result;
    for (auto* entry : r.Items(inventory::Call(r, info, "get_gachaPools", "@ref"), 256)) {
        auto* pool = entry ? inventory::Call(r, entry, "get_gachaPool", "Protocal.Cs.GachaPool") : nullptr;
        if (!pool) continue;
        Pool value{Get<std::uint32_t>(r, pool, "get_poolId"), Get<std::uint32_t>(r, pool, "get_poolDrawCount")};
        for (auto* pity : r.Items(inventory::Call(r, entry, "get_pities", "@ref"), 64))
            if (pity) value.pities.push_back({Get<std::uint32_t>(r, pity, "get_pityId"), Get<std::uint32_t>(r, pity, "get_pityCount"),
                Get<bool>(r, pity, "get_isCompleted")});
        result.push_back(std::move(value));
    }
    return result;
}

// The UI shares this slot. Only clear a response after accepting it.
inline Object* CurrentReply(Runtime& r, Object* manager) {
    return inventory::Call(r, manager, "GetGachaHistory", "Protocal.Cs.SCGachaHistoryNtf");
}
inline void Clear(Runtime& r, Object* manager) { inventory::Call(r, manager, "ClearGachaHistory", "System.Void"); }

inline void RequestPage(Runtime& r, Object* manager, std::uint32_t type, std::uint64_t cursor) {
    auto gachaType = static_cast<std::int32_t>(type);
    auto at = static_cast<std::int64_t>(cursor);
    auto size = kPageSize;
    inventory::Call(r, manager, "ReqGachaHistory", "System.Void", {"System.Int32", "System.Int64", "System.Int32"},
        {&gachaType, &at, &size});
}

// Preserve the standalone tracker's original reset-before-request contract.
inline void Request(Runtime& r, Object* manager, std::uint32_t type, std::uint64_t cursor) {
    Clear(r, manager);
    RequestPage(r, manager, type, cursor);
}

struct Page {
    Records records;
    std::uint64_t nextCursor{};
    bool hasMore{};
    std::uint64_t totalCount{};
    bool operator==(const Page&) const = default;
};

inline Page ReadPage(Runtime& r, Object* reply, std::uint32_t type) {
    Page page;
    page.totalCount = Get<std::uint64_t>(r, reply, "get_totalCount");
    page.nextCursor = Get<std::uint64_t>(r, reply, "get_nextCursor");
    page.hasMore = Get<bool>(r, reply, "get_hasMore");
    for (auto* entry : r.Items(inventory::Call(r, reply, "get_items", "@ref"), 1000)) {
        if (!entry) continue;
        Record record{type, Get<std::uint64_t>(r, entry, "get_recordId"), Get<std::uint32_t>(r, entry, "get_poolId"),
            Get<std::uint64_t>(r, entry, "get_gachaTime")};
        for (auto* item : r.Items(inventory::Call(r, entry, "get_items", "@ref"), 100))
            if (item) record.items.push_back({Get<std::uint32_t>(r, item, "get_itemType"), Get<std::uint32_t>(r, item, "get_itemId"),
                Get<std::uint32_t>(r, item, "get_itemNum")});
        page.records.push_back(std::move(record));
    }
    return page;
}

inline std::optional<Page> Reply(Runtime& r, Object* manager, std::uint32_t type) {
    if (auto* reply = CurrentReply(r, manager)) return ReadPage(r, reply, type);
    return std::nullopt;
}

// Table rows by id. These tables are global (the gacha and reward pages read them anywhere), so
// GetData runs without a scene check; a row whose key does not answer back is treated as missing.
class Tables final {
public:
    // Fills in what `infos` does not know yet about the given records and pools.
    void Resolve(Runtime& r, Infos& infos, const Records& records, const std::vector<Pool>& pools) {
        if (!typesRead_) {
            for (std::int32_t id = 1; id <= kMaxGachaType; ++id)
                if (auto* row = Row(r, "TDGachaTypeTable", "TDGachaType", id, "get_id")) infos.types[static_cast<std::uint32_t>(id)] = Name(r, row, "get_name");
            typesRead_ = true;
        }
        const auto before = infos.pools.size();
        for (const auto& pool : pools) {
            ResolvePool(r, infos, pool.id);
            for (const auto& pity : pool.pities) ResolveGuarantee(r, infos, pity.id);
        }
        for (const auto& record : records) {
            ResolvePool(r, infos, record.poolId);
            for (const auto& item : record.items) ResolveItem(r, infos, item);
        }
        // The login schedule can arrive after the pool table. Refresh it
        // independently, without a new history request or a fixed event list.
        const auto now = std::chrono::steady_clock::now();
        if (before != infos.pools.size() || now >= nextTimeRead_) {
            nextTimeRead_ = now + std::chrono::minutes(1);
            RefreshTimes(r, infos);
        }
    }
    void Clear() { typesRead_ = false; nextTimeRead_ = {}; }

private:
    static void RefreshTimes(Runtime& r, Infos& infos) {
        try {
            constexpr auto clock = "Azur.Gameplay.Core.Misc.TimeUtility";
            if (!(r.Static<double>(r.Field(clock, "s_serverTimeAtSync", "System.Double", true)) > 0)) return;
            const auto zone = r.Value<int>(r.Invoke(r.Method(clock, "get_TimeZoneId", "System.Int32", {}, true), nullptr));
            if (zone >= -12 && zone <= 14 && infos.zone != zone) {
                infos.zone = zone;
                ++infos.scheduleRevision;
            }
            const auto* lookup = r.Method("Lens.Gameplay.UI.Util.GameUtil", "GetTimelimitById", "System.Boolean",
                {"System.Int32", "System.Double&", "System.Double&"}, true);
            for (auto& [id, pool] : infos.pools) {
                if (pool.timeId <= 0) continue;
                double first{}, last{};
                if (!r.Value<bool>(r.Invoke(lookup, nullptr, {&pool.timeId, &first, &last}))) continue;
                const auto timestamp = [](double value) -> std::uint64_t {
                    if (!(value > 0 && value < 253402214400000.)) return 0;
                    return static_cast<std::uint64_t>(Seconds(static_cast<std::uint64_t>(value)));
                };
                const auto start = timestamp(first), end = timestamp(last);
                if (end && start >= end) continue;
                if (pool.start == start && pool.end == end) continue;
                pool.start = start;
                pool.end = end;
                ++infos.scheduleRevision;
            }
        } catch (...) {} // A client without the schedule can still read history.
    }

    void ResolvePool(Runtime& r, Infos& infos, std::uint32_t id) {
        if (infos.pools.contains(id)) return;
        PoolInfo info;
        if (auto* row = Row(r, "TDGachaTable", "TDGacha", static_cast<std::int32_t>(id), "get_gachaId")) {
            info.name = Name(r, row, "get_gachaName");
            const auto type = Get<std::int32_t>(r, row, "get_gachaType");
            if (type > 0) {
                info.gachaType = static_cast<std::uint32_t>(type);
                // An active pool can introduce a type outside the historical
                // probe range. Verify its own type row before offering sync.
                if (!infos.types.contains(info.gachaType)) {
                    if (auto* data = Row(r, "TDGachaTypeTable", "TDGachaType", type, "get_id"))
                        infos.types[info.gachaType] = Name(r, data, "get_name");
                }
            }
            try { info.timeId = Get<std::int32_t>(r, row, "get_timelimit"); } catch (...) {}
        }
        if (auto* row = Row(r, "TDGachaPoolTable", "TDGachaPool", static_cast<std::int32_t>(id), "get_gachaId")) {
            // Each entry is [item type, item id, count].
            for (const auto* getter : {"get_uP_hero_SSR", "get_uP_soulessence_SSR"})
                for (auto* entry : r.Items(inventory::Call(r, row, getter, "System.Collections.Generic.List<System.Collections.Generic.List<System.Int32>>"), 64)) {
                    const auto values = r.Ints(entry, 8);
                    if (values.size() >= 2) info.up.insert(Key(static_cast<std::uint32_t>(values[0]), static_cast<std::uint32_t>(values[1])));
                }
        }
        infos.pools.emplace(id, std::move(info));
    }
    void ResolveGuarantee(Runtime& r, Infos& infos, std::uint32_t id) {
        if (infos.guarantees.contains(id)) return;
        GuaranteeInfo info;
        if (auto* row = Row(r, "TDGachaGuaranteeTable", "TDGachaGuarantee", static_cast<std::int32_t>(id), "get_guaranteeId")) {
            info.desc = Name(r, row, "get_desc");
            info.count = Get<std::int32_t>(r, row, "get_guaranteeCount");
            info.kind = Get<std::int32_t>(r, row, "get_guaranteeType");
        }
        infos.guarantees.emplace(id, std::move(info));
    }
    void ResolveItem(Runtime& r, Infos& infos, const Item& item) {
        const auto key = Key(item.type, item.id);
        if (infos.items.contains(key)) return;
        ItemInfo info;
        const char* table = item.type == kHero ? "TDHeroTable" : item.type == kSoul ? "TDSoulessenceTable" : nullptr;
        if (table) {
            if (auto* row = Row(r, table, item.type == kHero ? "TDHero" : "TDSoulessence", static_cast<std::int32_t>(item.id), "get_id")) {
                info.name = Name(r, row, "get_name");
                info.rarity = Get<std::int32_t>(r, row, "get_rarity");
            }
        }
        infos.items.emplace(key, std::move(info));
    }
    static std::string Name(Runtime& r, Object* row, const char* getter) {
        auto* text = inventory::Call(r, row, getter, kLangString);
        return text ? inventory::ReadText(r, inventory::Call(r, text, "get_value", "System.String")) : std::string{};
    }
    static Object* Row(Runtime& r, std::string_view table, std::string_view row, std::int32_t id, const char* key) {
        // GetData answers a missing id with an all-zero row, whose key 0 would echo an id of 0.
        if (id <= 0) return nullptr;
        bool errors = false;
        auto* value = r.Invoke(r.Method("Azur.Gameplay.Table." + std::string(table), "GetData",
            "Azur.Gameplay.Table." + std::string(row), {"System.Int32", "System.Boolean"}, true), nullptr, {&id, &errors});
        return value && Get<std::int32_t>(r, value, key) == id ? value : nullptr;
    }
    bool typesRead_{};
    std::chrono::steady_clock::time_point nextTimeRead_{};
};
} // namespace gachatracker::game
