#pragma once

#include "cabbird/plugin_support/native_runtime.hpp"
#include "wild_identity.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace skd_wild {

using cabbird::plugins::native::Runtime;
using cabbird::plugins::native::Object;

constexpr auto worldType = "Lens.Gameplay.Modules.Azur.AzurWorld";
constexpr auto monsterType = "Lens.Gameplay.Modules.BigWorld.MonsterData";
constexpr auto groupUnitType = "Lens.Gameplay.Modules.Azur.EnemyGroupUnit";
constexpr auto enemyType = "Azur.Gameplay.Table.TDEnemy";

// A new visit, loss of visibility and an extended marker lifetime are not a
// new spawn. Keep one counter per map object across scene changes. A positive
// group completion followed by a live slot, or an expired interval followed
// by another valid interval, distinguishes even identical successive rolls.
struct Round {
    std::uint64_t serial{1};
    std::uint64_t deadline{};
    bool completed{};

    void Live(std::uint64_t expires, double now, bool confirmed) {
        const bool renewed = deadline && now >= static_cast<double>(deadline) &&
                             expires > deadline && static_cast<double>(expires) > now;
        if (renewed || (completed && confirmed)) {
            ++serial;
            deadline = 0;
            completed = false;
        }
        if (expires > deadline) deadline = expires;
    }
};

// Only scalar cursors and local point identities survive a Game callback.
struct GroupSweep {
    std::array<std::int32_t, 3> next{};
    std::array<bool, 3> done{};
};

struct Cursor {
    std::uint64_t world{}, nextPoint{};
    std::int32_t next{}, markers{};
    // Only track live identities in this scene. A disappearing actor is never a death.
    struct Live { std::uint64_t uuid{}; Seen seen; };
    std::map<std::int32_t, Live> nextLiving;
    GroupSweep local;
    std::map<std::int32_t, GroupSweep> remote;
    std::map<std::uint64_t, Round> points;
    // Per-visit progress. A finished map is persisted separately in the daily book.
    bool localPass{}, localPopulated{};
    unsigned passes{};
    std::uint64_t pollTick{};
    void RestartPass() {
        local = {};
        markers = 0;
        markersRead = localPass = localPopulated = false;
    }
    void RestartVisit() { RestartPass(); passes = 0; }
    bool FinishPass(std::uint32_t map, std::uint64_t tick, bool alreadyDone) {
        const bool gap = pollTick && (tick < pollTick || tick - pollTick > 15000);
        pollTick = tick;
        if (!map || gap || partial) { RestartVisit(); return false; }
        if (alreadyDone || !localPass) return false;
        // Do not close the baseline on two empty loading frames.
        if (!localPopulated) { RestartVisit(); return false; }
        ++passes;
        if (passes < 2) { RestartPass(); return false; }
        return true;
    }
    bool onMap{}, restored{}, partial{}, markersRead{}, initialScanDone{}, observing{};
};

inline std::uint64_t Point(std::uint64_t scene, std::uint32_t objectId) {
    return (scene << 32) | objectId;
}

// At 04:00 serials start at one again. A point visible on both sides
// keeps its expiry and completion evidence until the first new poll.
template<class Visible>
void BeginDay(Cursor& cursor, Visible& visible, bool continuous, std::chrono::steady_clock::time_point now) {
    auto previous = std::move(cursor.points);
    cursor = {};
    if (!continuous) {
        visible.clear();
        return;
    }
    for (auto& [key, seen] : visible) {
        if (seen.expires <= now) continue;
        seen.continuing = true;
        if (!IsMapPoint(key.first, key.second, seen.special)) continue;
        const auto point = Point(static_cast<std::uint32_t>(key.first),
                                 static_cast<std::uint32_t>(key.second >> 32));
        auto round = previous.extract(point);
        if (round.empty()) continue;
        seen.spawn = round.mapped().serial = 1;
        cursor.points.insert(std::move(round));
    }
}

template<class List>
void Restore(Cursor& cursor, const List& wild, bool initialScanDone = false) {
    if (cursor.restored) return;
    for (const auto& item : wild) {
        if (!(item.world >> 32)) continue;
        auto& round = cursor.points[Point(static_cast<std::uint32_t>(item.world),
                                          static_cast<std::uint32_t>(item.uuid >> 32))];
        round.serial = std::max(round.serial, item.spawn);
    }
    cursor.initialScanDone = initialScanDone;
    cursor.restored = true;
}

