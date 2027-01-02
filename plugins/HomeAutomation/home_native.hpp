#pragma once

// Native home requests and snapshots from CarolBcsi/Kibo world.cpp
// BindHomeMetadata, Farm, Ranch, Collect and Snapshot, AGPL-3.0-only
#include "cabbird/plugin_support/native_runtime.hpp"
#include "action_pacing.hpp"
#include "harvest_voice_mute.hpp"
#include "reward_mute.hpp"
#include "cabbird/plugin_support/home_names.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace cabbird::plugins::home {
using native::Object;
using native::Runtime;

struct SellEntry {
    int id{}, itemId{}, num{}, change{}, price{};
    std::string name, quality;
};
struct SeedOption {
    int itemId{}, count{};
    std::string name;
};
struct SimpleSeedCrop {
    int cropId{}, starsMask{0x1F};
};
struct Settings {
    bool simpleSeedWarehouse{};
    int simpleSeedStarOrder{};
    std::vector<SimpleSeedCrop> simpleSeedCrops;
    bool water{}, harvest{}, replant{}, ranch{}, collect{};
    bool autoSell{};                  // independent opt-in: never changes existing home actions
    int sellChange{};                 // minimum final price-change percentage
    std::vector<int> sellGoods;       // explicitly selected exchange item ids
    std::vector<int> replantSeeds;    // seed item ids chosen for fixed replanting; empty = old automatic choice
    std::vector<int> replantCounts;   // parallel to replantSeeds: how many times to replant with each seed (total)
    bool Active() const { return water || harvest || replant || ranch || collect || simpleSeedWarehouse; }
};
inline std::int64_t RemainingUnits(const std::map<int, int>& targets) {
    std::int64_t total{};
    for (const auto& [id, units] : targets) total += units;
    return total;
}

// Finish requests have no callback here. Publish inventory changes when the completed queue drains.
template<class Site>
inline void ObserveCollections(const std::vector<Site>& sites, std::map<std::uint32_t, int>& pending,
                               std::atomic<std::uint64_t>& version) {
    for (const auto& site : sites) {
        const auto it = pending.find(site.guid);
        if (it != pending.end() && site.done < it->second) {
            ++version;
            pending.erase(it);
        }
    }
}

struct Reading {
    unsigned materialEvents{};
    bool planted{};
    struct Production {
        std::string name;
        std::uint64_t amount{}, total{}, finish{};
        bool claimable{};
    };
    bool valid{}, failed{};
    bool claimed{};  // something whose reward window may open was requested in this tick
    bool deferred{};  // a voice-sensitive manual request was withheld or interrupted; resume it next tick
    std::string notice;  // a warning for the log, given once
    std::array<std::uint64_t, 4> crops{};
    std::uint64_t nextCrop{}, ranchDrops{}, eggs{};
    std::vector<Production> production;
};

constexpr auto World = "Lens.Gameplay.Modules.Azur.AzurWorld";
constexpr auto HomeStore = "Lens.Gameplay.UI.Home.HomeStore";
constexpr auto Build = "Lens.Gameplay.UI.Home.HomeBuildData";
constexpr auto Crop = "Lens.Gameplay.UI.Home.HomeBuildCropData";
constexpr auto Ranch = "Lens.Gameplay.UI.Home.HomeRanchData";

// Only native deadlines and the account identity survive a Game callback
struct State {
    std::uint32_t owner{};
    std::map<std::uint32_t, std::uint64_t> water, harvest, plant, ranch, collected;
    std::map<std::tuple<std::uint32_t, std::uint32_t, bool>, std::uint64_t> drops;
    std::uint64_t buildings{}, collect{}, inventory{};
    bool loudCollect{};  // the quiet collection failed on this client: the game's own "collect all" is used
    bool manualCollectOpen{};  // a manual batch sent requests, then stopped; its continuation must not resend them
    bool manualCenterSent{};  // the current manual batch already requested the home-center rewards
    std::set<std::uint32_t> manualSent;  // building requests already sent by the open manual batch
    std::uint8_t collectRetryFailures{};  // one per-building retry, then use the game's own "collect all"
    home_pacing::WaveTimer harvestWave, ranchWave;
    std::vector<int> replantPlanSeeds, replantPlanCounts;  // plan the used counts belong to
    std::map<int, int> replantUsed;  // fixed replant uses per seed item id

    void Clear() { *this = {}; }
};

enum class VoiceUse { Loud, Muted, Deferred };

