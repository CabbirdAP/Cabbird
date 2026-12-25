// SPDX-License-Identifier: AGPL-3.0-only
#include "model.hpp"
#include <chrono>
#include <utility>
namespace {
using namespace cabbird;
using namespace cabbird::plugins;
using namespace cabbird::plugins::world_hud;
using namespace eggs;
using namespace std::chrono_literals;
constexpr auto Id = "custom.kibo-egg-scanner";
constexpr auto EggTable = "Azur.Gameplay.Table.TDPetEggTable";
constexpr auto EggRow = "Azur.Gameplay.Table.TDPetEgg";
constexpr auto SpawnerTable = "Azur.Gameplay.Table.TDWorldSpawnerTable";
constexpr auto SpawnerRow = "Azur.Gameplay.Table.TDWorldSpawner";
using Time = Clock::time_point;
using Player = CabbirdUnityPlayerSnapshotV1;
struct View {
    int map{};
    bool partial{};
    int nativeCount{-1};
    std::vector<Row> rows;
};
struct Click {
    Row row;
    Time at;
};
enum class Result { None, Changed, Queued, Refused, Reading, Error, Confirmed, Missing, Unverified };
struct Sight {
    Point pos;
    int slot;
};
struct Arrival {
    Row target;
    Time sent{}, landed{};
    bool checking{};
    bool atDestination(const Player &p) const {
        return std::hypot(p.position[0] - target.x, p.position[1] - target.y, p.position[2] - target.z) <= 12;
    }
    bool ready(const Player &p, Time now) {
        if (!atDestination(p)) {
            landed = {};
            return false;
        }
        if (landed == Time{})
            landed = now;
        return now - landed >= 5s;
    }
};
struct Miss {
    Row target;
    Time until;
};
bool sameNest(const Row &a, const Row &b) {
    return a.key.map == b.key.map && a.key.id == b.key.id &&
           (!a.key.spawn || !b.key.spawn || a.key.spawn == b.key.spawn) &&
           std::hypot(a.x - b.x, a.y - b.y, a.z - b.z) <= 8;
}
bool hidden(const Row &row, const Miss &miss, Time now) {
    return now < miss.until && row.evidence != Evidence::Live && sameNest(row, miss.target);
}
bool usable(Point p) { return Valid(p) && (p.x || p.y || p.z); }

struct Scan {
    Candidates candidates;
    std::map<int, Sight> sightings;
    int offset{}, limit{-1};
    bool deep{}, entitiesDone{}, entityErrors{}, collected{}, dynamicRead{};
    std::vector<std::pair<int, unsigned>> work;
    size_t cursor{};
    View pending;
    bool active{};
};
struct Catalogue {
    std::map<int, Info> items;
    // These regional spawners have different world IDs but their bag rows share 550001.
    // Cache only their localized titles during the existing template pass.
    std::map<int, std::string> regionalNames;
    static int regionalTemplate(int resource) {
        switch (resource) {
        case 550001:
            return 20101001;
        case 550002:
            return 30101001;
        case 550018:
            return 20201001;
        case 550019:
            return 30201001;
        default:
            return 0;
        }
    }
    std::string title(int resource, const Row &row) const {
        using cabbird::plugins::world_hud::TrimEgg;
        auto name = TrimEgg(row.info.name);
        if (auto id = regionalTemplate(resource)) {
            if (auto it = regionalNames.find(id); it != regionalNames.end() && !TrimEgg(it->second).empty())
                return std::string(TrimEgg(it->second));
            // A shared world ID alone must not turn a named regional egg into another region.
            if (resource == 550001 && !TrimEgg(row.label).empty())
                return std::string(TrimEgg(row.label));
            if (name.empty()) {
                if (resource == 550002 && (row.label == "\u5947\u7279\u7684\u6069\u8D5E\u5947\u6CE2\u86CB" ||
                                           row.label == "\u5947\u7279\u7684\u6069\u8D0A\u5947\u6CE2\u86CB"))
                    return row.label == "\u5947\u7279\u7684\u6069\u8D5E\u5947\u6CE2\u86CB"
                               ? "\u7A00\u6709\u7684\u6069\u8D5E\u5947\u6CE2\u86CB"
                               : "\u7A00\u6709\u7684\u6069\u8D0A\u5947\u6CE2\u86CB";
                if (resource == 550019 && (row.label == "\u5947\u7279\u7684\u4E30\u58E4\u5947\u6CE2\u86CB" ||
                                           row.label == "\u5947\u7279\u7684\u8C50\u58E4\u5947\u6CE2\u86CB"))
                    return row.label == "\u5947\u7279\u7684\u4E30\u58E4\u5947\u6CE2\u86CB"
                               ? "\u7A00\u6709\u7684\u4E30\u58E4\u5947\u6CE2\u86CB"
                               : "\u7A00\u6709\u7684\u8C50\u58E4\u5947\u6CE2\u86CB";
            }
        }
        return std::string(name.empty() ? TrimEgg(row.label) : name);
    }
    std::map<int, std::pair<std::string, Info>> spawners;
    std::vector<int> keys;
    size_t cursor{};
    bool ready{}, degraded{};
    void step(Runtime &r) {
        if (ready)
            return;
        if (keys.empty())
            keys = TableIds(r, EggTable);
        const auto deadline = Clock::now() + 350us;
        for (int n = 0; cursor < keys.size() && n < 10 && (n == 0 || Clock::now() < deadline); ++n) {
            int id = keys[cursor++];
            try {
                auto *item = TableRow(r, EggTable, EggRow, id);
                if (!item || Get<int>(r, item, "get_id") != id) {
                    degraded = true;
                    continue;
                }
                int resource = Get<int>(r, item, "get_worldItemId");
                if (resource <= 0 && id != 20101001 && id != 30101001 && id != 20201001 && id != 30201001)
                    continue;
                Info info;
                try {
                    info.name = Name(r, item);
                } catch (const std::exception &) {
                }
                if (id == 20101001 || id == 30101001 || id == 20201001 || id == 30201001)
                    regionalNames[id] = info.name;
                if (resource <= 0)
                    continue;
                try {
                    info.rarity = Get<int>(r, item, "get_rarity");
                    info.element = Get<int>(r, item, "get_element");
                } catch (const std::exception &) {
                }
                auto [it, added] = items.try_emplace(resource, info);
                if (!added)
                    it->second.intersect(info);
            } catch (const std::exception &) {
                degraded = true;
            }
        }
        ready = cursor == keys.size();
        if (keys.empty())
            degraded = true;
    }
    void describe(Runtime &r, Row &row) {
        if (row.key.spawn <= 0)
            return;
        if (auto it = spawners.find(row.key.spawn); it != spawners.end()) {
            row.label = it->second.first;
            row.info = it->second.second;
            return;
        }
        auto *sp = TableRow(r, SpawnerTable, SpawnerRow, row.key.spawn);
        if (!sp || Get<int>(r, sp, "get_id") != row.key.spawn)
            return;
        try {
            row.label = Name(r, sp);
        } catch (const std::exception &) {
        }
        int resource = Get<int>(r, sp, "get_resourceId");
        auto found = items.find(resource);
        if (found != items.end())
            row.info = found->second;
        row.label = title(resource, row);
        if (!row.label.empty())
            spawners.emplace(row.key.spawn, std::make_pair(row.label, row.info));
    }
};
struct DisplayRow {
    size_t index{};
    std::string title, rarity, source, location, action;
};
struct DisplayCache {
    std::shared_ptr<const View> view;
    std::string summary;
    std::vector<DisplayRow> rows;
};
struct CompleteStates {
    int done, open;
};
struct Context {
    std::optional<CompleteStates> states;
    explicit Context(const CabbirdHostApiV1 *host) : text(host) {}
    sdk::Localizer text;
    const CabbirdCoreServiceV1 *core{};
    const CabbirdWindowServiceV1 *windows{};
    const CabbirdUiServiceV1 *ui{};
    const CabbirdUnityPlayerServiceV1 *player{};
    const CabbirdUnityPlayerTeleportServiceV1 *teleport{};
    const CabbirdIl2CppServiceV2 *runtime{};
    CabbirdGenerationHandleV1 window{};
    native::Cache metadata;
    std::atomic<std::shared_ptr<const View>> view;
    std::atomic<std::shared_ptr<const Click>> request;
    std::atomic_bool refresh{}, visible{};
    std::atomic<Time> lastDraw{};
    std::atomic<Result> result{Result::None};
    // Render domain, transient list controls.
    DisplayCache display;
    // Update and synchronous Game callback only.
    Identity owner{};
    uint64_t epoch{};
    Catalogue catalogue;
    Scan scan;
    Time nextPlayer{}, next{}, nextRemote{}, nextClick{}, nextCheck{}, nextUnits{};
    std::vector<int> recentUnits;
    bool forceUnits{}, forceUnitsDeep{};
    std::optional<Arrival> arrival;
    std::map<int, Miss> misses;
    std::map<int, int> slots;
    Time deepAfter{}, nativeAfter{};
    std::vector<int> lastNative;
    int nativeCount{-1};
    bool nativePartial{};
    int nativeCursor{};
    std::optional<int> kind;