inline Seen SeeActor(Runtime& r, Object* data, std::uint64_t world, std::uint64_t uuid,
                     std::int32_t species, std::uint32_t special, Cursor* cursor = nullptr) {
    if (!world || !uuid || species <= 0 || !special || special > 5) return {};
    auto* group = r.Invoke(r.Method(monsterType, "get_BelongGroup", groupUnitType), data);
    auto id = group ? r.Value<std::int32_t>(r.Invoke(r.Method(groupUnitType,
        "get_ObjID", "System.Int32"), group)) : 0;
    if (id <= 0) id = r.Value<std::int32_t>(r.Invoke(r.Method(
        "Lens.Gameplay.Modules.BigWorld.WorldEntityData", "get_worldMapId", "System.Int32"), data));
    if (id <= 0) return {world, uuid, species, special};
    const auto objectId = static_cast<std::uint32_t>(id);
    const auto serial = cursor ? cursor->points[Point(world, objectId)].serial : 0;
    return MapSighting(world, objectId, species, special, serial);
}

constexpr auto proxyType = "Azur.Gameplay.World.Proxy.ProxyManager";
constexpr auto sceneType = "Azur.Gameplay.World.Proxy.EWorldType";

inline Object* ActiveProxy(Runtime& r) {
    auto* proxy = r.Invoke(r.Method(worldType, "get_proxyCenter", proxyType, {}, true));
    return proxy && r.Value<bool>(r.Invoke(r.Method(proxyType, "get_worldStarted", "System.Boolean"), proxy))
         ? proxy : nullptr;
}

inline std::uint64_t SceneId(Runtime& r, Object* proxy) {
    if (!proxy) return 0;
    const auto id = r.Value<std::int32_t>(r.Invoke(r.Method(proxyType, "get_curWorldId", "System.Int32"), proxy));
    return id > 0 ? static_cast<std::uint64_t>(id) : 0;
}

inline std::uint64_t WorldId(Runtime& r) {
    return SceneId(r, ActiveProxy(r));
}

// A world-type scene can still be an interior or challenge. Use the
// game's exploration registry, including newly added maps without an ID list.
inline bool ExplorationMap(Runtime& r, std::int32_t scene) {
    if (scene <= 0) return false;
    auto* groups = r.Invoke(r.Method("Azur.Gameplay.Table.TDExploreMapGroupTable", "GetGroupsByMapId",
        "System.Collections.Generic.List<Azur.Gameplay.Table.TDExploreMapGroup>", {"System.Int32"}, true),
        nullptr, {&scene});
    return groups && r.Value<std::int32_t>(r.Invoke(r.Method(
        r.Api().v1.il2cpp_object_get_class(groups), "get_Count", "System.Int32"), groups)) > 0;
}

// Scene transitions have no reliable provenance. Keep them distinct from a
// positively identified non-world scene (home, instance, simulator, etc).
inline std::optional<bool> IsOverworld(Runtime& r, std::uint64_t* world = nullptr) {
    auto* proxy = ActiveProxy(r);
    const auto id = SceneId(r, proxy);
    if (!id) return std::nullopt;
    const auto type = r.Value<std::int32_t>(r.Invoke(r.Method(proxyType, "get_curWorldType", sceneType),
                                                    proxy), sceneType);
    if (type == r.Enum(sceneType, "Invalid")) return std::nullopt;
    if (world) *world = id;
    return (type == r.Enum(sceneType, "World") || type == r.Enum(sceneType, "MultipleWorld")) &&
           ExplorationMap(r, static_cast<std::int32_t>(id));
}

// Only the actor's own terminal state can confirm a death. A manager
// flag by itself cannot distinguish a kill from a streaming unload.
inline bool ConfirmedDead(Runtime& r, Object* data) {
    constexpr auto alive = "Lens.Gameplay.Modules.BigWorld.AliveData";
    constexpr auto state = "Lens.Gameplay.Modules.BigWorld.EEntityAliveState";
    const auto* read = r.Method(alive, "get_aliveState", state);
    return r.Value<std::int32_t>(r.Invoke(read, data), state) == r.Enum(state, "Dead");
}

// Called only from the Game-domain death observer. Damage type and killer
// are irrelevant. A disappearance or an inactive group never calls this.
constexpr auto mapType = "Azur.Gameplay.World.Service.Map.MapService";
constexpr auto mapStoreType = "Lens.Gameplay.UI.MapStore";
constexpr auto mapManagerType = "Azur.Gameplay.MapManager.MapManager";
constexpr auto mapMarkerType = "Protocal.Cs.WorldSpecialMonster";
constexpr auto serverDataType = "Azur.Gameplay.World.Service.Map.ObjectServerData";
constexpr auto enemySyncType = "Azur.Gameplay.World.Service.Map.EnemyGroupSync";
constexpr auto randomSyncType = "Azur.Gameplay.World.Service.Map.RandomEnemyGroupSync";
constexpr auto listInts = "System.Collections.Generic.List<System.Int32>";
constexpr auto objectType = "Lens.Gameplay.Modules.Azur.EWorldObjectType";