inline Object* Static(Runtime& r, const char* owner, const char* method, const char* result) {
    return r.Invoke(r.Method(owner, method, result, {}, true));
}
inline Object* Call(Runtime& r, Object* object, const char* method, const char* result,
                    std::initializer_list<std::string_view> parameters = {},
                    std::initializer_list<void*> args = {}) {
    native::Require(object != nullptr, std::string(method) + " receiver is unavailable");
    return r.Invoke(r.Method(r.Api().v1.il2cpp_object_get_class(object), method, result, parameters), object, args);
}
inline bool Predicate(Runtime& r, Object* object, const char* method) {
    return r.Value<bool>(Call(r, object, method, "System.Boolean"));
}
template<class K> bool Due(const std::map<K, std::uint64_t>& timers, const K& key, std::uint64_t now) {
    const auto it = timers.find(key);
    return it == timers.end() || now >= it->second;
}
inline std::uint32_t Owner(Runtime& r) {
    auto* player = Static(r, World, "get_playerMgr", "Azur.Gameplay.PlayerModule.PlayerManager");
    return player ? r.Value<std::uint32_t>(Call(r, player, "get_myPlayerId", "System.UInt32")) : 0;
}
inline std::uint32_t SeedConfig(Runtime& r, std::int32_t item) {
    if (item <= 0) return 0;
    auto* config = r.Invoke(r.Method("Azur.Gameplay.Table.TDHomeSeedsTable", "GetConfigByItemId",
        "Azur.Gameplay.Table.TDHomeSeeds", {"System.Int32"}, true), nullptr, {&item});
    if (!config) return 0;
    const auto id = r.Value<std::int32_t>(Call(r, config, "get_id", "System.Int32"));
    return id > 0 ? static_cast<std::uint32_t>(id) : 0;
}
inline std::uint32_t InventorySeed(Runtime& r) {
    auto* bag = Static(r, World, "get_BagMgr", "Azur.Gameplay.PlayerModule.BagManager");
    native::Require(bag != nullptr, "Inventory is not active");
    auto* dictionary = Call(r, bag, "getAllItem",
        "System.Collections.Generic.Dictionary<System.Int32,Azur.Gameplay.PlayerModule.BagManager.BagItemData>");
    const auto* seed = r.Method("Azur.Gameplay.Table.TDHomeSeedsTable", "IsSeed", "System.Boolean", {"System.Int32"}, true);
    std::int32_t best{}, amount{};
    for (auto* key : r.Keys(dictionary, 4096)) {
        auto id = r.Value<std::int32_t>(key);
        if (id <= 0 || !r.Value<bool>(r.Invoke(seed, nullptr, {&id}))) continue;
        const auto count = r.Value<std::int32_t>(Call(r, bag, "getItemNumByItemId", "System.Int32", {"System.Int32"}, {&id}));
        if (count > amount) { best = id; amount = count; }
    }
    return static_cast<std::uint32_t>(best);
}
inline std::string SeedItemName(Runtime& r, std::int32_t item) {
    if (const auto* name = home_names::Shared().Find(home_names::Item, item)) return *name;
    try {
        bool errors{};
        auto* row = r.Invoke(r.Method("Azur.Gameplay.Table.TDCommonItemTable", "GetData",
            "Azur.Gameplay.Table.TDCommonItem", {"System.Int32", "System.Boolean"}, true),
            nullptr, {&item, &errors});
        if (row) {
            auto* name = Call(r, row, "get_name", "Lens.Gameplay.Modules.BigWorld.Config.LangString");
            auto value = r.View().ReadString(Call(r, name, "get_value", "System.String"));
            if (value && !value->empty()) return *value;
        }
    } catch (...) {}
    return "Seed #" + std::to_string(item);
}
inline std::vector<SeedOption> ListSeeds(Runtime& r, const std::vector<int>& selected) {
    std::vector<SeedOption> result;
    std::map<std::int32_t, int> counts;
    {
        auto* bag = Static(r, World, "get_BagMgr", "Azur.Gameplay.PlayerModule.BagManager");
        native::Require(bag != nullptr, "Inventory is not active");
        auto* dictionary = Call(r, bag, "getAllItem",
            "System.Collections.Generic.Dictionary<System.Int32,Azur.Gameplay.PlayerModule.BagManager.BagItemData>");
        native::Require(dictionary != nullptr, "Inventory items are unavailable");
        const auto* seed = r.Method("Azur.Gameplay.Table.TDHomeSeedsTable", "IsSeed", "System.Boolean", {"System.Int32"}, true);
        for (auto* key : r.Keys(dictionary, 4096)) {
            auto id = r.Value<std::int32_t>(key);
            if (id <= 0 || !r.Value<bool>(r.Invoke(seed, nullptr, {&id}))) continue;
            const auto count = r.Value<std::int32_t>(Call(r, bag, "getItemNumByItemId", "System.Int32", {"System.Int32"}, {&id}));
            if (count > 0) counts[id] = count;
        }
    }
    for (const auto id : selected) if (id > 0 && !counts.count(id)) counts[id] = 0;
    for (const auto& [id, count] : counts)
        result.push_back({id, count, SeedItemName(r, id)});
    return result;
}
// Seed config id for the most abundant chosen seed that is actually in the bag.
inline std::uint32_t ChosenSeed(Runtime& r, const std::vector<int>& wanted) {
    if (wanted.empty()) return 0;
    auto* bag = Static(r, World, "get_BagMgr", "Azur.Gameplay.PlayerModule.BagManager");
    native::Require(bag != nullptr, "Inventory is not active");
    const auto* seed = r.Method("Azur.Gameplay.Table.TDHomeSeedsTable", "IsSeed", "System.Boolean", {"System.Int32"}, true);
    std::int32_t best{}, bestCount{};
    for (auto id : wanted) {
        if (id <= 0 || !r.Value<bool>(r.Invoke(seed, nullptr, {&id}))) continue;
        const auto count = r.Value<std::int32_t>(Call(r, bag, "getItemNumByItemId", "System.Int32", {"System.Int32"}, {&id}));
        if (count <= bestCount) continue;
        const auto config = SeedConfig(r, id);
        if (!config) continue;
        best = static_cast<std::int32_t>(config);
        bestCount = count;
    }
    return static_cast<std::uint32_t>(best);
}
// The game's seed warehouse (seed box of the farming cabin): its 12 cells are filled in order,
// read left to right and top to bottom (6 cells in each of two rows). The stored building data
// holds only the filled cells, so the list order is the cell order.
constexpr int kSeedWarehouseSlots = 12;
struct WarehouseSlot {
    int item{}, config{}, crop{}, star{}, count{};
    std::string name;
    std::uint64_t guid{};
};
// ProtoBuf CommonItem keeps itemId / itemNum / guid as nullable ints, so read them through
// reflection (a boxed Nullable cannot be read as a plain scalar field).
inline std::string ReflectiveFieldText(Runtime& r, Object* object, const char* field) {
    if (!object) return {};
    try {
        auto* cls = r.Api().v1.il2cpp_object_get_class(object);
        if (!cls) return {};
        auto* type = r.SystemType(cls);
        auto flags = r.Enum("System.Reflection.BindingFlags", "Instance") |
            r.Enum("System.Reflection.BindingFlags", "Public") |
            r.Enum("System.Reflection.BindingFlags", "NonPublic");
        auto* name = r.String(field);
        auto* info = r.Invoke(r.Method("System.Type", "GetField", "System.Reflection.FieldInfo",
            {"System.String", "System.Reflection.BindingFlags"}), type, {name, &flags});
        auto* boxed = info ? r.Invoke(r.Method("System.Reflection.FieldInfo", "GetValue", "System.Object",
            {"System.Object"}), info, {object}) : nullptr;
        auto* text = boxed ? r.Invoke(r.Method("System.Object", "ToString", "System.String"), boxed) : nullptr;
        if (const auto value = r.View().ReadString(text)) return *value;
    } catch (...) {}
    return {};
}
inline int ReflectiveFieldInt(Runtime& r, Object* object, const char* field) {
    const auto text = ReflectiveFieldText(r, object, field);
    try { return std::stoi(text); } catch (...) { return 0; }
}
inline std::uint64_t ReflectiveFieldULL(Runtime& r, Object* object, const char* field) {
    const auto text = ReflectiveFieldText(r, object, field);
    try { return std::stoull(text); } catch (...) { return 0; }
}
// The farming cabin building holding the seed warehouse (its auto data carries the seed list).
inline Object* SeedWarehouseAutoData(Runtime& r) {
    auto* store = r.Invoke(r.Method(HomeStore, "GetStore", HomeStore, {}, true));
    if (!store) return nullptr;
    auto* builds = r.Invoke(r.Method(HomeStore, "GetBuildDatas",
        "System.Collections.Generic.Dictionary<System.UInt32,Lens.Gameplay.UI.Home.HomeBuildData>"), store);
    for (auto* build : r.Items(builds, 4096)) {
        if (!build) continue;
        auto* autoData = r.Read<Object*>(build, "auto", "@ref");
        if (!autoData) continue;
        if (!r.Read<Object*>(autoData, "seeds", "@ref")) continue;
        return autoData;
    }
    return nullptr;
}
// TDHomeSeeds row of a seed item (one item id per crop and star): its config id, crop, star and name.
struct SeedInfo {
    int item{}, config{}, crop{}, star{};
    std::string name;
};
inline SeedInfo DescribeSeed(Runtime& r, int item, bool* tableReachable = nullptr) {
    SeedInfo info;
    info.item = item;
    info.name = "#" + std::to_string(item);
    try {
        std::int32_t seedItem = item;
        auto* config = r.Invoke(r.Method("Azur.Gameplay.Table.TDHomeSeedsTable", "GetConfigByItemId",
            "Azur.Gameplay.Table.TDHomeSeeds", {"System.Int32"}, true), nullptr, {&seedItem});
        if (tableReachable) *tableReachable = !config;  // A failed row read must remain retryable.
        if (config) {
            const auto read = [&](const char* getter) {
                return r.Value<std::int32_t>(r.Invoke(r.Method("Azur.Gameplay.Table.TDHomeSeeds", getter, "System.Int32"), config));
            };
            info.config = read("get_id");
            info.crop = read("get_cropID");
            info.star = read("get_cropStar");
            if (tableReachable) *tableReachable = true;
            auto* name = r.Invoke(r.Method("Azur.Gameplay.Table.TDHomeSeeds", "get_cropName",
                "Lens.Gameplay.Modules.BigWorld.Config.LangString"), config);
            auto* value = name ? r.Invoke(r.Method("Lens.Gameplay.Modules.BigWorld.Config.LangString", "get_value", "System.String"), name) : nullptr;
            if (const auto text = r.View().ReadString(value)) info.name = *text;
        }
    } catch (...) {}
    return info;
}
// Reads the game's 12-cell seed warehouse. Returns nullopt when the game data could not be
// read, so callers never mistake a failed read for an empty warehouse.
inline std::optional<std::vector<WarehouseSlot>> SeedWarehouse(Runtime& r) noexcept {
    try {
        auto* autoData = SeedWarehouseAutoData(r);
        if (!autoData) return std::nullopt;
        auto* seeds = r.Read<Object*>(autoData, "seeds", "@ref");
        if (!seeds) return std::nullopt;
        std::vector<WarehouseSlot> result;
        std::set<std::uint64_t> guids;
        for (auto* cell : r.Items(seeds, kSeedWarehouseSlots)) {
            if (!cell) return std::nullopt;
            const auto item = ReflectiveFieldInt(r, cell, "itemId");
            const auto count = ReflectiveFieldInt(r, cell, "itemNum");
            const auto guid = ReflectiveFieldULL(r, cell, "guid");
            // A partial stack must not look like a vacancy or confirm a pending removal.
            if (item <= 0 || count <= 0 || !guid || !guids.insert(guid).second) return std::nullopt;
            auto info = DescribeSeed(r, item);
            // Fall back to the item name table when the crop name lookup fails (shows #id otherwise).
            if (info.name.empty() || info.name[0] == '#') info.name = SeedItemName(r, static_cast<std::int32_t>(item));
            result.push_back({item, info.config, info.crop, info.star, count, std::move(info.name), guid});
        }
        return result;
    } catch (...) {
        return std::nullopt;
    }
}
struct SeedStock {
    SeedInfo seed;
    int bag{}, stored{};
};
using SeedCatalog = std::map<int, std::map<int, SeedStock>>;  // crop -> star -> stock