    std::optional<Row> move;
    std::string lastError;
    void clear() {
        view.store(nullptr);
        if (request.exchange(nullptr))
            result = Result::Changed;
        scan = {};
        owner = {};
        move.reset();
        arrival.reset();
        misses.clear();
        slots.clear();
        deepAfter = {};
        nativeAfter = {};
        nativeCursor = 0;
        lastNative.clear();
        nativeCount = -1;
        nativePartial = false;
        if (result == Result::Queued || result == Result::Missing || result == Result::Confirmed ||
            result == Result::Unverified)
            result = Result::None;
        next = {};
        nextCheck = {};
        nextUnits = {};
        recentUnits.clear();
        catalogue.spawners.clear();
        forceUnits = forceUnitsDeep = false;
    }
    // A teleport can briefly hide the scene. Keep only a read-only destination check,
    // never carry a pending teleport or a managed pointer through loading.
    void waitForScene(Time now) {
        auto probe = std::move(arrival);
        clear();
        if (probe && now - probe->sent <= 25s) {
            probe->landed = {};
            probe->checking = false;
            arrival = std::move(probe);
            result = Result::Queued;
        }
    }
    void newScene(int map, const Player &p, Time now) {
        waitForScene(now);
        owner = {map, 0, 0, p.generation, p.entity_id, ++epoch};
        nextRemote = {};
        if (arrival) {
            auto &key = arrival->target.key;
            if (key.map != map || key.generation != p.generation || key.player != p.entity_id) {
                arrival.reset();
                result = Result::Unverified;
            } else
                key.sceneToken = owner.sceneToken;
        }
    }
    void warn(const char *message) {
        if (lastError == message)
            return;
        lastError = message;
        if (core && core->log)
            core->log(core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(lastError));
    }
};

void bindUnits(Runtime &r, Scene &scene) {
    if (!scene.manager)
        return;
    if (auto *field =
            r.TryField(r.Api().v1.il2cpp_object_get_class(scene.manager), "m_AllWorldMapUnits",
                       "System.Collections.Generic.Dictionary<System.Int32,Azur.Gameplay.Units.World.WorldUnit>"))
        scene.units = r.Read<Object *>(scene.manager, field);
}
// GetKiboEggListData(sceneId) returns value-type nodes, not live units.
// Only retain copied IDs. Do not hold the game's list across callbacks.
constexpr auto markClass = "Azur.Gameplay.Table.TDWorldFilterMarkTable";
constexpr auto markList = "System.Collections.Generic.List<Azur.Gameplay.Table.WorldFilterMarkNodeData>";
constexpr auto markNode = "Azur.Gameplay.Table.WorldFilterMarkNodeData";
constexpr auto dynamicRow = "Azur.Gameplay.Table.WorldMapObjCfgData";
constexpr auto completeType = "Azur.Gameplay.World.Service.Map.EObjectCompleteState";
void nativeIds(Context &c, Runtime &r, int sceneId, Time now) {
    if (now < c.nativeAfter)
        return;
    c.lastNative.clear();
    c.nativeCount = -1;
    c.nativePartial = false;
    const auto start = Clock::now();
    try {
        auto *list = Static(r, markClass, "GetKiboEggListData", markList, {kInt}, {&sceneId});
        if (!list) {
            c.nativePartial = true;
            c.nativeAfter = now + 8s;
            return;
        }
        const int count = Get<int>(r, list, "get_Count");
        native::Require(count >= 0, "Invalid map egg count");
        auto deadline = Clock::now() + 1500us;
        // Rotate long lists so a slow first batch cannot permanently exclude later IDs.
        const int first = c.nativeCursor < count ? c.nativeCursor : 0;
        c.nativeCursor = 0;
        for (int n = 0; n < count; ++n) {
            int i = static_cast<int>((static_cast<int64_t>(first) + n) % count);
            if (n >= 192 || (n && Clock::now() >= deadline)) {
                c.nativeCursor = i;
                c.nativePartial = true;
                break;
            }
            auto *node = Ref(r, list, "get_Item", markNode, {kInt}, {&i});
            if (!node)
                continue;
            auto id = r.Read<int>(node, "worldmapId", kInt);
            if (id > 0)
                c.lastNative.push_back(id);
        }
        std::sort(c.lastNative.begin(), c.lastNative.end());
        c.lastNative.erase(std::unique(c.lastNative.begin(), c.lastNative.end()), c.lastNative.end());
        c.nativeCount = static_cast<int>(c.lastNative.size());
    } catch (const std::exception &e) {
        c.lastNative.clear();
        c.nativePartial = true;
        c.warn(e.what());
    }
    c.nativeAfter = now + (c.nativeCount < 0 || Clock::now() - start > 3ms ? 30s : 3s);
}
// Ask the game's normal current-map query only on a cache miss, never remove its data or callbacks.
Candidates collect(Runtime &r, Scene scene, int kind, bool includeUnits, bool ask, bool &partial) {
    Candidates out;
    for (bool reborn : {false, true}) {
        try {
            out.add(CopyIds(r, MapIds(r, scene, kind, reborn)), Candidates::Map);
        } catch (const std::exception &) {
            partial = true;
        }
    }
    auto *cls = r.Api().v1.il2cpp_object_get_class(scene.map);
    try {
        if (auto *list = r.TryMethod(cls, "GetObjectsIdByType", kIds, {kInt, kObjectKind}))
            out.add(CopyIds(r, r.Invoke(list, scene.map, {&scene.id, &kind})), Candidates::City);
    } catch (const std::exception &) {
        partial = true;
    }
    try {
        if (auto *getter = r.TryMethod(cls, "GetCachedRemoteDynamicObjectsIdByType", "@ref", {kInt, kObjectKind})) {
            auto *cache = r.Invoke(getter, scene.map, {&scene.id, &kind});
            auto ids = CopyIds(r, cache);
            out.add(ids, Candidates::Cache);
            if (ask && ids.empty()) {
                auto *query =
                    r.TryMethod(cls, "GetRemoteDynamicObjectsIdByType", "System.Void",
                                {kInt, kObjectKind, "System.Action<System.Collections.Generic.List<System.Int32>>"});
                if (query)
                    r.Invoke(query, scene.map, {&scene.id, &kind, nullptr});
            }
        }
    } catch (const std::exception &) {
        partial = true;
    }
    if (includeUnits) {
        try {
            if (scene.units)
                out.add(CopyIds(r, Ref(r, scene.units, "get_Keys", "@ref")), Candidates::Unit);
            else
                partial = true;
        } catch (const std::exception &) {
            partial = true;
        }
    }
    return out;
}

// Managed references never cross a game callback. Re-read a list slot before relying on it.
Object *entityList(Runtime &r) {
    return Static(r, "Lens.Gameplay.Modules.BigWorld.EntityManager", "GetAllEntities",
                  "System.Collections.Generic.List<Lens.Gameplay.Modules.BigWorld.EntityHandle>");
}
std::optional<std::pair<int, Sight>> sight(Runtime &r, Object *list, int index, int map, int kind) {
    auto *h = Ref(r, list, "get_Item", "Lens.Gameplay.Modules.BigWorld.EntityHandle", {kInt}, {&index});
    if (!h || !Get<bool>(r, h, "IsValid"))
        return {};
    auto *entity = Ref(r, h, "get_entity", "Lens.Gameplay.Modules.BigWorld.Entity");
    auto *data = entity ? r.Ref(entity, "data", "@ref") : nullptr;
    if (!data)
        return {};
    auto *type = r.TryMethod(r.Api().v1.il2cpp_object_get_class(data), "get_worldType", kObjectKind);
    if (!type || r.Value<int>(r.Invoke(type, data), kObjectKind) != kind || Get<int>(r, data, "get_worldId") != map)
        return {};
    int id = Get<int>(r, data, "get_worldMapId");
    auto pos = Get<Point>(r, data, "GetPosition", kVector);
    if (id <= 0 || !usable(pos))
        return {};
    return std::pair{id, Sight{pos, index}};
}
std::optional<Sight> recheck(Runtime &r, int index, int id, int map, int kind) {
    if (index < 0)
        return {};
    auto *list = entityList(r);
    if (!list || index >= Get<int>(r, list, "get_Count"))
        return {};
    auto found = sight(r, list, index, map, kind);
    if (found && found->first == id)
        return found->second;
    return {};
}
void sweep(Runtime &r, Scan &scan, int map, int kind) {
    const auto end = Clock::now() + 350us;
    try {
        auto *list = entityList(r);
        int count = Get<int>(r, list, "get_Count");
        if (scan.limit < 0)
            scan.limit = std::min(count, 4096);
        if (count > 4096 || count < scan.limit)
            scan.entityErrors = true;
        for (int n = 0; n < 16 && scan.offset < std::min(scan.limit, count) && (!n || Clock::now() < end); ++n) {
            int i = scan.offset++;
            try {
                if (auto item = sight(r, list, i, map, kind)) {
                    scan.sightings.insert_or_assign(item->first, item->second);
                    scan.candidates.ids[item->first] |= Candidates::Unit;
                }
            } catch (const std::exception &) {
                scan.entityErrors = true;
            }
        }
        scan.entitiesDone = scan.offset >= std::min(scan.limit, count);
    } catch (const std::exception &) {
        scan.entityErrors = scan.entitiesDone = true;
    }
    scan.pending.partial |= scan.entityErrors;
}
// Resolve only a refresh point referenced by a current object. No historical point enumeration.
Point refreshPoint(Runtime &r, Scene scene, int id, int refresh) {
    if (refresh <= 0) {
        auto *method =
            r.TryMethod(r.Api().v1.il2cpp_object_get_class(scene.map), "GetDynamicRefreshPosId", kInt, {kInt, kInt});
        if (method)
            refresh = r.Value<int>(r.Invoke(method, scene.map, {&scene.id, &id}));
    }
    if (refresh <= 0)
        return {};
    auto *spot = Static(r, "Azur.Gameplay.Table.TDWorldRebornPosTable", "GetData",
                        "Azur.Gameplay.Table.TDWorldRebornPos", {kInt}, {&refresh});
    if (!spot || Get<int>(r, spot, "get_id") != refresh || Get<int>(r, spot, "get_sceneId") != scene.id)
        return {};
    auto *xyz = Ref(r, spot, "get_position", "System.Collections.Generic.List<System.Single>");
    if (!xyz || Get<int>(r, xyz, "get_Count") < 3)
        return {};
    auto at = [&](int i) { return Get<float>(r, xyz, "get_Item", "System.Single", {kInt}, {&i}); };
    return {at(0), at(1), at(2)};
}
std::optional<Evidence> evidenceFor(bool scoped, bool active, bool remote, bool positioned) {
    if (!positioned || (!scoped && !active))
        return {};
    return !active ? Evidence::Candidate : remote ? Evidence::Cache : Evidence::Map;
}
std::optional<Row> resolve(Runtime &r, Scene scene, int kind, int id, unsigned flags, const Identity &owner,
                           std::optional<Sight> seen = {}, const CompleteStates *states = nullptr) {
    bool listed = flags & (Candidates::Map | Candidates::City | Candidates::NativeList);
    auto *unit = Unit(r, scene, id);
    if (unit && r.Read<int>(unit, "ObjectType", kObjectKind) != kind)
        return {};
    // Untyped dynamic IDs are not eggs until the spawner confirms their kind.
    auto readData = [&](bool remote) {
        auto *obj = remote ? Ref(r, scene.map, "GetRemoteDynamicData", dynamicRow, {kInt, kInt}, {&scene.id, &id})
                           : Ref(r, scene.map, "GetDynamicData", dynamicRow, {kInt}, {&id});
        // Missing struct results may still be boxed, with a zero worldMapId.
        return obj && r.Read<int>(obj, "worldMapId", kInt) != 0 ? obj : nullptr;
    };
    Object *data = nullptr;
    if (!unit && !listed && !seen && !(flags & Candidates::Cache)) {
        if (!(flags & Candidates::Dynamic))
            return {};
        data = readData(false);
        if (!data || r.Read<int>(data, "worldMapId", kInt) != id || r.Read<int>(data, "mapId", kInt) != scene.id)
            return {};
        int sp = r.Read<int>(data, "spawnerId", kInt);
        if (sp <= 0)
            return {};
        auto *entry = TableRow(r, SpawnerTable, SpawnerRow, sp);
        if (!entry || Get<int>(r, entry, "get_id") != sp || Get<int>(r, entry, "get_ObjectType", kObjectKind) != kind)
            return {};
        listed = true;
    }
    auto *record = Ref(r, scene.map, "GetServerData", kObjectData, {kInt}, {&id});
    auto rejected = [&](Object *rec) {
        if (!rec)
            return false;
        int map = r.Read<int>(rec, "mapId", kInt);
        return (map > 0 && map != scene.id) || r.Read<bool>(rec, "complete", kBool);
    };
    if (rejected(record))
        return {};
    bool open = false;
    if (states) {
        int state = Get<int>(r, scene.map, "GetObjectCompleteState", completeType, {kInt}, {&id});
        if (state == states->done)
            return {};
        open = state == states->open;
    } else if (Get<bool>(r, scene.map, "IsObjectComplete", kBool, {kInt}, {&id}))
        return {};
    Row row;
    row.key = owner;
    row.key.id = id;
    row.nativeListed = flags & Candidates::NativeList;
    row.nativeOnly = row.nativeListed && !unit && !seen &&
                     !(flags & (Candidates::City | Candidates::Map | Candidates::Cache | Candidates::Dynamic));
    auto finish = [&](Point pos, int spawn, Evidence evidence) -> std::optional<Row> {
        row.key.spawn = spawn;
        row.evidence = evidence;
        row.x = pos.x;
        row.y = pos.y;
        row.z = pos.z;
        if (valid(row))
            return row;
        return {};
    };
    if (unit)
        if (auto live = VisibleEggData(r, unit); live && usable(live->position))
            return finish(live->position, live->spawner, Evidence::Live);
    if (!listed && !seen && !(flags & Candidates::Cache))
        return {};
    if (!data)
        data = readData(false);
    bool remote = false;
    if (!record && !unit && (flags & Candidates::Cache)) {
        record = Ref(r, scene.map, "GetRemoteServerData", kObjectData, {kInt, kInt}, {&scene.id, &id});
        if (rejected(record))
            return {};
        remote = true;
    }
    if (!data && (flags & Candidates::Cache)) {
        data = readData(true);
        if (data)
            remote = true;
    }
    bool scoped = seen.has_value() || (flags & (Candidates::City | Candidates::NativeList)) || remote;
    int spawn = 0;
    Point pos{};
    if (data) {
        int world = r.Read<int>(data, "mapId", kInt);
        if ((world > 0 && world != scene.id) || r.Read<int>(data, "worldMapId", kInt) != id)
            return {};
        scoped |= world == scene.id;
        spawn = r.Read<int>(data, "spawnerId", kInt);
        pos = r.Read<Point>(data, "pos", kVector);
    } else if (listed) {
        if (auto *entry = MapRow(r, scene, id)) {
            scoped = true;
            spawn = Get<int>(r, entry, "get_spawnerId");
            pos = Get<Point>(r, entry, "get_Position", kVector);
        }
    }
    if (seen) {
        row.entitySlot = seen->slot;
        return finish(seen->pos, spawn, Evidence::Live);
    }
    bool active = record && r.Read<bool>(record, "active", kBool);
    if (!record && open && data && scoped) {
        if (auto *method = r.TryMethod(r.Api().v1.il2cpp_object_get_class(scene.map), "IsDynamicObjectActive", kBool,
                                       {kInt, kInt}))
            active = r.Value<bool>(r.Invoke(method, scene.map, {&scene.id, &id}));
    }
    if (record && r.Read<bool>(record, "hasBornPositionSet", kBool)) {
        auto born = r.Read<Point>(record, "bornPosition", kVector);
        if (usable(born))
            pos = born;
    }
    if (!usable(pos) && scene.manager && listed && active) {
        Point created{};
        if (Get<bool>(r, scene.manager, "GetWorldMapCreatePos", kBool, {kInt, "UnityEngine.Vector3&"}, {&id, &created}))
            pos = created;
    }
    if (!usable(pos)) {
        int refresh = 0;
        if (data)
            if (auto *f = r.TryField(r.Api().v1.il2cpp_object_get_class(data), "dynamicRefreshPosId", kInt))
                refresh = r.Read<int>(data, f);
        pos = refreshPoint(r, scene, id, refresh);
        if (usable(pos))
            scoped = true;
        active = false;
    }
    auto source = evidenceFor(scoped, active, remote, usable(pos));
    if (!source)
        return {};
    return finish(pos, spawn, *source);
}
void confirmArrival(Context &c, const Player &p, Time now) {
    auto &scan = c.scan;
    if (c.arrival && c.arrival->checking) {
        auto &probe = *c.arrival;
        const auto &rows = scan.pending.rows;
        bool found = std::any_of(rows.begin(), rows.end(), [&](const Row &row) {
            return row.evidence == Evidence::Live && sameNest(row, probe.target);
        });
        if (!probe.atDestination(p) || (!found && scan.pending.partial))
            c.result = Result::Unverified;
        else if (found)
            c.result = Result::Confirmed;
        else {
            c.misses[probe.target.key.id] = {probe.target, now + 60s};
            c.result = Result::Missing;
        }
        c.arrival.reset();
    }
    std::erase_if(c.misses, [&](auto &item) { return now >= item.second.until; });
    std::erase_if(scan.pending.rows, [&](const Row &row) {
        auto it = c.misses.find(row.key.id);
        if (it == c.misses.end())
            return false;
        if (hidden(row, it->second, now))
            return true;
        c.misses.erase(it);
        return false;
    });
}
void scanStep(Context &c, Runtime &r, Scene scene, const Player &p, int kind, Time now) {
    auto &scan = c.scan;
    if (!scan.active) {
        scan.pending.map = scene.id;
        scan.pending.partial = c.catalogue.degraded;
        nativeIds(c, r, scene.id, now);
        scan.pending.nativeCount = c.nativeCount;
        scan.pending.partial |= c.nativePartial;
        scan.active = true;
        scan.deep = std::exchange(c.forceUnitsDeep, false);
        return;
    }
    if (!scan.collected) {
        scan.collected = true;
        bool ask = now >= c.nextRemote;
        if (ask)
            c.nextRemote = now + 30s;
        const bool full = std::exchange(c.forceUnits, false) || now >= c.nextUnits;
        scan.candidates = collect(r, scene, kind, full, ask, scan.pending.partial);
        if (full)
            c.nextUnits = now + 30s;
        else
            scan.candidates.add(c.recentUnits, Candidates::Unit);
        scan.candidates.add(c.lastNative, Candidates::NativeList);
        return;
    }
    if (scan.deep && !scan.dynamicRead) {
        scan.dynamicRead = true;
        {
            try {
                auto *ids = Ref(r, scene.map, "GetDynamicObjects", kIds);
                if (ids) {
                    auto dynamicIds = CopyIds(r, ids);
                    if (dynamicIds.size() > 2048) {
                        dynamicIds.resize(2048);
                        scan.pending.partial = true;
                    }
                    scan.candidates.add(dynamicIds, Candidates::Dynamic);
                }
            } catch (const std::exception &e) {
                scan.pending.partial = true;
                c.warn(e.what());
            }
        }
        return;
    }
    if (scan.deep && !scan.entitiesDone) {
        sweep(r, scan, scene.id, kind);
        return;
    }
    if (scan.work.empty()) {
        for (auto [id, flags] : scan.candidates.ids)
            scan.work.emplace_back(id, flags);
        if (!scan.work.empty())
            return; // Isolate collection work from row processing.
    }
    const auto deadline = Clock::now() + 350us;
    for (int n = 0; scan.cursor < scan.work.size() && n < 16 && (!n || Clock::now() < deadline); ++n) {
        auto [id, flags] = scan.work[scan.cursor++];
        try {
            std::optional<Sight> seen;
            if (auto it = scan.sightings.find(id); it != scan.sightings.end())
                seen = it->second;
            else if (!scan.deep && c.slots.contains(id))
                seen = recheck(r, c.slots.at(id), id, scene.id, kind);
            auto row = resolve(r, scene, kind, id, flags, c.owner, seen, c.states ? &*c.states : nullptr);
            if (!row)
                continue;
            try {
                c.catalogue.describe(r, *row);
            } catch (const std::exception &) {
                scan.pending.partial = true;
            }
            row->category = classify(row->label, row->info);
            scan.pending.rows.push_back(std::move(*row));
        } catch (const std::exception &e) {
            if (!scan.pending.partial)
                c.warn(e.what());
            scan.pending.partial = true;
        }
    }
    if (scan.cursor < scan.work.size())
        return;
    confirmArrival(c, p, now);
    c.recentUnits.clear();
    c.slots.clear();
    for (auto &row : scan.pending.rows) {
        if (row.evidence == Evidence::Live)
            c.recentUnits.push_back(row.key.id);
        if (row.entitySlot >= 0)
            c.slots[row.key.id] = row.entitySlot;
        row.distance = std::hypot(row.x - p.position[0], row.y - p.position[1], row.z - p.position[2]);
    }
    if (c.result == Result::Missing && c.misses.empty())
        c.result = Result::None;
    c.view.store(std::make_shared<View>(std::move(scan.pending)));
    scan = {};
    c.next = Clock::now() + 8s;
    c.nextCheck = Clock::now() + 1s;
}

CabbirdStatusV1 CABBIRD_CALL readScene(void *raw, const CabbirdIl2CppApiV2 *api) noexcept {
    auto &c = *static_cast<Context *>(raw);
    try {
        const auto now = Clock::now();
        Player p = ReadPlayer(c.player);
        if (!api || !PlayerValid(p)) {
            c.waitForScene(now);
            c.refresh = false;
            c.next = now + 160ms;
            return sdk::Ok();
        }
        Runtime r(*api, &c.metadata);
        auto scene = CurrentScene(r);
        if (scene.id <= 0) {
            c.waitForScene(now);
            c.refresh = false;
            c.next = now + 400ms;
            return sdk::Ok();
        }
        if (c.owner.map != scene.id || c.owner.generation != p.generation || c.owner.player != p.entity_id) {
            c.newScene(scene.id, p, now);
        }
        if (c.arrival && !c.arrival->checking) {
            if (now - c.arrival->sent > 25s) {
                c.arrival.reset();
                c.result = Result::Unverified;
            } else if (c.arrival->ready(p, now)) {
                c.arrival->checking = true;
                c.next = {};
                c.scan = {};
                c.forceUnits = c.forceUnitsDeep = true;
            }
        }
        if (c.refresh.exchange(false)) {
            c.misses.clear();
            if (now >= c.deepAfter && !(c.scan.active && c.scan.deep)) {
                c.forceUnitsDeep = true;
                c.deepAfter = now + 5s;
            }
            if (c.scan.active && c.scan.deep)
                return sdk::Ok();
            c.next = {};
            c.forceUnits = true;
            c.scan = {};
            if (c.catalogue.degraded)
                c.catalogue = {};
        }
        if (!c.request.load() && !c.scan.active && c.next != Time{} && now < c.next) {
            c.nextCheck = now + 1s;
            return sdk::Ok();
        }
        if (!c.catalogue.ready) {
            try {
                c.catalogue.step(r);
            } catch (const std::exception &e) {
                c.catalogue.ready = c.catalogue.degraded = true;
                c.warn(e.what());
            }
            if (!c.catalogue.ready)
                return sdk::Ok();
        }
        bindUnits(r, scene);
        if (!c.kind) {
            c.kind = r.Enum(kObjectKind, "KiboEgg");
            try {
                if (r.TryMethod(r.Api().v1.il2cpp_object_get_class(scene.map), "GetObjectCompleteState", completeType,
                                {kInt}))
                    c.states = CompleteStates{r.Enum(completeType, "Complete"), r.Enum(completeType, "UnComplete")};
            } catch (const std::exception &e) {
                c.warn(e.what());
            }
        }
        int kind = *c.kind;
        if (auto click = c.request.exchange(nullptr)) {
            c.arrival.reset();
            if (now - click->at < 1500ms && now >= c.nextClick) {
                bool partial = false;
                const auto sources = collect(r, scene, kind, false, false, partial);
                int id = click->row.key.id;
                auto seen = recheck(r, click->row.entitySlot, id, scene.id, kind);
                unsigned flags = sources.source(id);
                if (click->row.nativeListed && std::binary_search(c.lastNative.begin(), c.lastNative.end(), id))
                    flags |= Candidates::NativeList;
                // A deep-only result must still pass the dynamic type and scene checks on click.
                if (!flags && !seen)
                    flags = Candidates::Dynamic;
                auto target = resolve(r, scene, kind, id, flags, c.owner, seen, c.states ? &*c.states : nullptr);
                if (auto it = c.misses.find(id); target && it != c.misses.end() && hidden(*target, it->second, now))
                    target.reset();
                if (target && sameTarget(click->row, *target))
                    c.move = std::move(*target);
            }
            if (!c.move)
                c.result = Result::Changed;
            c.next = {};
            c.scan = {};
            return sdk::Ok();
        }
        scanStep(c, r, scene, p, kind, now);
        if (c.result == Result::Error)
            c.result = Result::None;
        return sdk::Ok();
    } catch (const std::exception &e) {
        try {
            c.warn(e.what());
        } catch (...) {
        }
    } catch (...) {
    }
    return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
}
void CABBIRD_CALL update(void *raw, double) noexcept {
    auto &c = *static_cast<Context *>(raw);
    try {
        auto now = Clock::now();
        if (!c.visible.load() || now - c.lastDraw.load() > 2s) {
            if (c.owner.map || c.request.load() || c.arrival)
                c.clear();
            return;
        }
        // Keep the short-lived player snapshot current while the list is open.
        if (now >= c.nextPlayer) {
            ReadPlayer(c.player);
            c.nextPlayer = now + 160ms;
        }
        if (!c.request.load() && !c.refresh.load()) {
            if (!c.owner.map && now < c.next)
                return;
            if (c.owner.map && !c.scan.active && c.next != Time{} && now < c.next && now < c.nextCheck)
                return;
        }
        if (!Succeeded(c.runtime->with_runtime_v2(c.runtime->user, readScene, &c))) {
            c.clear();
            c.next = now + 2s;
            c.refresh = false;
            c.result = Result::Error;
            return;
        }
        if (auto row = std::exchange(c.move, {})) {
            auto p = ReadPlayer(c.player);
            if (!c.visible.load() || !PlayerValid(p) || p.generation != row->key.generation ||
                p.entity_id != row->key.player) {
                c.result = Result::Changed;
                return;
            }
            CabbirdUnityPlayerWriteRequestV1 req{sizeof(req)};
            req.entity_id = p.entity_id;
            req.position[0] = row->x;
            req.position[1] = row->y;
            req.position[2] = row->z;
            c.nextClick = Clock::now() + 1200ms;
            bool sent = Succeeded(c.teleport->teleport(c.teleport->user, &req));
            if (sent)
                c.arrival = Arrival{*row, Clock::now()};
            c.result = sent ? Result::Queued : Result::Refused;
        }
    } catch (...) {
        c.clear();
        c.result = Result::Error;
    }
}
void prepareDisplay(Context &c, const std::shared_ptr<const View> &view) {
    auto &d = c.display;
    if (d.view == view)
        return;
    auto &t = c.text;
    d.view.reset();
    d.rows.clear();
    auto teleport = t.Text("teleport", "Teleport"), unknown = t.Text("unknown", "Unknown");
    auto onsite = t.Text("onsite", "Live"), mapped = t.Text("map", "Map record"), cache = t.Text("cache", "Cached");
    size_t live{}, cached{}, extra{};
    for (size_t i = 0; i < view->rows.size(); ++i) {
        auto &row = view->rows[i];
        bool seen = row.evidence == Evidence::Live;
        live += seen;
        extra += row.nativeOnly;
        cached += row.evidence == Evidence::Cache;
        auto title = row.label.empty() ? row.info.name : row.label;
        if (title.empty())
            title = unknown;
        if (row.nativeOnly)
            title += " " + t.Text("native.extra", "[Native only]");
        d.rows.push_back({i, title + "\n#" + std::to_string(row.key.id),
                          row.info.rarity > 0 ? std::to_string(row.info.rarity) : unknown,
                          seen                                  ? onsite
                          : row.evidence == Evidence::Candidate ? t.Text("candidate", "Possible egg")
                          : row.evidence == Evidence::Cache     ? cache
                                                                : mapped,
                          std::string(seen ? "" : "~") + Number(row.distance, 0) + " m\n" + Number(row.x, 1) + ", " +
                              Number(row.y, 1) + ", " + Number(row.z, 1),
                          teleport + "##egg-" + std::to_string(view->map) + "-" + std::to_string(row.key.id)});
    }
    std::sort(d.rows.begin(), d.rows.end(),
              [&](const auto &a, const auto &b) { return before(view->rows[a.index], view->rows[b.index]); });
    d.summary = Format(
        t, "summary", "Map {0}   Entries {1}   Live {2}   Cached {3}",
        {std::to_string(view->map), std::to_string(d.rows.size()), std::to_string(live), std::to_string(cached)});
    d.summary +=
        "   " + Format(t, "native.summary", "Native IDs {0}   Added {1}",
                       {view->nativeCount < 0 ? "-" : std::to_string(view->nativeCount), std::to_string(extra)});
    d.view = view;
}
void render(Context &c) {
    const auto &u = *c.ui;
    auto line = [&](std::string_view s) { u.text(u.user, StringView(s)); };
    auto &t = c.text;
    if (u.button(u.user, StringView(t.Text("refresh", "Rescan")), 0, 0)) {
        c.result = Result::None;
        c.refresh = true;
    }
    auto view = c.view.load();
    auto result = c.result.load();
    if (result == Result::Changed)
        line(t.Text("expired", "Target changed or unavailable. Select again."));
    if (result == Result::Refused)
        line(t.Text("refused", "Teleport request declined"));
    if (result == Result::Queued)
        line(t.Text("queued", "Teleport requested. Check the egg before picking it up."));
    if (result == Result::Confirmed)
        line(t.Text("confirmed", "Egg seen at destination"));
    if (result == Result::Missing)
        line(t.Text("missing", "No egg seen on arrival. Hidden for 60 seconds. Rescan to retry."));
    if (result == Result::Unverified)
        line(t.Text("uncertain", "Arrival not verified. No entry hidden."));
    if (result == Result::Reading)
        line(t.Text("verify", "Checking egg location..."));
    if (!view) {
        line(result == Result::Error ? t.Text("error", "Map unavailable. Retrying.")
                                     : t.Text("waiting", "Return to the open world to scan"));
        return;
    }
    prepareDisplay(c, view);
    line(c.display.summary);
    if (view->partial)
        line(t.Text("partial", "Some sources are unavailable. Results may be incomplete."));
    if (c.display.rows.empty()) {
        line(t.Text("empty", "No matching eggs in the available data"));
        return;
    }
    u.separator(u.user);
    if (!u.begin_table(u.user, StringView("egg-list"), 5, CABBIRD_UI_TABLE_V1_SIZING_STRETCH_PROP, 0, 0))
        return;
    struct Finish {
        const CabbirdUiServiceV1 &ui;
        ~Finish() { ui.end_table(ui.user); }
    } finish{u};
    auto cell = [&](std::string_view s) {
        u.table_next_column(u.user);
        if (u.text_wrapped)
            u.text_wrapped(u.user, StringView(s));
        else
            line(s);
    };
    u.table_next_row(u.user);
    cell(t.Text("name", "Egg / ID"));
    cell(t.Text("rarity", "Rarity"));
    cell(t.Text("source", "Evidence"));
    cell(t.Text("location", "Distance / XYZ"));
    cell(t.Text("action", "Action"));
    for (const auto &item : c.display.rows) {
        const auto &row = view->rows[item.index];
        u.table_next_row(u.user);
        cell(item.title);
        cell(item.rarity);
        cell(item.source);
        cell(item.location);
        u.table_next_column(u.user);
        if (u.button_enabled(u.user, StringView(item.action), 0, 0, c.result.load() != Result::Reading)) {
            auto click = std::make_shared<Click>(Click{row, Clock::now()});
            c.result = Result::Reading;
            c.request.store(std::move(click));
        }
    }
}
void CABBIRD_CALL draw(void *raw, const CabbirdUiServiceV1 *) noexcept {
    auto &c = *static_cast<Context *>(raw);
    try {
        CabbirdWindowStateV1 state{sizeof(state)};
        if (!Succeeded(c.windows->state(c.windows->user, c.window, &state)) || !state.open) {
            c.visible = false;
            return;
        }
        int visible{};
        if (!Succeeded(c.windows->begin(c.windows->user, c.window, 0, &visible))) {
            c.visible = false;
            return;
        }
        struct End {
            Context &c;
            ~End() { c.windows->end(c.windows->user, c.window); }
        } end{c};
        c.visible = visible != 0;
        if (visible) {
            c.lastDraw = Clock::now();
            render(c);
        }
    } catch (...) {
        c.visible = false;
    }
}
CabbirdStatusV1 CABBIRD_CALL load(const CabbirdHostApiV1 *host, void **output) noexcept {
    if (!host || !output)
        return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        c->core = Query<CabbirdCoreServiceV1>(host, CABBIRD_CORE_SERVICE_V1_ID);
        // Newer SDKs append optional UI controls. Only require the prefix read by render().
        c->ui = sdk::Host(host).Query<CabbirdUiServiceV1>(CABBIRD_UI_SERVICE_V1_ID).get();
        constexpr auto uiBytes = offsetof(CabbirdUiServiceV1, text_wrapped) + sizeof(CabbirdUiServiceV1::text_wrapped);
        if (!c->ui || c->ui->struct_size < uiBytes)
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        c->windows = Query<CabbirdWindowServiceV1>(host, CABBIRD_WINDOW_SERVICE_V1_ID);
        c->player = Query<CabbirdUnityPlayerServiceV1>(host, CABBIRD_UNITY_PLAYER_SERVICE_V1_ID);
        c->teleport = Query<CabbirdUnityPlayerTeleportServiceV1>(host, CABBIRD_UNITY_PLAYER_TELEPORT_SERVICE_V1_ID);
        c->runtime = sdk::Host(host).Query<CabbirdIl2CppServiceV2>(CABBIRD_IL2CPP_SERVICE_V2_ID, 2).get();
        if (!c->runtime || c->runtime->struct_size < sizeof(*c->runtime) || !c->runtime->with_runtime_v2 ||
            !c->player || !c->player->snapshot || !c->teleport || !c->teleport->teleport || !c->windows ||
            !c->windows->state || !c->windows->begin || !c->windows->end || !c->windows->register_window ||
            !c->windows->release_window || !c->ui->button_enabled || !c->ui->begin_table || !c->ui->table_next_column ||
            !c->ui->table_next_row || !c->ui->end_table || !c->ui->text || !c->ui->button || !c->ui->separator)
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        *output = c.release();
        return sdk::Ok();
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}
CabbirdStatusV1 CABBIRD_CALL start(void *raw) noexcept {
    auto &c = *static_cast<Context *>(raw);
    try {
        const auto title = c.text.Text("window.title", "Kibo Egg Scanner");
        CabbirdWindowSpecV1 spec{};
        spec.struct_size = sizeof(spec);
        spec.id = StringView(Id);
        spec.title = StringView(title);
        spec.initial_width = 930;
        spec.initial_height = 540;
        spec.minimum_width = 520;
        spec.minimum_height = 230;
        spec.maximum_width = 1900;
        spec.maximum_height = 1200;
        spec.default_open = 1;
        return c.windows->register_window(c.windows->user, &spec, &c.window);
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}
CabbirdStatusV1 CABBIRD_CALL stop(void *raw, uint32_t) noexcept {
    auto &c = *static_cast<Context *>(raw);
    if (!c.window.id)
        return sdk::Ok();
    const auto status = c.windows->release_window(c.windows->user, c.window);
    return status.code == CABBIRD_STATUS_V1_NOT_FOUND ? sdk::Ok() : status;
}
void CABBIRD_CALL unload(void *raw) noexcept { delete static_cast<Context *>(raw); }
} // namespace
CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1 *d) {
    if (!d || d->struct_size < sizeof(*d))
        return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *d = {sizeof(*d),
          CABBIRD_PLUGIN_API_V1_MAJOR,
          CABBIRD_PLUGIN_API_V1_MINOR,
          StringView(Id),
          StringView("Kibo Egg Scanner"),
          StringView("mowuwuwu"),
          StringView("1.6.0"),
          load,
          start,
          stop,
          unload,
          update,
          draw};
    return sdk::Ok();
}