inline Object* MapService(Runtime& r) {
    constexpr auto serviceType = "Azur.Gameplay.World.Service.SceneService";
    auto* scene = r.Invoke(r.Method(worldType, "get_service", serviceType, {}, true));
    auto* service = scene ? r.Read<Object*>(scene, "map", mapType) : nullptr;
    if (!service || !r.Value<bool>(r.Invoke(r.Method(mapType, "get_IsScenePrepared", "System.Boolean"),
                                           service))) return nullptr;
    return service;
}

inline std::int32_t Size(Runtime& r, Object* list) {
    return list ? r.Value<std::int32_t>(r.Invoke(r.Method(r.Api().v1.il2cpp_object_get_class(list),
        "get_Count", "System.Int32"), list)) : 0;
}

inline Object* TableRow(Runtime& r, std::string_view table, std::string_view type, std::int32_t id) {
    if (id <= 0) return nullptr;
    bool logMissing = false;
    return r.Invoke(r.Method(table, "GetData", type, {"System.Int32", "System.Boolean"}, true),
                    nullptr, {&id, &logMissing});
}

// The index denotes the actual group slot. The visible list holds slot
// numbers, not enemy IDs. Never use the first group member as a fallback.
inline std::int32_t SpeciesAt(Runtime& r, std::int32_t groupId, std::int32_t index) {
    constexpr auto groupType = "Azur.Gameplay.Table.TDWorldEnemyGroup";
    constexpr auto packType = "Azur.Gameplay.Table.TDEnemyPack";
    auto* group = TableRow(r, "Azur.Gameplay.Table.TDWorldEnemyGroupTable", groupType, groupId);
    if (!group || index < 0) return 0;
    auto* all = r.Invoke(r.Method(groupType, "GetEnemyList", listInts), group);
    if (index >= Size(r, all)) return 0;
    const auto* item = r.Method(r.Api().v1.il2cpp_object_get_class(all), "get_Item", "System.Int32",
                                {"System.Int32"});
    const auto packId = r.Value<std::int32_t>(r.Invoke(item, all, {&index}));
    auto* pack = TableRow(r, "Azur.Gameplay.Table.TDEnemyPackTable", packType, packId);
    if (!pack) return 0;
    const auto enemyId = r.Value<std::int32_t>(r.Invoke(r.Method(packType, "get_enemyId", "System.Int32"), pack));
    auto* enemy = TableRow(r, "Azur.Gameplay.Table.TDEnemyTable", enemyType, enemyId);
    return enemy ? r.Value<std::int32_t>(r.Invoke(r.Method(enemyType, "GetBasePetId", "System.Int32"), enemy)) : 0;
}

inline std::int32_t FixedGroup(Runtime& r, std::int32_t scene, std::int32_t objectId) {
    constexpr auto rowType = "Azur.Gameplay.Table.TDWorldmap";
    auto* row = r.Invoke(r.Method("Azur.Gameplay.Table.TDWorldmapTable", "GetData", rowType,
        {"System.Int32", "System.Int32"}, true), nullptr, {&objectId, &scene});
    return row ? r.Value<std::int32_t>(r.Invoke(r.Method(rowType, "get_expandId", "System.Int32"), row)) : 0;
}

inline std::int32_t Roll(Runtime& r, Object* sync, std::int32_t scene, std::int32_t objectId) {
    if (!r.Is(sync, r.Class(randomSyncType))) return FixedGroup(r, scene, objectId);
    auto* results = r.Invoke(r.Method(randomSyncType, "get_RandomResults",
        "System.Collections.Generic.Dictionary<System.UInt32,System.Int32>"), sync);
    if (Size(r, results) != 1) return 0;
    const auto groups = r.Ints(results, 1);
    return groups.size() == 1 ? groups.front() : 0;
}

struct Slot {
    Object* sync{}; // Game callback only
    std::int32_t index{}, special{};
    bool inactive{}, completed{}, known{};
};