inline SeedCatalog SeedStocks(Runtime& r, std::map<int, SeedInfo>& known, const std::vector<int>& catalog,
                              const std::vector<SeedOption>& bag, const std::vector<WarehouseSlot>& cells) {
    const auto include = [&](int id, bool owned = false) {
        if (const auto it = known.find(id); it != known.end()) {
            if (!owned || it->second.config > 0) return;
            known.erase(it);  // A live stack supersedes a negative lookup made during login.
        }
        bool reachable{};
        auto seed = DescribeSeed(r, id, &reachable);
        if (seed.config <= 0 || seed.crop <= 0 || seed.star < 0 || seed.star > 5) {
            // Only negative-cache when the seed table itself was reachable; transient failures retry later.
            if (reachable && !owned) known.emplace(id, SeedInfo{id, 0, 0, 0, {}});
            return;
        }
        if (seed.star == 0) seed.star = 1;  // ungraded crops have one selectable slot
        if (const auto* name = home_names::Shared().Find(home_names::Item, seed.crop)) seed.name = *name;
        known.emplace(id, std::move(seed));
    };
    for (int id : catalog) include(id);
    for (const auto& entry : bag) if (entry.count > 0) include(entry.itemId, true);
    for (const auto& cell : cells) include(cell.item, true);
    std::map<int, int> counts, stored;
    for (const auto& entry : bag) counts[entry.itemId] = entry.count;
    for (const auto& cell : cells) stored[cell.item] += cell.count;
    SeedCatalog result;
    for (const auto& [item, seed] : known)
        if (seed.config > 0) result[seed.crop][seed.star] = {seed, counts[item], stored[item]};
    return result;
}

struct SeedPlan {
    std::vector<std::pair<int, std::uint64_t>> removals;
    std::vector<int> additions;
    std::set<int> duplicateKeep;  // items whose duplicate tail is being removed while keeping their first stack
};