// Read the synchronised cache used by the map and RarityScan. Neither getter
// issues an object query. Do not turn an inactive slot into a defeat.
inline Slot ReadSlot(Runtime& r, Object* service, std::int32_t current, std::int32_t scene,
                     std::int32_t objectId) {
    if (!service) return {};
    auto* row = current == scene ?
        r.Invoke(r.Method(mapType, "GetServerData", serverDataType, {"System.Int32"}), service, {&objectId}) :
        r.Invoke(r.Method(mapType, "GetRemoteServerData", serverDataType, {"System.Int32", "System.Int32"}),
                 service, {&scene, &objectId});
    if (!row || r.Read<std::int32_t>(row, "objectId", "System.Int32") != objectId) return {};
    const auto id = r.Read<std::int32_t>(row, "mapId", "System.Int32");
    if (id && id != scene) return {};
    Slot slot;
    if (!r.Read<bool>(row, "active", "System.Boolean")) {
        slot.inactive = true;
        slot.completed = r.Read<bool>(row, "complete", "System.Boolean");
        return slot;
    }
    auto* sync = r.Read<Object*>(row, "_syncData", "Azur.Gameplay.World.Service.Map.SyncData");
    if (!r.Is(sync, r.Class(enemySyncType))) return {};
    slot.special = r.Value<std::int32_t>(r.Invoke(r.Method(enemySyncType, "get_SpecialType", "System.Int32"), sync));
    if (slot.special < 0 || slot.special > 5) return {};
    slot.known = true;
    // A synchronized ordinary group is evidence too. It is not a missing row.
    if (!slot.special) return slot;
    slot.index = r.Value<std::int32_t>(r.Invoke(r.Method(enemySyncType, "get_SpecialIndex", "System.Int32"), sync));
    if (slot.index < 0) return {};
    auto* visible = r.Invoke(r.Method(enemySyncType, "get_VisibleEnemies", listInts), sync);
    if (visible && !r.Value<bool>(r.Invoke(r.Method(r.Api().v1.il2cpp_object_get_class(visible),
                           "Contains", "System.Boolean", {"System.Int32"}), visible, {&slot.index}))) {
        slot.inactive = true;
        return slot;
    }
    slot.sync = sync;
    return slot;
}

// A cleared group can leave both lists before the next poll. While the
// client still has its completion record, remember the end of the old round.
// All readers in this callback share one result for a given scene/object.
struct MapScan {
    Runtime& runtime;
    Cursor& cursor;
    Object* service;
    std::map<std::uint64_t, Slot> states;

    std::map<std::int32_t, bool> maps;
    bool markersReady{}, groupsRead{};

    bool Allowed(std::int32_t scene) {
        if (scene == static_cast<std::int32_t>(cursor.world)) return true;
        auto [it, added] = maps.try_emplace(scene);
        if (added) it->second = ExplorationMap(runtime, scene);
        return it->second;
    }

    Slot State(std::int32_t scene, std::int32_t id) {
        if (!service) return {};
        const auto point = Point(scene, id);
        auto [it, fresh] = states.try_emplace(point);
        if (fresh) {
            auto& slot = it->second;
            try {
                slot = ReadSlot(runtime, service, static_cast<std::int32_t>(cursor.world), scene, id);
            } catch (...) {
                // A changed group binding does not invalidate direct marker data.
                cursor.partial = true;
                service = nullptr;
                return {};
            }
            if (slot.completed) {
                auto known = cursor.points.find(point);
                if (known != cursor.points.end()) known->second.completed = true;
            }
        }
        return it->second;
    }

    void CheckCleared() {
        auto it = cursor.points.upper_bound(cursor.nextPoint);
        const auto limit = std::min<std::size_t>(cursor.points.size(), 48);
        for (std::size_t i = 0; service && i < limit; ++i) {
            if (it == cursor.points.end()) it = cursor.points.begin();
            const auto& [key, round] = *it++;
            cursor.nextPoint = key;
            if (!round.completed && !states.contains(key))
                State(static_cast<std::int32_t>(key >> 32), static_cast<std::int32_t>(key));
        }
    }
};

// Stars426, #382: visual variants can change MonsterData locally. Decode the
// actual monster slot with the game's own helper rather than assuming a UUID
// layout. Reuse the map observation in this callback, including a known zero.
inline int SlotKind(const Slot& slot, int index, int local) {
    if (!slot.known) return local;
    return slot.index == index ? slot.special : 0;
}

// Resolve the exact monster within its group. A player-owned pet GUID is
// never a world object ID. Both the poll and the receipt use the same decoder.
inline bool MonsterSlot(Runtime& r,std::uint64_t uuid,std::int32_t& objectId,std::int32_t& index) {
    constexpr auto entities = "Lens.Gameplay.Modules.BigWorld.EntityManager";
    const auto* convert = r.TryMethod(entities, "ConvertUUID2WorldObjInfo", "System.Void",
        {"System.UInt64", "Protocal.Cs.FightObjType&", "System.Int32&", "System.Int32&"}, true);
    if (!uuid || !convert) return false;
    std::int32_t type{};
    r.Invoke(convert,nullptr,{&uuid,&type,&objectId,&index});
    return type==3 && objectId>0 && index>=0;
}

// Called before the original successful catch handler can retire the map
// marker. Read one already synchronised slot; never query or move the player.
inline Seen CapturePoint(Runtime& r,std::uint64_t world,std::uint64_t target) noexcept {
    try {
        std::int32_t objectId{},index{-1};
        if (!world || world>INT32_MAX || !MonsterSlot(r,target,objectId,index)) return {};
        const auto scene=static_cast<std::int32_t>(world);
        const auto slot=ReadSlot(r,MapService(r),scene,scene,objectId);
        if (!slot.sync || slot.inactive || !slot.known || slot.index!=index || !slot.special) return {};
        const auto species=SpeciesAt(r,Roll(r,slot.sync,scene,objectId),index);
        if (species<=0) return {};
        return MapSighting(world,objectId,species,slot.special);
    } catch (...) { return {}; }
}

inline int ActorKind(Runtime& r, MapScan* scan, std::uint64_t world, std::uint64_t uuid, int local) {
    try {
        std::int32_t objectId{},index{-1};
        if (!MonsterSlot(r,uuid,objectId,index)) return local;
        const auto scene = static_cast<std::int32_t>(world);
        const auto state = scan ? scan->State(scene, objectId) : ReadSlot(r, MapService(r), scene, scene, objectId);
        return SlotKind(state, index, local);
    } catch (...) {
        if (scan) scan->cursor.partial = true;
        return local;
    }
}

inline Seen Defeat(Runtime& r, Object* data, Object* config, Cursor* cursor) {
    constexpr auto specialType = "Lens.Gameplay.Modules.BigWorld.EMonsterSpecialType";
    std::uint64_t world{};
    if (!config || !IsOverworld(r, &world).value_or(false) || !r.Is(data, r.Class(monsterType))) return {};
    // Same scene contract as ExplorationTools' live monster list.
    if (r.Value<std::int32_t>(r.Invoke(r.Method("Lens.Gameplay.Modules.BigWorld.WorldEntityData",
            "get_worldId", "System.Int32"), data)) != static_cast<std::int32_t>(world)) return {};
    const auto id = r.Read<std::uint64_t>(data, "UUID", "System.UInt64");
    const auto local = r.Value<std::int32_t>(r.Invoke(r.Method(monsterType, "get_SpecialTypeParam", specialType),
                                                     data), specialType);
    if (!id) return {};
    const auto kind = ActorKind(r, nullptr, world, id, local);
    if (kind < 0 || kind > 5) return {};
    // Match GlobalExtermination for ordinary monsters; variants use the base species.
    auto pet = r.Value<std::int32_t>(r.Invoke(r.Method(enemyType, "get_petId", "System.Int32"), config));
    if (kind || pet <= 0) pet = r.Value<std::int32_t>(r.Invoke(r.Method(enemyType, "GetBasePetId", "System.Int32"), config));
    if (pet <= 0) return {};
    if (!kind) return {world, id, pet, 0, 0, 7};
    auto seen = SeeActor(r, data, world, id, pet, static_cast<std::uint32_t>(kind), cursor);
    seen.source = 7;
    seen.actor = id;
    return seen;
}

inline void MapList(Runtime& r, Cursor& cursor, MapScan& scan, std::vector<Seen>& sightings) {
    auto* manager = r.Invoke(r.Method(worldType, "get_MapMgr", mapManagerType, {}, true));
    if (!manager) return;
    auto* store = r.Invoke(r.Method(mapManagerType, "GetMapStore", mapStoreType), manager);
    if (!store) return;
    auto* list = r.Invoke(r.Method(mapStoreType, "get_specialMonsters",
        "System.Collections.Generic.List<Protocal.Cs.WorldSpecialMonster>"), store);
    if (!list) return;
    scan.markersReady = true;
    const auto count = Size(r, list);
    if (count == 0) cursor.markersRead = true;
    if (count <= 0) return;
    if (cursor.markers >= count) cursor.markers = 0;
    const auto* item = r.Method(r.Api().v1.il2cpp_object_get_class(list),
                                "get_Item", mapMarkerType, {"System.Int32"});
    const auto* expired = r.Method(mapStoreType, "IsSpecialMonsterExpired", "System.Boolean",
                                   {mapMarkerType}, true);
    const auto* map = r.Method(mapMarkerType, "get_mapId", "System.UInt32");
    const auto* object = r.Method(mapMarkerType, "get_objId", "System.UInt32");
    const auto* kind = r.Method(mapMarkerType, "get_specialType", "System.UInt32");
    const auto* species = r.Method(mapMarkerType, "get_petId", "System.UInt32");
    const auto* expiry = r.Method(mapMarkerType, "get_expireTime", "System.UInt64");
    const auto now = r.Value<double>(r.Invoke(r.Method("Azur.Gameplay.Core.Misc.TimeUtility",
        "get_NowServer", "System.Double", {}, true)));

    for (std::int32_t left = std::min(count, 128); left > 0; --left) {
        auto i = cursor.markers;
        cursor.markers = i + 1 == count ? 0 : i + 1;
        if (!cursor.markers) cursor.markersRead = true;
        auto* marker = r.Invoke(item, list, {&i});
        if (!marker) continue;
        const auto special = r.Value<std::uint32_t>(r.Invoke(kind, marker));
        if (!special || special > 5 || r.Value<bool>(r.Invoke(expired, nullptr, {marker}))) continue;
        const auto scene = static_cast<std::int32_t>(r.Value<std::uint32_t>(r.Invoke(map, marker)));
        const auto obj = static_cast<std::int32_t>(r.Value<std::uint32_t>(r.Invoke(object, marker)));
        if (scene <= 0 || obj <= 0 || !scan.Allowed(scene)) continue;
        const auto point = Point(scene, obj);
        const auto slot = scan.State(scene, obj);
        if (slot.inactive || (slot.known && slot.special != static_cast<std::int32_t>(special))) continue;
        auto pet = static_cast<std::int32_t>(r.Value<std::uint32_t>(r.Invoke(species, marker)));
        if (!pet && slot.sync) pet = SpeciesAt(r, Roll(r, slot.sync, scene, obj), slot.index);
        if (!pet && r.Value<bool>(r.Invoke(r.Method(mapMarkerType, "ShouldSerializeIndex",
                                                     "System.Boolean"), marker))) {
            const auto group = r.Value<std::uint32_t>(r.Invoke(r.Method(mapMarkerType, "get_groupId",
                                                                       "System.UInt32"), marker));
            const auto index = r.Value<std::uint32_t>(r.Invoke(r.Method(mapMarkerType, "get_index",
                                                                       "System.UInt32"), marker));
            pet = SpeciesAt(r, static_cast<std::int32_t>(group), static_cast<std::int32_t>(index));
        }
        // A mail marker may supply a verified variant but no species.
        // It still contributes one encounter, later enriched at this point.
        if (pet < 0) continue;
        auto& round = cursor.points[point];
        round.Live(r.Value<std::uint64_t>(r.Invoke(expiry, marker)), now, slot.sync != nullptr);
        sightings.push_back(MapSighting(scene, obj, pet, special, round.serial));
    }
}