inline SeedPlan PlanSeeds(const Settings& settings, const SeedCatalog& catalog,
                          const std::vector<WarehouseSlot>& cells, bool allowClear) {
    if (cells.size() > kSeedWarehouseSlots) return {};
    struct SelectedSeed {
        int item{}, crop{}, star{}, bag{};
    };
    const bool highFirst = settings.simpleSeedStarOrder == 0;
    const auto betterStar = [highFirst](int a, int b) { return highFirst ? (a > b) : (a < b); };
    std::map<int, SelectedSeed> selected;
    bool anyStock{};
    for (const auto& [crop, stars] : catalog) {
        const auto it = std::find_if(settings.simpleSeedCrops.begin(), settings.simpleSeedCrops.end(),
                                     [crop](const auto& choice) { return choice.cropId == crop; });
        if (it == settings.simpleSeedCrops.end()) continue;
        for (const auto& [star, stock] : stars) {
            if (star < 1 || star > 5 || !(it->starsMask & (1 << (star - 1)))) continue;
            selected[stock.seed.item] = {stock.seed.item, crop, star, stock.bag};
            if (stock.bag > 0 || stock.stored > 0) anyStock = true;
        }
    }
    SeedPlan plan;
    if (!anyStock) return plan;

    std::set<int> seenSelected;
    std::vector<std::size_t> removeIdx, surviving;
    for (std::size_t i = 0; i < cells.size(); ++i) {
        const int item = cells[i].item;
        const bool chosen = selected.contains(item);
        const bool first = chosen && seenSelected.insert(item).second;
        if (allowClear && (!chosen || !first)) {
            removeIdx.push_back(i);
            if (chosen && !first) plan.duplicateKeep.insert(item);
        } else {
            surviving.push_back(i);
        }
    }

    // In-place merges for surviving selected stacks with bag stock or returned duplicate stacks.
    std::set<int> mergeItems;
    for (const std::size_t idx : surviving) {
        const int item = cells[idx].item;
        const auto it = selected.find(item);
        if (it != selected.end() && (it->second.bag > 0 || plan.duplicateKeep.contains(item)))
            mergeItems.insert(item);
    }

    // New selected seeds in the bag that are not currently in the warehouse, prioritized by star.
    std::vector<SelectedSeed> candidates;
    for (const auto& [item, info] : selected)
        if (info.bag > 0 && !seenSelected.contains(item)) candidates.push_back(info);
    std::sort(candidates.begin(), candidates.end(), [&](const SelectedSeed& a, const SelectedSeed& b) {
        if (a.star != b.star) return betterStar(a.star, b.star);
        if (a.crop != b.crop) return a.crop < b.crop;
        return a.item < b.item;
    });

    const auto cellStar = [&](std::size_t idx) {
        if (cells[idx].star > 0) return cells[idx].star;
        const auto it = selected.find(cells[idx].item);
        return it != selected.end() ? it->second.star : 1;
    };

    int freeSlots = std::max(0, kSeedWarehouseSlots - static_cast<int>(surviving.size()));
    for (const auto& cand : candidates) {
        if (freeSlots > 0) {
            plan.additions.push_back(cand.item);
            --freeSlots;
            continue;
        }
        if (!allowClear) continue;
        // Warehouse is full: evict the lowest-priority cell strictly worse than cand.star.
        // On ties (e.g. all slots are 1-star), pick the back-most non-first slot (largest index > 0).
        std::optional<std::size_t> bestPos;
        int bestStar{};
        for (std::size_t pos = 0; pos < surviving.size(); ++pos) {
            const std::size_t idx = surviving[pos];
            const int star = cellStar(idx);
            if (!betterStar(cand.star, star)) continue;
            if (!bestPos || betterStar(bestStar, star) || (star == bestStar && idx > surviving[*bestPos])) {
                bestPos = pos;
                bestStar = star;
            }
        }
        if (!bestPos) continue;
        const std::size_t victimIdx = surviving[*bestPos];
        surviving.erase(surviving.begin() + static_cast<std::ptrdiff_t>(*bestPos));
        mergeItems.erase(cells[victimIdx].item);
        plan.duplicateKeep.erase(cells[victimIdx].item);
        removeIdx.push_back(victimIdx);
        plan.additions.push_back(cand.item);
    }

    // Remove back-to-front so non-first slots are retired before slot 0.
    std::sort(removeIdx.begin(), removeIdx.end(), std::greater<std::size_t>{});
    for (const std::size_t idx : removeIdx) plan.removals.emplace_back(cells[idx].item, cells[idx].guid);
    for (const std::size_t idx : surviving) {
        const int item = cells[idx].item;
        if (mergeItems.erase(item)) plan.additions.push_back(item);
    }
    return plan;
}