// The map marker list and the scene's current spawn groups can update at
// different times. Walk bounded portions of the cached lists on each poll.
inline bool ReadGroups(Runtime& r, Cursor& cursor, MapScan& scan, std::int32_t scene, GroupSweep& sweep,
                       bool local, std::vector<Seen>& sightings) {
    constexpr std::array names{"FixedEnemies", "RandomEnemies", "ChestEnemies"};
    const auto* groups = local ? r.Method(mapType, "GetObjectsIdByType", listInts, {objectType}) :
        r.Method(mapType, "GetCachedRemoteDynamicObjectsIdByType", listInts, {"System.Int32", objectType});
    for (std::size_t type = 0; scan.service && type < names.size(); ++type) {
        auto kind = r.Enum(objectType, names[type]);
        auto* list = local ? r.Invoke(groups, scan.service, {&kind}) : r.Invoke(groups, scan.service, {&scene, &kind});
        const auto count = Size(r, list);
        if (local && count > 0) cursor.localPopulated = true;
        if (count == 0) sweep.done[type] = true;
        if (count <= 0) continue;
        auto& next = sweep.next[type];
        if (next >= count) next = 0;
        const auto* item = r.Method(r.Api().v1.il2cpp_object_get_class(list),
                                    "get_Item", "System.Int32", {"System.Int32"});
        for (std::int32_t left = std::min(count, 48); left > 0; --left) {
            auto i = next;
            next = (i + 1 == count) ? 0 : i + 1;
            if (!next) sweep.done[type] = true;
            const auto obj = r.Value<std::int32_t>(r.Invoke(item, list, {&i}));
            if (obj <= 0) continue;
            const auto point = Point(scene, obj);
            const auto slot = scan.State(scene, obj);
            if (!slot.sync) continue;
            const auto group = Roll(r, slot.sync, scene, obj);
            const auto pet = SpeciesAt(r, group, slot.index);
            if (pet <= 0) continue;
            auto& round = cursor.points[point];
            round.Live(0, 0, true);
            sightings.push_back(MapSighting(scene, obj, pet, slot.special, round.serial));
        }
    }
    return std::all_of(sweep.done.begin(), sweep.done.end(), [](bool read) { return read; });
}

inline void CachedGroups(Runtime& r, Cursor& cursor, MapScan& scan, std::vector<Seen>& sightings) {
    const auto current = static_cast<std::int32_t>(cursor.world);
    scan.groupsRead = ReadGroups(r, cursor, scan, current, cursor.local, true, sightings);
    cursor.localPass = scan.groupsRead && scan.markersReady && cursor.markersRead;
    if (!scan.service) return;
    // The map service clears this dictionary on a game-day change. Only
    // enumerate keys it actually has, never ask the game to load a map.
    constexpr auto remoteType = "System.Collections.Generic.Dictionary<System.Int32,"
        "System.Collections.Generic.Dictionary<System.Int32,Azur.Gameplay.World.Service.Map.ObjectServerData>>";
    auto* remote = r.Read<Object*>(scan.service, "m_RemoteServerDataCache", remoteType);
    for (auto* key : r.Keys(remote)) {
        auto scene = r.Value<std::int32_t>(key);
        if (!scan.service || scene == current || !scan.Allowed(scene)) continue;
        ReadGroups(r, cursor, scan, scene, cursor.remote[scene], false, sightings);
    }
}

inline void Nearby(Runtime& r, Cursor& cursor, MapScan& scan, std::vector<Seen>& sightings,
                   std::vector<Seen>& deaths) {
    constexpr auto entities = "Lens.Gameplay.Modules.BigWorld.EntityManager";
    constexpr auto handleType = "Lens.Gameplay.Modules.BigWorld.EntityHandle";
    constexpr auto entityType = "Lens.Gameplay.Modules.BigWorld.Entity";
    constexpr auto specialType = "Lens.Gameplay.Modules.BigWorld.EMonsterSpecialType";
    constexpr auto configType = "Azur.Gameplay.Table.TDEnemy";

    const auto id = cursor.world;

    auto* list = r.Invoke(r.Method(entities, "GetAllMonsters",
        "System.Collections.Generic.List<Lens.Gameplay.Modules.BigWorld.EntityHandle>", {}, true));
    if (!list) return;
    auto* listClass = r.Api().v1.il2cpp_object_get_class(list);
    const auto count = r.Value<std::int32_t>(r.Invoke(r.Method(listClass, "get_Count", "System.Int32"), list));
    if (count < 0 || count > 100000) return;

    const auto* item = r.Method(listClass, "get_Item", handleType, {"System.Int32"});
    const auto* valid = r.Method(handleType, "IsValid", "System.Boolean");
    const auto* entity = r.Method(handleType, "get_entity", entityType);
    auto* data = r.Field(entityType, "data", "Lens.Gameplay.Modules.BigWorld.BaseData");
    auto* monster = r.Class("Lens.Gameplay.Modules.BigWorld.MonsterData");
    auto* uuid = r.Field(monster, "UUID", "System.UInt64");
    const auto* inWorld = r.Method(monster, "get_IsWorldMonster", "System.Boolean");
    const auto* getConfig = r.Method(monster, "get_config", configType);
    const auto* getPet = r.Method(configType, "GetBasePetId", "System.Int32");
    const auto* getSpecial = r.Method(monster, "get_SpecialTypeParam", specialType);

    const auto* worldId = r.Method("Lens.Gameplay.Modules.BigWorld.WorldEntityData", "get_worldId", "System.Int32");
    const auto* getOrdinary = r.Method(configType, "get_petId", "System.Int32");
    const auto* isDead = r.TryMethod(entities, "IsEntityDead", "System.Boolean", {"System.Int32"}, true);
    const auto* entityId = r.Method("Lens.Gameplay.Modules.BigWorld.BaseData", "get_entityId", "System.Int32");
    // CombatTools' aura can finish an actor before GetAllMonsters runs
    // again. Check the prior batch once, even if the new list is empty.
    // A missing handle alone proves nothing. Reject reused entity IDs.
    if (isDead && !cursor.nextLiving.empty()) {
        const auto* find = r.Method(entities, "GetEntity", handleType, {"System.Int32"}, true);
        auto previous = std::move(cursor.nextLiving);
        cursor.nextLiving.clear();
        for (const auto& [index, live] : previous) {
            auto lookup = index;
            if (!r.Value<bool>(r.Invoke(isDead, nullptr, {&lookup}))) continue;
            auto* old = r.Invoke(find, nullptr, {&lookup});
            if (!old || !r.Value<bool>(r.Invoke(valid, old))) continue;
            auto* actor = r.Invoke(entity, old);
            auto* row = actor ? r.Read<Object*>(actor, data) : nullptr;
            if (!row || !r.Is(row, monster) || r.Read<std::uint64_t>(row, uuid) != live.uuid ||
                r.Value<std::int32_t>(r.Invoke(entityId, row)) != index ||
                r.Value<std::int32_t>(r.Invoke(worldId, row)) != static_cast<std::int32_t>(id)) continue;
            try {
                if (!ConfirmedDead(r, row)) continue;
            } catch (...) {
                cursor.partial = true;
                continue;
            }
            auto event = live.seen;
            event.actor = live.uuid;
            deaths.push_back(event);
        }
    }
    constexpr std::int32_t batchLimit = 180;
    const auto batch = std::min(count, batchLimit);
    if (cursor.next >= count) cursor.next = 0;
    for (std::int32_t offset = 0; offset < batch; ++offset) {
        auto i = cursor.next;
        cursor.next = (i + 1 == count) ? 0 : i + 1;
        auto* handle = r.Invoke(item, list, {&i});
        if (!handle || !r.Value<bool>(r.Invoke(valid, handle))) continue;
        auto* actor = r.Invoke(entity, handle);
        if (!actor) continue;
        auto* row = r.Read<cabbird::plugins::native::Object*>(actor, data);
        if (!r.Is(row, monster)) continue;
        const auto key = r.Read<std::uint64_t>(row, uuid);
        if (!key) continue;
        const auto local = r.Value<std::int32_t>(r.Invoke(getSpecial, row), specialType);
        // Ordinary actors are the common case. Only verify locally flagged
        // candidates here; MapList and ReadGroups already cover server-only ones.
        const auto type = local ? ActorKind(r, &scan, id, key, local) : 0;
        if (type < 0 || type > 5) continue;
        auto index = r.Value<std::int32_t>(r.Invoke(entityId, row));
        if (index <= 0 || (isDead && r.Value<bool>(r.Invoke(isDead, nullptr, {&index})))) continue;
        auto* config = r.Invoke(getConfig, row);
        if (!config) continue;
        const bool tracked = isDead && r.Value<std::int32_t>(r.Invoke(worldId, row)) == static_cast<std::int32_t>(id);
        if (!type && !tracked) continue;
        auto species = type ? 0 : r.Value<std::int32_t>(r.Invoke(getOrdinary, config));
        if (species <= 0) species = r.Value<std::int32_t>(r.Invoke(getPet, config));
        if (species <= 0) continue;
        auto seen = type ? SeeActor(r, row, id, key, species, static_cast<std::uint32_t>(type), &cursor)
                         : Seen{id, key, species, 0};
        if (type) {
            try {
                int monsterKind = -1;
                auto* dataClass = r.Api().v1.il2cpp_object_get_class(row);
                if (auto* mt = r.TryMethod(dataClass, "get_monsterType",
                        "Lens.Gameplay.Modules.BigWorld.EMonsterType"))
                    monsterKind = r.Value<std::int32_t>(r.Invoke(mt, row),
                        "Lens.Gameplay.Modules.BigWorld.EMonsterType");
                seen.boss = monsterKind == 1 || r.TypeName(row).find("KiBoBoss") != std::string::npos;
            } catch (...) {}
        }
        if (type && r.Value<bool>(r.Invoke(inWorld, row))) sightings.push_back(seen);
        if (tracked) {
            seen.source = 7;
            cursor.nextLiving[index] = {key, seen};
        }
    }
}