struct CabinLogEntry {
    enum class CabinSkipReason { Missing, Full, Rejected };
    SeedInfo seed;
    int actual{}, configured{};
    CabinSkipReason reason{CabinSkipReason::Missing};
};
inline Object* SeedBagEntry(Runtime& r, std::int32_t id) {
    auto* bag = Static(r, World, "get_BagMgr", "Azur.Gameplay.PlayerModule.BagManager");
    native::Require(bag != nullptr, "Inventory is not active");
    auto* dictionary = Call(r, bag, "getAllItem",
        "System.Collections.Generic.Dictionary<System.Int32,Azur.Gameplay.PlayerModule.BagManager.BagItemData>");
    native::Require(dictionary != nullptr, "Inventory items are unavailable");
    const auto present = r.Value<bool>(Call(r, dictionary, "ContainsKey", "System.Boolean",
        {"System.Int32"}, {&id}));
    if (!present) return nullptr;
    auto* entry = Call(r, dictionary, "get_Item", "Azur.Gameplay.PlayerModule.BagManager.BagItemData",
        {"System.Int32"}, {&id});
    native::Require(entry != nullptr, "Inventory stack is unavailable");
    return entry;
}
inline bool SeedBagDecreased(Runtime& r, int item, int before) noexcept {
    try {
        auto* entry = SeedBagEntry(r, item);
        return !entry || r.Read<std::int32_t>(entry, "itemNum", "System.Int32") < before;
    } catch (...) { return false; }  // Retry unreadable inventory until the confirmation deadline.
}
// Returns the amount sent, or 0 when the seed is absent from the bag.
inline int AddSeedWarehouseOne(Runtime& r, int item, int wanted, std::uint64_t warehouseGuid, int& bagCount) {
    auto* entry = SeedBagEntry(r, item);
    if (!entry) return 0;
    bagCount = r.Read<std::int32_t>(entry, "itemNum", "System.Int32");
    if (bagCount <= 0) return 0;
    const int amount = wanted > 0 ? std::min(wanted, bagCount) : bagCount;
    if (amount <= 0) return 0;
    auto* autoData = SeedWarehouseAutoData(r);
    native::Require(autoData != nullptr, "Seed warehouse is unavailable");
    auto op = r.Enum("Protocal.Cs.HomeOperateAutoWorkType", "HoawtAdd");
    const auto* method = r.Method("Lens.Gameplay.UI.Home.HomeBuildAutoData", "Req_OperateSeed", "System.Void",
        {"Protocal.Cs.HomeOperateAutoWorkType", "System.UInt32", "System.UInt32", "System.UInt64",
         "Azur.Gameplay.Core.Net.OnNetMsgCallback"});
    std::uint32_t itemArg = static_cast<std::uint32_t>(item);
    std::uint32_t numArg = static_cast<std::uint32_t>(amount);
    // Only a new cell takes the bag GUID. Merges always address the stack from this tick's snapshot.
    auto guidArg = warehouseGuid ? warehouseGuid : r.Read<std::uint64_t>(entry, "guid", "System.UInt64");
    r.Invoke(method, autoData, {&op, &itemArg, &numArg, &guidArg, nullptr});
    return amount;
}
// Send exactly the stack observed in this Game callback, including for a manual full clear.
inline void RemoveSeedWarehouseCell(Runtime& r, const WarehouseSlot& cell) {
    auto* autoData = SeedWarehouseAutoData(r);
    native::Require(autoData && cell.guid, "Seed warehouse stack is unavailable");
    auto itemArg = static_cast<std::uint32_t>(cell.item);
    auto numArg = static_cast<std::uint32_t>(cell.count);
    auto guidArg = cell.guid;
    auto op = r.Enum("Protocal.Cs.HomeOperateAutoWorkType", "HoawtDel");
    const auto* method = r.Method("Lens.Gameplay.UI.Home.HomeBuildAutoData", "Req_OperateSeed", "System.Void",
        {"Protocal.Cs.HomeOperateAutoWorkType", "System.UInt32", "System.UInt32", "System.UInt64",
         "Azur.Gameplay.Core.Net.OnNetMsgCallback"});
    r.Invoke(method, autoData, {&op, &itemArg, &numArg, &guidArg, nullptr});
}
inline Object* Manager(Runtime& r) {
    return Static(r, World, "get_HomeMgr", "Lens.Gameplay.Home.HomeManager");
}
inline void PlantInventory(Runtime& r, std::uint32_t item) {
    native::Require(item != 0, "No inventory seed is available for planting");
    Call(r, Manager(r), "FastPlantForGm", "System.Void", {"System.UInt32"}, {&item});
}
inline std::uint32_t SelectedSeed(Runtime& r, Object* store, State& state,
                                  std::uint64_t now, bool& planted) {
    if (auto* manager = Manager(r)) {
        auto* interact = Call(r, manager, "get_InteractModule", "Lens.Gameplay.Home.HomeModule_Interact");
        if (interact) {
            const auto selected = r.Value<std::uint32_t>(Call(r, interact, "get_selectSeedItemId", "System.UInt32"));
            if (selected) return SeedConfig(r, static_cast<std::int32_t>(selected));
        }
    }
    if (now >= state.inventory) {
        state.inventory = now + 2500;
        const auto seed = InventorySeed(r);
        if (seed) {
            if (Manager(r)) { PlantInventory(r, seed); planted = true; return 0; }
            return SeedConfig(r, static_cast<std::int32_t>(seed));
        }
    }
    auto kind = r.Enum("Protocal.Cs.HomeShortcutBarType", "HsbtCrop");
    auto* belt = Call(r, store, "GetBeltItems", "System.Int32[]", {"Protocal.Cs.HomeShortcutBarType"}, {&kind});
    const auto items = r.Items(belt, 64);
    for (auto* value : items) {
        const auto item = r.Value<std::int32_t>(value);
        if (item > 0) return SeedConfig(r, item);
    }
    return 0;
}
inline std::string BuildingName(Runtime& r, Object* build, std::uint32_t id) {
    try {
        auto* config = Call(r, build, "GetBuildConfig", "Azur.Gameplay.Table.TDHomeBuilding");
        auto* name = Call(r, config, "get_name", "Lens.Gameplay.Modules.BigWorld.Config.LangString");
        const auto value = r.View().ReadString(Call(r, name, "get_value", "System.String"));
        if (value && !value->empty()) return *value;
    } catch (const std::exception&) {}
    return std::to_string(id);
}

// Collection buildings, with independent control of reward windows and hero voice.
template<class Claim, class Authorize>
bool CollectAwaitingReplies(Runtime& r, Object* module, State& state, std::uint64_t now, bool force,
                            bool showRewards, const Claim& claim, const Authorize& authorize,
                            bool& deferred, unsigned& sent) {
    for (auto* key : r.Keys(Call(r, module, "GetAllCollection",
             "System.Collections.Generic.Dictionary<System.UInt32,Lens.Gameplay.UI.Home.HomeCollectBuildData>"), 256)) {
        auto guid = r.Value<std::uint32_t>(key);
        if (force && state.manualSent.count(guid)) continue;
        if (sent >= 8) {
            if (force) deferred = true;  // continue the rest of the manual batch on the next tick
            break;
        }
        if (!force && !Due(state.collected, guid, now)) continue;
        if (!r.Value<bool>(Call(r, module, "IsCanCollectCommonItemReward", "System.Boolean", {"System.UInt32"}, {&guid}))) continue;
        // Near the limit of a currency the game asks first, in a window of its own. That one stays with the player.
        if (r.Value<std::int32_t>(Call(r, module, "CheckCollectCurrencyExceedState",
                "Lens.Gameplay.UI.Home.ECurrencyExceedState", {"System.UInt32"}, {&guid}),
                "Lens.Gameplay.UI.Home.ECurrencyExceedState") != 0) continue;
        const auto voice = authorize();
        if (voice == VoiceUse::Deferred) {
            deferred = true;
            break;
        }
        state.collected[guid] = now + 60000;
        claim();
        if (voice == VoiceUse::Muted) {
            // DoReqCollect without a callback bypasses the automatic hero voice but keeps the reply.
            Call(r, module, "DoReqCollect", "System.Void",
                {"System.UInt32", "Azur.Gameplay.Core.Net.OnNetMsgCallback", "System.Boolean"}, {&guid, nullptr, &showRewards});
        } else {
            // With voice enabled keep the game's original callback and reward-window switch.
            Call(r, module, "ReqCollectTarget", "System.Void",
                {"System.UInt32", "Azur.Gameplay.Core.Net.OnNetMsgCallback", "System.Boolean"}, {&guid, nullptr, &showRewards});
        }
        if (force) state.manualSent.insert(guid);
        ++sent;
    }
    return sent != 0;
}

inline bool IsNxNSubPlot(Runtime& r, Object* crop, std::uint32_t buildGuid) noexcept {
    try {
        auto* nxn = r.Ref(crop, "homeBuildCropNxNData", "Lens.Gameplay.UI.Home.HomeBuildCropNxNData");
        if (!nxn) return false;
        const auto mainGuid = r.Read<std::uint32_t>(nxn, "mainBuildGuid", "System.UInt32");
        return mainGuid != 0 && mainGuid != buildGuid;
    } catch (...) { return false; }
}