// Game domain. A missing binding in one source cannot discard data already
// obtained from the others. No map requests, object queries or movement.
inline std::vector<Seen> Observe(Runtime& r, Cursor& cursor, std::vector<Seen>& deaths) {
    cursor.localPass = false;
    cursor.onMap = false;
    cursor.partial = false;
    cursor.observing = false;
    std::uint64_t world{};
    if (!IsOverworld(r, &world).value_or(false)) {
        cursor.nextLiving.clear();
        return {};
    }
    cursor.onMap = true;
    if (world != cursor.world) {
        cursor.world = world;
        cursor.next = 0;
        cursor.RestartVisit();
        cursor.nextLiving.clear();
        cursor.remote.clear();
    }
    std::vector<Seen> sightings;
    Object* service{};
    try { service = MapService(r); } catch (...) { cursor.partial = true; }
    MapScan scan{r, cursor, service, {}, {}};
    try { MapList(r, cursor, scan, sightings); } catch (...) { cursor.partial = true; }
    if (scan.service) {
        try { CachedGroups(r, cursor, scan, sightings); } catch (...) { cursor.partial = true; }
        scan.CheckCleared();
    }
    try { Nearby(r, cursor, scan, sightings, deaths); } catch (...) { cursor.partial = true; }
    // Each enemy group has one SpecialIndex. A map marker can lag behind
    // the current group, and a nearby entity is the most direct evidence.
    // Keep the last source for each point, leaving UUID-only actors separate.
    std::map<std::uint64_t, std::size_t> locations;
    std::size_t used{};
    for (const auto& seen : sightings) {
        if (seen.world >> 32) {
            const auto point = Point(static_cast<std::uint32_t>(seen.world),
                                     static_cast<std::uint32_t>(seen.uuid >> 32));
            auto [it, fresh] = locations.try_emplace(point, used);
            if (!fresh) {
                sightings[it->second] = seen;
                continue;
            }
        }
        sightings[used++] = seen;
    }
    sightings.resize(used);
    // Keep coverage continuous while the second pass walks bounded lists.
    cursor.observing = scan.service && !cursor.partial && scan.markersReady &&
        (cursor.passes || cursor.localPass);
    if (cursor.observing) cursor.initialScanDone = true;
    return sightings;
}

} // namespace skd_wild