template<class VoiceAllowed>
inline Reading TickBody(Runtime& r, State& state, Settings settings, std::uint64_t now,
                        bool farm, bool force, bool inventory, bool inspect, bool muteRewards,
                        const VoiceAllowed& voiceAllowed, Reading& result, bool& manualNeedsUser) {
    // A restored manual batch continues after the prefix it already sent. A new click starts
    // afresh and may still bypass the usual collection cooldowns. Open it before any game read
    // can throw: the outer Tick keeps it resumable if this tick does not finish.
    const bool resumeCollect = force && state.manualCollectOpen;
    if (force) {
        if (!resumeCollect) {
            state.manualCenterSent = false;
            state.manualSent.clear();
            state.collectRetryFailures = 0;
        }
        state.manualCollectOpen = true;
    }
    if (r.Value<bool>(Static(r, "Azur.Gameplay.Flows.GameFlow", "get_inLoading", "System.Boolean"))) {
        result.deferred = force;
        return result;
    }
    const auto owner = Owner(r);
    if (!owner) {
        result.deferred = force;
        return result;
    }
    auto* store = Static(r, HomeStore, "GetStore", HomeStore);
    if (!store) {
        result.deferred = force;
        return result;
    }
    if (state.owner != owner) { state.Clear(); state.owner = owner; }
    if (force) state.manualCollectOpen = true;
    // Only a recorded request makes this a continuation. An interrupted tick may have opened
    // the batch before sending anything, and must still be able to use the fallback path.
    bool manualPrefix = resumeCollect && (state.manualCenterSent || !state.manualSent.empty());
    const bool autoRanch = settings.ranch;
    // Stagger only the first automatic ranch wave. A manual collect bypasses it below.
    if (autoRanch && !force && !state.ranchWave.Scheduled()) {
        state.ranchWave.Defer(now, home_pacing::kAutoRanchInitialDelayMs);
    }
    if (farm) settings.water = settings.harvest = settings.replant = true;
    if (force) settings.ranch = true;
    auto* buildsObject = Call(r, store, "GetBuildDatas", "System.Collections.Generic.Dictionary<System.UInt32,Lens.Gameplay.UI.Home.HomeBuildData>");
    if (!buildsObject) {
        result.deferred = force;
        return result;
    }
    const auto builds = r.Items(buildsObject, 4096);
    result.valid = true;
    // Capture before checking the preference: opting out closes this lease, so an authorization
    // obtained before a concurrent toggle cannot open a voice window afterwards.
    const auto voice = voiceAllowed();
    bool voiceDeferred{};
    const auto authorize = [&]() noexcept -> VoiceUse {
        if (voice.policy == VoiceMuteWindow::Policy::Off) return VoiceUse::Loud;
        if (voice.policy != VoiceMuteWindow::Policy::Ready || !VoiceMuteWindow::Claim(voice.token)) {
            return VoiceUse::Deferred;
        }
        return VoiceUse::Muted;
    };
    // Before the request: the windows stay closed even if this tick fails after sending it.
    // Reward popups and hero voices have independent leases.
    const auto claimRewards = [&]() {
        result.claimed = true;
        if (muteRewards) MuteWindow::Claim();
    };
    const auto deferVoice = [&]() noexcept {
        voiceDeferred = true;
        result.deferred = true;
        if (force && manualPrefix) state.manualCollectOpen = true;
    };
    const bool harvestWaveOpen = settings.harvest && state.harvestWave.Due(now, farm);
    std::uint32_t seed{};
    bool seedLoaded{}, inventoryPlanted{};
    if (inventory) {
        PlantInventory(r, InventorySeed(r));
        seedLoaded = inventoryPlanted = result.planted = true;
    }
    // Fixed replant with quantities: the used counters reset when the configured plan changes.
    if (state.replantPlanSeeds != settings.replantSeeds || state.replantPlanCounts != settings.replantCounts) {
        state.replantPlanSeeds = settings.replantSeeds;
        state.replantPlanCounts = settings.replantCounts;
        state.replantUsed.clear();
    }
    const bool quotaReplant = !settings.simpleSeedWarehouse &&
        settings.replantSeeds.size() == settings.replantCounts.size() &&
        std::any_of(settings.replantCounts.begin(), settings.replantCounts.end(), [](int count) { return count > 0; });
    unsigned harvestSent{}, careSent{};
    const unsigned careLimit = farm ? home_pacing::kAutoHarvestWave : 2u;
    bool harvestOverflow{};
    std::set<std::uint32_t> seenPlots;
    for (auto* build : builds) {
        if (!build) continue;
        auto* crop = r.Ref(build, "crop", Crop);
        if (!crop) continue;
        const auto id = r.Read<std::uint32_t>(build, "guid", "System.UInt32");
        if (IsNxNSubPlot(r, crop, id)) continue;
        const auto current = r.Value<std::int32_t>(Call(r, crop, "GetStateInt", "System.Int32"));
        native::Require(current >= 0 && current <= 4, "Crop state is unavailable");
        const bool thirsty = current >= 1 && current <= 3 && Predicate(r, crop, "GetIsNeedWater");
        if (!current) ++result.crops[3];
        else if (current == 4) ++result.crops[2];
        else {
            ++result.crops[0];
            if (thirsty) ++result.crops[1];
            const auto finish = r.Read<std::uint32_t>(crop, "finishTime", "System.UInt32");
            if (finish && (!result.nextCrop || finish < result.nextCrop)) result.nextCrop = finish;
        }
        seenPlots.insert(id);
        bool quiet = false;
        if (current != 4 && state.harvest.erase(id)) ++result.materialEvents;
        if (settings.harvest && harvestWaveOpen && current == 4 && Due(state.harvest, id, now)) {
            if (voiceDeferred) { deferVoice(); continue; }
            if (harvestSent >= home_pacing::kAutoHarvestWave) { harvestOverflow = true; continue; }
            const auto voiceUse = authorize();
            if (voiceUse == VoiceUse::Deferred) { deferVoice(); continue; }
            state.harvest[id] = now + 5000;
            claimRewards();
            Call(r, crop, "Req_Harvest", "System.Void", {"Azur.Gameplay.Core.Net.OnNetMsgCallback", "System.Boolean"}, {nullptr, &quiet}); ++harvestSent;
        } else if (settings.water && thirsty && Due(state.water, id, now)) {
            if (careSent >= careLimit) continue;
            state.water[id] = now + 5000;
            Call(r, crop, "Req_Water", "System.Void", {"System.Boolean"}, {&quiet}); ++careSent;
        } else if (settings.replant && current == 0 && Due(state.plant, id, now)) {
            if (careSent >= careLimit) continue;
            if (inventoryPlanted) continue;
            if (quotaReplant) {
                // Use the configured seeds in order, each up to its configured amount; once every
                // quota is spent no more fixed replant requests are sent.
                std::uint32_t plantSeed{};
                for (std::size_t index = 0; index < settings.replantSeeds.size(); ++index) {
                    const int item = settings.replantSeeds[index];
                    const int quota = settings.replantCounts[index];
                    if (quota <= 0 || state.replantUsed[item] >= quota) continue;
                    // The seeds may already live in the farming cabin seed warehouse, not the bag:
                    // let Req_Plant pick them from wherever the game stores them instead of gating on bag count.
                    const auto config = SeedConfig(r, static_cast<std::int32_t>(item));
                    if (!config) continue;
                    plantSeed = config;
                    ++state.replantUsed[item];
                    break;
                }
                if (!plantSeed) continue;
                state.plant[id] = now + 6000;
                Call(r, crop, "Req_Plant", "System.Void", {"System.UInt32", "System.Boolean", "System.Collections.Generic.List<System.UInt32>"}, {&plantSeed, &quiet, nullptr}); ++careSent;
                result.planted = true;
                continue;
            }
            if (!seedLoaded) {
                seed = SelectedSeed(r, store, state, now, inventoryPlanted);
                if (inventoryPlanted) result.planted = true;
                seedLoaded = true;
            }
            if (inventoryPlanted) continue;
            if (!seed && (settings.simpleSeedWarehouse || settings.replantSeeds.empty())) for (auto* candidate : builds) {
                if (!candidate) continue;
                auto* other = r.Ref(candidate, "crop", Crop);
                if (!other) continue;
                seed = r.Read<std::uint32_t>(other, "seedId", "System.UInt32");
                if (!seed) seed = r.Read<std::uint32_t>(other, "oldSeedId", "System.UInt32");
                if (seed) break;
            }
            if (seed) {
                state.plant[id] = now + 6000;
                Call(r, crop, "Req_Plant", "System.Void", {"System.UInt32", "System.Boolean", "System.Collections.Generic.List<System.UInt32>"}, {&seed, &quiet, nullptr}); ++careSent;
                result.planted = true;
            }
        }
    }
    // Prune vanished plots or stale harvest cooldowns so turning off automation settles cleanly.
    std::erase_if(state.harvest, [&](const auto& entry) {
        return !seenPlots.contains(entry.first) || now >= entry.second + 10000ULL;
    });
    // Only a fully drained wave earns the minute of quiet. A capped scan retries shortly so its
    // tail cannot starve behind the harvest cap. Care work has its own quota and never holds it up.
    if (harvestWaveOpen && !voiceDeferred) {
        state.harvestWave.Finish(now, home_pacing::kAutoHarvestPeriodMs, harvestOverflow);
    }
    if (settings.ranch || inspect || !state.ranch.empty() || !state.drops.empty()) {
        const auto ranches = r.Items(Call(r, store, "get_HomeRanchDataDic", "System.Collections.Generic.Dictionary<System.UInt32,Lens.Gameplay.UI.Home.HomeRanchData>"), 4096);
        unsigned ranchSent{};
        const bool ranchWaveOpen = settings.ranch && (force || state.ranchWave.Due(now));
        bool ranchOverflow{};
        std::set<std::uint32_t> seenRanches;
        for (auto* ranch : ranches) {
            if (!ranch) continue;
            auto id = r.Read<std::uint32_t>(ranch, "blockId", "System.UInt32");
            seenRanches.insert(id);
            const bool ready = (ranchWaveOpen || state.ranch.contains(id)) && Predicate(r, ranch, "CanReward");
            if (!ready && state.ranch.erase(id)) ++result.materialEvents;
            if (ranchWaveOpen && Due(state.ranch, id, now) && ready) {
                if (voiceDeferred) deferVoice();
                else if (ranchSent >= home_pacing::kAutoRanchWave) ranchOverflow = true;
                else {
                    const auto voiceUse = authorize();
                    if (voiceUse == VoiceUse::Deferred) deferVoice();
                    else {
                        state.ranch[id] = now + 6000;
                        claimRewards();
                        Call(r, store, "ReqRanchStoredRewards", "System.Void", {"System.UInt32", "Azur.Gameplay.Core.Net.OnNetMsgCallback"}, {&id, nullptr}); ++ranchSent;
                    }
                }
            }
            for (bool egg : {false, true}) {
                auto* dict = r.Ref(ranch, egg ? "eggs" : "drops", egg
                    ? "System.Collections.Generic.Dictionary<System.UInt32,Lens.Gameplay.UI.PetEggData>"
                    : "System.Collections.Generic.Dictionary<System.UInt32,Lens.Gameplay.UI.Home.HomeRanchDropReward>");
                std::set<std::uint32_t> present;
                const auto drops = dict ? r.Items(dict, 4096) : std::vector<Object*>{};
                (egg ? result.eggs : result.ranchDrops) += drops.size();
                for (auto* drop : drops) {
                    if (!drop) continue;
                    auto guid = r.Read<std::uint32_t>(drop, "guid", "System.UInt32");
                    present.insert(guid);
                    if (!ranchWaveOpen) continue;
                    const auto key = std::make_tuple(id, guid, egg);
                    if (!Due(state.drops, key, now)) continue;
                    if (voiceDeferred) { deferVoice(); continue; }
                    if (ranchSent >= home_pacing::kAutoRanchWave) { ranchOverflow = true; continue; }
                    const auto voiceUse = authorize();
                    if (voiceUse == VoiceUse::Deferred) { deferVoice(); continue; }
                    state.drops[key] = now + 5000;
                    claimRewards();
                    Call(r, store, "Req_PickRanchDrop", "System.Void", {"System.UInt32", "System.UInt32", "System.Boolean", "System.Action"}, {&id, &guid, &egg, nullptr}); ++ranchSent;
                }
                result.materialEvents += static_cast<unsigned>(std::erase_if(state.drops, [&](const auto& entry) {
                    const auto& [block, guid, isEgg] = entry.first;
                    return block == id && isEgg == egg && !present.contains(guid);
                }));
            }
        }
        std::erase_if(state.ranch, [&](const auto& entry) {
            return !seenRanches.contains(entry.first) || now >= entry.second + 10000ULL;
        });
        std::erase_if(state.drops, [&](const auto& entry) {
            return !seenRanches.contains(std::get<0>(entry.first)) || now >= entry.second + 10000ULL;
        });
        if (ranchWaveOpen && !voiceDeferred) {
            state.ranchWave.Finish(now, home_pacing::kAutoRanchPeriodMs, ranchOverflow);
        }
    }
    if (settings.collect || force) {
        if (!voiceDeferred && !(resumeCollect && state.manualCenterSent) && (force || now >= state.buildings) &&
            Predicate(r, store, "QueryCanReceiveAnyRewardInHomeCenter")) {
            const auto voiceUse = authorize();
            if (voiceUse == VoiceUse::Deferred) deferVoice();
            else {
                state.buildings = now + 8000;
                claimRewards();
                Call(r, store, "ReqReceiveAllBuildingDataInHomeCenter", "System.Void", {"System.Action"}, {nullptr});
                if (force) {
                    state.manualCenterSent = true;
                    manualPrefix = true;
                }
                // Let the reply arrive first, so the same building is not asked for twice.
                if ((muteRewards || voiceUse == VoiceUse::Muted) && !force) {
                    state.collect = std::max(state.collect, now + 3000);
                }
            }
        }
        auto* module = Call(r, store, "get_HomeCollectModule", "Lens.Gameplay.UI.Home.HomeStoreModule_HomeCollect");
        if (module && !voiceDeferred && (force || now >= state.collect) && Predicate(r, module, "OnHadCanReceiveReward")) {
            const auto voiceUse = authorize();
            if (voiceUse == VoiceUse::Deferred) deferVoice();
            else {
                state.collect = now + 8000;
                // An open manual batch may still have a prefix to preserve after voice muting is
                // turned off; keep collecting per building instead of resending that prefix via collect-all.
                const bool perBuilding = (muteRewards || voiceUse == VoiceUse::Muted || manualPrefix) && !state.loudCollect;
                unsigned collectSent{};
                if (perBuilding) {
                    try {
                        CollectAwaitingReplies(r, module, state, now, force, !muteRewards, claimRewards,
                            authorize, result.deferred, collectSent);
                        state.collectRetryFailures = 0;
                        if (collectSent) manualPrefix = true;
                        if (result.deferred) {
                            voiceDeferred = true;
                            if (force && manualPrefix) state.manualCollectOpen = true;
                        }
                    } catch (const std::exception& error) {
                        manualPrefix = manualPrefix || collectSent != 0;
                        if (force && manualPrefix) {
                            state.manualCollectOpen = true;
                            result.deferred = true;
                            if (!state.collectRetryFailures) {
                                // Transient failures get one continuation that skips the sent prefix.
                                // A persistent failure after a partial batch falls back on the next tick.
                                state.collectRetryFailures = 1;
                                result.notice = std::string("per-building collection stopped; retrying the remaining rewards: ") + error.what();
                            } else {
                                state.collectRetryFailures = 0;
                                state.loudCollect = true;
                                result.notice = std::string("per-building collection is unavailable, collecting all at once: ") + error.what();
                            }
                        } else {
                            // A client without these methods still collects, with the selected mutes applied to the fallback.
                            state.loudCollect = true;
                            result.notice = std::string("per-building collection is unavailable, collecting all at once: ") + error.what();
                        }
                    }
                }
                // If a partial per-building request was sent before a failure, leave the fallback for the
                // next collection window instead of sending the same buildings again in this tick.
                if ((state.loudCollect || !perBuilding) && !collectSent && !result.deferred) {
                    const auto fallbackUse = authorize();
                    if (fallbackUse == VoiceUse::Deferred) deferVoice();
                    else {
                        state.collectRetryFailures = 0;
                        claimRewards();
                        try {
                            Call(r, module, "ReqCollectAll", "System.Void");
                            state.manualCollectOpen = false;
                            result.deferred = false;
                        } catch (const std::exception& error) {
                            // The fallback may have reached the game before throwing. Keep the manual
                            // batch open for the player's next click, but do not retry it every tick.
                            manualNeedsUser = force;
                            result.deferred = false;
                            result.failed = true;
                            result.notice = std::string("collect all failed; click Collect again to retry: ") + error.what();
                        }
                    }
                }
            }
        }
        if (force && !result.deferred && !manualNeedsUser) state.manualCollectOpen = false;
    }
    if (inspect) try {
        for (auto* build : builds) {
            if (!build) continue;
            const auto claim = Predicate(r, build, "CanReward");
            const auto products = r.Items(r.Ref(build, "products", "System.Collections.Generic.List<Lens.Gameplay.UI.Home.HomeBuildProductData>"), 256);
            if (products.empty() && !claim) continue;
            const auto name = BuildingName(r, build, r.Read<std::uint32_t>(build, "guid", "System.UInt32"));
            const auto before = result.production.size();
            for (auto* product : products) {
                if (!product) continue;
                const auto id = r.Read<std::uint32_t>(product, "productId", "System.UInt32");
                const auto total = r.Read<std::uint32_t>(product, "totalCount", "System.UInt32");
                if (!id && !total && !claim) continue;
                const auto amount = r.Read<std::uint32_t>(product, "finishCount", "System.UInt32");
                auto finish = r.Read<std::uint32_t>(product, "totalFinishTime", "System.UInt32");
                if (!finish) finish = r.Read<std::uint32_t>(product, "finishTime", "System.UInt32");
                result.production.push_back({name, amount, total, finish, claim || (total && amount >= total)});
            }
            if (claim && result.production.size() == before) result.production.push_back({name, 0, 0, 0, true});
        }
    } catch (const std::exception& error) {
        // A snapshot is read-only. Never let it discard requests that were already decided.
        result.failed = true;
        if (result.notice.empty()) result.notice = std::string("home snapshot failed: ") + error.what();
    }
    std::stable_sort(result.production.begin(), result.production.end(), [](const auto& a, const auto& b) {
        return a.claimable != b.claimable ? a.claimable > b.claimable : a.finish < b.finish;
    });
    return result;
}

template<class VoiceAllowed>
inline Reading Tick(Runtime& r, State& state, Settings settings, std::uint64_t now,
                    bool farm, bool force, bool inventory, bool inspect, bool muteRewards,
                    const VoiceAllowed& voiceAllowed) {
    Reading result;
    bool manualNeedsUser{};
    try {
        return TickBody(r, state, settings, now, farm, force, inventory, inspect, muteRewards,
            voiceAllowed, result, manualNeedsUser);
    } catch (const std::exception& error) {
        result.failed = true;
        result.notice = std::string("home actions stopped: ") + error.what();
    } catch (...) {
        result.failed = true;
        result.notice = "home actions stopped";
    }
    if (force && state.manualCollectOpen && !manualNeedsUser) result.deferred = true;
    return result;
}
} // namespace cabbird::plugins::home
