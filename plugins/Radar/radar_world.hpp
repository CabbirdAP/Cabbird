#pragma once

#include "radar_data.hpp"
#include "radar_catalog.hpp"
#include "cabbird/plugin_support/world_hud_data.hpp"

#include <set>
#include <tuple>
#include <unordered_set>

namespace radar {
namespace managed = cabbird::plugins::world_hud;

// A permanent goal must have positive unfinished evidence. A placement in
// the map table, on its own, does not say anything about the player's progress.
constexpr bool PermanentGoal(CategoryId category) {
    return (category >= CategoryId::chest && category <= CategoryId::challenge) || category == CategoryId::photo;
}

// A puzzle prop can remain in the scene after solving it. Only an explicit
// unfinished state can make it a target. Collectibles can be live objects.
constexpr bool RequiresOpenState(CategoryId category) {
    return (category >= CategoryId::puzzle && category <= CategoryId::challenge) || category == CategoryId::photo;
}

constexpr std::uint64_t LayerBit(CategoryId category) {
    return std::uint64_t{1} << static_cast<unsigned>(category);
}
constexpr auto kWorldLayers = (LayerBit(CategoryId::tracked) - LayerBit(CategoryId::special)) |
    LayerBit(CategoryId::photo);

// The same scene object can be in a published view and an older, unfinished
// scan. Keep positive completion evidence for this world only, never absence.
class CompletedGoals {
    std::unordered_set<std::uint64_t> ids_;
public:
    void Clear() { ids_.clear(); }
    void Complete(CategoryId kind, std::uint64_t id) {
        if (PermanentGoal(kind) && id) ids_.insert(id);
    }
    bool Contains(CategoryId kind, std::uint64_t id) const {
        return PermanentGoal(kind) && ids_.contains(id);
    }
    void Prune(std::vector<WorldTarget>& targets) const {
        if (!ids_.empty()) std::erase_if(targets, [&](const auto& row) { return Contains(row.category, row.id); });
    }
};

constexpr bool ScanLayer(std::uint64_t mask, CategoryId category) {
    if (category == CategoryId::challenge) return mask & (LayerBit(category) | LayerBit(CategoryId::photo));
    return mask & LayerBit(category);
}

class WorldReader {
    using Runtime = managed::Runtime;
    using Object = managed::Object;
    using Point = managed::Point;
    using Clock = managed::Clock;
    using Scene = managed::Scene;

    static constexpr auto kMapManager = "Azur.Gameplay.MapManager.MapManager";
    static constexpr auto kMapNode = "Lens.Gameplay.UI.MapNodeBase";
    static constexpr auto kMapNodes = "System.Collections.Generic.List<Lens.Gameplay.UI.MapNodeBase>";
    static constexpr auto kSpawner = "Azur.Gameplay.Table.TDWorldSpawner";
    static constexpr auto kSpawnerTable = "Azur.Gameplay.Table.TDWorldSpawnerTable";
    static constexpr auto kBookStore = "Lens.Gameplay.UI.LibraryBookStore";
    static constexpr auto kDynamic = "Azur.Gameplay.Table.WorldMapObjCfgData";
    struct Kind { std::string_view name; CategoryId group; };
    static constexpr std::array kinds{
        Kind{"KiboEgg", CategoryId::egg}, Kind{"Chest", CategoryId::chest}, Kind{"ChestWooden", CategoryId::chest},
        Kind{"ChestSilver", CategoryId::chest}, Kind{"ChestIron", CategoryId::chest}, Kind{"ChestGold", CategoryId::chest},
        Kind{"ChestEnemies", CategoryId::chest}, Kind{"PuzzleChestItem", CategoryId::chest},
        Kind{"Oculus", CategoryId::astraxiom}, Kind{"PuzzleItem", CategoryId::puzzle},
        Kind{"PetPuzzleAttrItem", CategoryId::puzzle}, Kind{"PetPuzzleTalkItem", CategoryId::puzzle},
        Kind{"RepairItem", CategoryId::repair}, Kind{"RepairVehicleItem", CategoryId::repair},
        Kind{"Wumi", CategoryId::wumi}, Kind{"Playable", CategoryId::challenge}, Kind{"Item", CategoryId::book},
    };
public:
    std::int32_t scene{};
    std::vector<WorldTarget> ready;
    std::string completionStatus;
    std::string_view lastSlice{"scene"};
    MapCatalog catalog;

    bool HasSoloOwner() const { return scene > 0 && identity_.owner != 0; }
    WorldIdentity Identity() const { return identity_; }

    std::vector<WorldTarget> VisibleTargets() const {
        // Completion can arrive mid-scan, before the next swap or active
        // review. Apply it to the new snapshot without moving the review cursor.
        std::vector<WorldTarget> targets;
        targets.reserve(ready.size() + localEggs_.marks.size());
        targets.insert(targets.end(), ready.begin(), ready.end());
        completed_.Prune(targets);
        targets.insert(targets.end(), localEggs_.marks.begin(), localEggs_.marks.end());
        return targets;
    }

    void Step(const CabbirdIl2CppApiV2& api, Clock::time_point now, std::uint64_t mask, const Watchlist* watch) {
        lastSlice = "scene";
        const auto deadline = now + std::chrono::microseconds(650);
        Runtime r(api, &metadata_);
        auto* world = managed::Static(r, managed::kWorld, "get_Instance", managed::kWorld);
        if (!world || !managed::Get<bool>(r, world, "get_inGame")) {
            lastSlice = "out-of-game";
            identity_ = {};
            memory_.UpdateWorld(identity_);
            Reset(0);
            return;
        }
        auto* proxy = managed::Static(r, managed::kWorld, "get_proxyCenter", "Azur.Gameplay.World.Proxy.ProxyManager");
        constexpr auto worldType = "Azur.Gameplay.World.Proxy.EWorldType";
        if (!proxy || !managed::Get<bool>(r, proxy, "get_worldStarted") ||
            managed::Get<std::int32_t>(r, proxy, "get_curWorldType", worldType) != r.Enum(worldType, "World")) {
            lastSlice = "world-not-started";
            Reset(0);
            return;
        }
        auto* service = managed::Static(r, managed::kWorld, "get_service", "Azur.Gameplay.World.Service.SceneService");
        auto* map = service ? r.Ref(service, "map", "Azur.Gameplay.World.Service.Map.MapService") : nullptr;
        const auto current = managed::Get<std::int32_t>(r, world, "get_CurWorldId");
        if (!current || !service || !managed::Get<bool>(r, service, "get_inScene") ||
            !map || !managed::Get<bool>(r, map, "get_IsScenePrepared")) {
            lastSlice = "scene-not-ready";
            Reset(0);
            return;
        }

        constexpr auto sceneMode = "Protocal.Cs.SceneMode";
        const auto mode = managed::Get<std::int32_t>(r, world, "get_OnlineMode", sceneMode);
        // Solo zones have no peer owner/channel. Never reuse cached positions in a shared world.
        const bool solo = mode == r.Enum(sceneMode, "SceneModeSingleWorld");
        std::uint64_t owner{};
        if (solo) {
            constexpr auto playerManager = "Azur.Gameplay.PlayerModule.PlayerManager";
            auto* players = managed::Static(r, managed::kWorld, "get_playerMgr", playerManager);
            if (players) owner = managed::Get<std::uint32_t>(r, players, "get_myPlayerId");
        }
        const WorldIdentity identity{owner, 0};
        if (identity != identity_) {
            identity_ = identity;
            memory_.UpdateWorld(identity);
            Reset(0);
        }
        if (current != scene) Reset(current);
        const bool showEggs = ScanLayer(mask, CategoryId::egg);
        if (!showEggs && eggsEnabled_) {
            localEggs_ = {};
            const auto isEgg = [](const auto& row) { return row.category == CategoryId::egg; };
            std::erase_if(ready, isEgg);
            std::erase_if(pending_, isEgg);
            std::erase_if(seen_, [](const auto& key) { return std::get<0>(key) == CategoryId::egg; });
        }
        eggsEnabled_ = showEggs;
        if (mask & ~lastMask_) next_ = {};
        lastMask_ = mask;
        // Validate ownership on every tick, but do not run overdue reviews,
        // enumeration and map projection together on the first resumed frame.
        const auto gap = now - lastPoll_;
        const bool resumed = lastPoll_ != Clock::time_point{} && gap >= std::chrono::milliseconds(400);
        lastPoll_ = resumed ? Clock::time_point{} : now;
        if (resumed || Clock::now() >= deadline) return;
        if (now >= nextCheck_ && (!ready.empty() || !localEggs_.marks.empty())) {
            lastSlice = "active";
            RefreshActive(r, map, deadline);
            nextCheck_ = now + std::chrono::milliseconds(55);
            if (Clock::now() >= deadline) return;
        }
        if (now < next_) {
            lastSlice = "catalog";
            catalog.Step(r, Scene{scene, map, nullptr}, mask & ~kWorldLayers, watch, deadline);
            lastSlice = catalog.lastLayer;
            // The map and the existing catalog get first use of the slice.
            if (showEggs && now >= localEggs_.next && Clock::now() < deadline) {
                lastSlice = "visible-eggs";
                try {
                    ScanVisibleEggs(r, map, now, deadline);
                } catch (const std::runtime_error& error) {
                    // Optional unit enumeration must not reset every map layer.
                    localEggs_ = {};
                    localEggs_.next = now + kUnitInterval;
                    if (eggError_ != error.what()) {
                        eggError_ = error.what();
                        completionStatus = "Radar: loaded_egg_error=" + eggError_;
                    }
                }
            }
            return;
        }

        int budget = 12;
        if (phase_ == 0 && !ScanLayer(mask, CategoryId::special)) {
            pending_.clear();
            phase_ = 1;
            cursor_ = 0;
        }
        if (phase_ == 0) {
            lastSlice = "special";
            auto* maps = managed::Static(r, managed::kWorld, "get_MapMgr", kMapManager);
            auto mutableScene = scene;
            bool bigMap = true;
            auto* nodes = maps ? managed::Ref(r, maps, "GetAllSpecialPetNode", kMapNodes,
                {managed::kInt, managed::kBool}, {&mutableScene, &bigMap}) : nullptr;
            if (nodes && !Visit(r, nodes, kMapNode, budget, deadline, [&](Object* node) { ReadSpecial(r, node); })) return;
            if (nodes) {
                memory_.Remember(scene, pending_);
                std::erase_if(ready, [](const WorldTarget& mark) { return mark.category == CategoryId::special; });
                ready.insert(ready.end(), pending_.begin(), pending_.end());
            } else {
                pending_ = memory_.Restore(scene);
            }
            ++phase_;
            cursor_ = 0;
            if (!budget || Clock::now() >= deadline) return;
        }
        const Scene currentScene{scene, map, managed::Static(r, managed::kWorld, "get_WorldMapMgr",
                                                         "Azur.Gameplay.World.WorldMapMgr")};
        Object* mapManager{};
        Object* serverMap{};
        while (phase_ <= kinds.size() && budget && Clock::now() < deadline) {
            const auto& kind = kinds[phase_ - 1];
            const auto group = dynamic_ && kind.group == CategoryId::chest && kind.name != "PuzzleChestItem"
                ? CategoryId::daily : kind.group;
            if (!ScanLayer(mask, group)) {
                AdvanceLayer(kind);
                continue;
            }
            lastSlice = kind.name;
            if (ids_.empty() && !cursor_) {
                const auto value = r.Enum(managed::kObjectKind, kind.name);
                ids_ = group == CategoryId::egg ? managed::EggMapIds(r, currentScene, value, dynamic_)
                                                : managed::CopyIds(r, managed::MapIds(r, currentScene, value, dynamic_));
                --budget;
                if (!ids_.empty() && (!budget || Clock::now() >= deadline)) return;
            }
            Object* plays{};
            if (!dynamic_ && kind.group == CategoryId::challenge && !ids_.empty())
                plays = FinishedPlays(r);
            // If resolving the store used up this slice, advance one row anyway.
            const auto first = cursor_;
            while (cursor_ < ids_.size() && budget && (first == cursor_ || Clock::now() < deadline)) {
                --budget;
                const auto id = ids_[cursor_++];
                if (id > 0) {
                    if (completed_.Contains(group, id)) { ++progress_.excluded; continue; }
                    if (PermanentGoal(group)) {
                        if (!mapManager) mapManager = managed::Static(r, managed::kWorld, "get_MapMgr", kMapManager);
                        if (!serverMap) serverMap = r.Ref(map, "m_Server", "Azur.Gameplay.World.Service.Map.ServerMap");
                    }
                    ReadObject(r, currentScene, group, id, dynamic_, plays, mapManager, serverMap);
                }
            }
            if (cursor_ < ids_.size()) return;
            AdvanceLayer(kind);
        }
        if (phase_ <= kinds.size()) return;
        completed_.Prune(pending_);
        // Promote a sighting only once its map record is actually published.
        std::erase_if(localEggs_.marks, [&](const auto& row) {
            return seen_.contains({CategoryId::egg, static_cast<std::int32_t>(row.id), 0});
        });
        ready.swap(pending_);
        completionStatus = "Radar: permanent unfinished=" + std::to_string(progress_.shown) +
            " loaded=" + std::to_string(progress_.loaded) + " map_open=" + std::to_string(progress_.mapOpen) +
            " no_data=" + std::to_string(progress_.noData) + " unknown=" + std::to_string(progress_.unknown) + " account_done=" + std::to_string(progress_.account) +
            " node_done=" + std::to_string(progress_.node) + " inactive_or_done=" + std::to_string(progress_.excluded);
        progress_ = {};
        pending_.clear();
        seen_.clear();
        phase_ = cursor_ = 0;
        // Active targets are reviewed separately. Discovery of new placements
        // does not need to enumerate every layer again after only one second.
        next_ = now + std::chrono::seconds(3);
    }

    std::string Progress() const {
        return "Radar: phase=" + std::to_string(phase_) + " cursor=" + std::to_string(cursor_) +
            "/" + std::to_string(ids_.size()) + " ready=" + std::to_string(ready.size()) + catalog.Progress();
    }

    void Reset(std::int32_t current) {
        if (scene != current) catalog = {};
        scene = current;
        completionStatus.clear();
        eggError_.clear();
        completed_.Clear();
        progress_ = {};
        ready = memory_.Restore(scene);
        localEggs_ = {};
        eggsEnabled_ = false;
        pending_.clear();
        seen_.clear();
        ids_.clear();
        phase_ = cursor_ = 0;
        dynamic_ = false;
        next_ = nextCheck_ = lastPoll_ = {};
        review_ = 0;
    }

private:
    std::string eggError_;
    void AdvanceLayer(const Kind& kind) {
        ids_.clear();
        cursor_ = 0;
        if (dynamic_ || kind.group == CategoryId::book) { ++phase_; dynamic_ = false; }
        else dynamic_ = true;
    }

    template<class VisitRow>
    bool Visit(Runtime& r, Object* list, std::string_view element, int& budget, Clock::time_point deadline, VisitRow visit) {
        const auto count = managed::Get<std::int32_t>(r, list, "get_Count");
        const auto first = cursor_;
        while (count > 0 && cursor_ < static_cast<std::size_t>(count) && budget > 0 &&
               (first == cursor_ || Clock::now() < deadline)) {
            --budget;
            auto index = static_cast<std::int32_t>(cursor_++);
            if (auto* row = managed::Ref(r, list, "get_Item", element, {managed::kInt}, {&index})) visit(row);
        }
        return count <= 0 || cursor_ >= static_cast<std::size_t>(count);
    }

    void Push(CategoryId category, std::int32_t id, Point point, std::string name, bool estimated, std::uint32_t member = 0) {
        if (id > 0 && managed::Valid(point) && seen_.emplace(category, id, member).second)
            pending_.push_back({category, static_cast<std::uint64_t>(id), member, point.x, point.y, point.z,
                std::move(name), estimated});
    }

    static std::string String(Runtime& r, Object* value) {
        return value ? r.View().ReadString(value, 128).value_or(std::string{}) : std::string{};
    }

    void ReadSpecial(Runtime& r, Object* node) {
        const auto nodeScene = r.Read<std::int32_t>(node, "sceneId", managed::kInt);
        if (nodeScene > 0 && nodeScene != scene) return;
        const auto id = r.Read<std::int32_t>(node, "id", managed::kInt);
        if (id <= 0) return;
        const auto pet = r.Read<std::int32_t>(node, "param", managed::kInt);
        const auto species = pet > 0 ? static_cast<std::uint32_t>(pet) : 0;
        if (!seen_.emplace(CategoryId::special, id, species).second) return;
        auto point = r.Read<Point>(node, "configPos", managed::kVector);
        const auto placed = [](const Point& p) {
            return managed::Valid(p) && (p.x != 0 || p.y != 0 || p.z != 0);
        };
        const bool missing = !placed(point);
        if (missing) {
            // Only an observed special node can use the current client's
            // matching enemy spawner. A catalog entry is not a sighting.
            const auto object = r.Read<std::int32_t>(node, "worldMapId", managed::kInt);
            auto* row = object > 0 ? managed::MapRow(r, Scene{scene, nullptr, nullptr}, object) : nullptr;
            const auto spawner = row ? managed::Get<int>(r, row, "get_spawnerId") : 0;
            auto* type = spawner > 0 ? managed::TableRow(r, kSpawnerTable, kSpawner, spawner) : nullptr;
            if (type) {
                const auto kind = managed::Get<int>(r, type, "get_objectType");
                if (kind == r.Enum(managed::kObjectKind, "FixedEnemies") ||
                    kind == r.Enum(managed::kObjectKind, "RandomEnemies"))
                    point = managed::Get<Point>(r, row, "get_Position", managed::kVector);
            }
        }
        const bool unplaced = !placed(point);
        if (unplaced) point = {};
        auto name = String(r, r.Ref(node, "name", managed::kString));
        pending_.push_back({CategoryId::special, static_cast<std::uint64_t>(id), species, point.x, point.y, point.z,
            std::move(name), missing && !unplaced, unplaced, 0, species});
    }

    static Object* FinishedPlays(Runtime& r) {
        using namespace managed;
        constexpr auto manager = "Lens.Gameplay.UI.StoreManager";
        constexpr auto store = "Lens.Gameplay.UI.PlayableStore";
        const auto* instance = r.TryMethod(manager, "get_Instance", "@ref", {}, true);
        if (!instance) return nullptr;
        auto* owner = r.Invoke(instance, nullptr);
        auto* dict = owner ? r.Ref(owner, "m_typeDict", "System.Collections.Generic.Dictionary<System.Type,Lens.Gameplay.UI.BaseStore>") : nullptr;
        auto* type = r.SystemType(store);
        if (!dict || !Get<bool>(r,dict,"ContainsKey",kBool,{"System.Type"},{type})) return nullptr;
        auto* value = Ref(r,dict,"get_Item","Lens.Gameplay.UI.BaseStore",{"System.Type"},{type});
        return value && r.TypeName(value) == store ? value : nullptr;
    }

    static Object* LoadedUnits(Runtime& r, Object* manager) {
        if (!manager) return nullptr;
        auto* field = r.TryField(r.Api().v1.il2cpp_object_get_class(manager), "m_AllWorldMapUnits",
            "System.Collections.Generic.Dictionary<System.Int32,Azur.Gameplay.Units.World.WorldUnit>");
        return field ? r.Read<Object*>(manager, field) : nullptr;
    }

    // A loaded egg may precede both typed map lists. Only copy integer keys
    // between slices; always verify the current unit before publishing a mark.
    void ScanVisibleEggs(Runtime& r, Object* map, Clock::time_point now, Clock::time_point deadline) {
        using namespace managed;
        deadline = std::min(deadline, Clock::now() + std::chrono::microseconds(350));
        Scene current{scene, map, Static(r, kWorld, "get_WorldMapMgr", "Azur.Gameplay.World.WorldMapMgr")};
        current.units = LoadedUnits(r, current.manager);
        auto& scan = localEggs_;
        if (!current.units) {
            scan = {};
            scan.next = now + kUnitInterval;
            return;
        }
        if (scan.ids.empty()) scan.ids = CopyIds(r, Ref(r, current.units, "get_Keys", "@ref"));
        const auto kind = r.Enum(kObjectKind, "KiboEgg");
        auto previousCost = Clock::time_point::duration::zero();
        for (int work{}; work < 8 && scan.cursor < scan.ids.size(); ++work) {
            const auto started = Clock::now();
            if (started + previousCost >= deadline) break;
            const auto id = scan.ids[scan.cursor++];
            if (id <= 0) continue;
            const auto egg = ReadWorldEgg(r, current, id, kind, false);
            previousCost = Clock::now() - started;
            if (!egg || !egg->visible) continue;
            const auto same = [id](const WorldTarget& row) {
                return row.category == CategoryId::egg && row.id == static_cast<std::uint64_t>(id);
            };
            if (std::any_of(ready.begin(), ready.end(), same) ||
                std::any_of(scan.marks.begin(), scan.marks.end(), same)) continue;
            const auto p = egg->position;
            if (p.x == 0 && p.y == 0 && p.z == 0) continue;
            scan.marks.push_back({CategoryId::egg, static_cast<std::uint64_t>(id), 0,
                                  p.x, p.y, p.z, SpawnerName(r, egg->spawner)});
        }
        if (scan.cursor == scan.ids.size()) {
            scan.ids.clear();
            scan.cursor = 0;
            scan.next = now + kUnitInterval;
        }
    }

    // Revisit already visible objects in small batches even during a catalog
    // scan. Do not let an older in-progress snapshot resurrect a collected mark.
    void RefreshActive(Runtime& r, Object* map, Clock::time_point deadline) {
        using namespace managed;
        const auto until = std::min(deadline, Clock::now() + std::chrono::microseconds(340));
        Scene current{scene, map, nullptr};
        const auto localChecks = std::min<std::size_t>(localEggs_.marks.size(), ready.empty() ? 12 : 2);
        const auto count = std::min<std::size_t>(ready.size() + localChecks, 12);
        for (std::size_t n = 0; n < count; ++n) {
            if (n && Clock::now() >= until) break;
            const bool local = n < localChecks;
            auto& rows = local ? localEggs_.marks : ready;
            auto& cursor = local ? localEggs_.review : review_;
            if (cursor >= rows.size()) cursor = 0;
            auto& mark = rows[cursor];
            const auto kind = mark.category;
            if (!(PermanentGoal(kind) || kind == CategoryId::daily ||
                  kind == CategoryId::egg)) { ++cursor; continue; }
            auto id = static_cast<std::int32_t>(mark.id);
            bool gone{};
            if (kind == CategoryId::egg) {
                if (!current.manager)
                    current.manager = Static(r, kWorld, "get_WorldMapMgr", "Azur.Gameplay.World.WorldMapMgr");
                if (local && !current.units) current.units = LoadedUnits(r, current.manager);
                // A typed record may arrive while another layer is still being
                // scanned. If the model then unloads, keep that confirmed position.
                const bool listed = !local || seen_.contains({CategoryId::egg, id, 0});
                const auto egg = ReadWorldEgg(r, current, id, r.Enum(kObjectKind, "KiboEgg"), listed);
                if (egg && (egg->position.x != 0 || egg->position.y != 0 || egg->position.z != 0)) {
                    mark.x = egg->position.x; mark.y = egg->position.y; mark.z = egg->position.z;
                    mark.estimated = !egg->visible;
                } else gone = true;
            } else {
                auto* record = Ref(r, map, "GetServerData", kObjectData, {kInt}, {&id});
                const bool complete = completed_.Contains(kind, id) ||
                    (record && r.Read<bool>(record,"complete",kBool)) ||
                    (PermanentGoal(kind) && Get<bool>(r,map,"IsObjectComplete",kBool,{kInt},{&id}));
                if (complete) completed_.Complete(kind, id);
                gone = complete || (record ? !r.Read<bool>(record,"active",kBool) :
                    kind == CategoryId::daily || !Get<bool>(r,map,"IsObjectActive",kBool,{kInt},{&id}));
            }
            if (!gone) { ++cursor; continue; }
            std::erase_if(pending_, [&](const auto& row) {
                return row.category == kind && row.id == mark.id && row.member == mark.member;
            });
            rows.erase(rows.begin() + cursor);
        }
    }

    void ReadObject(Runtime& r, const Scene& current, CategoryId category, std::int32_t id, bool dynamic, Object* plays,
                    Object* mapManager, Object* serverMap) {
        using namespace managed;
        if (category == CategoryId::egg) {
            if (auto egg = ReadWorldEgg(r, current, id, r.Enum(kObjectKind, "KiboEgg"), true))
                Push(category, id, egg->position, SpawnerName(r, egg->spawner), !egg->visible);
            return;
        }
        auto* server = Ref(r, current.map, "GetServerData", kObjectData, {kInt}, {&id});
        const bool permanent = PermanentGoal(category);
        if (category != CategoryId::book) {
            // A daily chest can become active again. Never remember it as a permanent goal.
            if (server && r.Read<bool>(server,"complete",kBool)) {
                completed_.Complete(category, id);
                if (permanent) ++progress_.excluded;
                return;
            }
            if (server ? !r.Read<bool>(server,"active",kBool)
                       : (dynamic || !Get<bool>(r,current.map,"IsObjectActive",kBool,{kInt},{&id}))) {
                if (permanent) ++progress_.excluded;
                return;
            }
            // Only the actual respawn record can retire a daily chest.
            if ((!dynamic || permanent) && Get<bool>(r,current.map,"IsObjectComplete",kBool,{kInt},{&id})) {
                completed_.Complete(category, id);
                if (permanent) ++progress_.excluded;
                return;
            }
        }
        if (permanent) {
            constexpr auto stateType = "Azur.Gameplay.World.Service.Map.EObjectServerCompleteState";
            if (!serverMap || !mapManager) { ++progress_.unknown; return; }
            const auto state = Get<std::int32_t>(r,serverMap,"GetObjectServerCompleteState",stateType,{kInt},{&id});
            if (state == r.Enum(stateType, "Complete") ||
                Get<bool>(r,mapManager,"CheckMapObjectComplete",kBool,{kInt},{&id})) {
                completed_.Complete(category, id);
                ++progress_.account;
                return;
            }
            if (state != r.Enum(stateType, "UnComplete") && (!server || RequiresOpenState(category))) {
                constexpr auto mapState = "Azur.Gameplay.World.Service.Map.EObjectCompleteState";
                const bool noData = state == r.Enum(stateType, "NoData");
                if (noData) ++progress_.noData;
                const auto resolved = Get<int>(r,current.map,"GetObjectCompleteState",mapState,{kInt},{&id});
                if (resolved == r.Enum(mapState, "Complete")) {
                    completed_.Complete(category, id);
                    ++progress_.excluded;
                    return;
                }
                if (resolved == r.Enum(mapState, "UnComplete")) ++progress_.mapOpen;
                else if (RequiresOpenState(category)) { ++progress_.unknown; return; }
                auto* unit = Unit(r, current, id);
                if (unit && Get<int>(r,unit,"get_WorldMapId") == id && !Get<bool>(r,unit,"IsDispose") &&
                    Get<bool>(r,unit,"get_LogicActive") && Get<bool>(r,unit,"get_ViewActive")) {
                    ++progress_.loaded;
                } else {
                    ++progress_.unknown;
                    return;
                }
            }
        }

        Point point{};
        std::int32_t spawnerId{};
        if (dynamic) {
            auto* row = Ref(r, current.map, "GetDynamicData", kDynamic, {kInt}, {&id});
            if (!row || r.Read<std::int32_t>(row, "worldMapId", kInt) != id ||
                r.Read<std::int32_t>(row, "mapId", kInt) != scene) return;
            point = r.Read<Point>(row, "pos", kVector);
            spawnerId = r.Read<std::int32_t>(row, "spawnerId", kInt);
            if (server && r.Read<bool>(server, "hasBornPositionSet", kBool)) point = r.Read<Point>(server, "bornPosition", kVector);
        } else {
            auto* row = MapRow(r, current, id);
            if (!row) return;
            if (category == CategoryId::book) {
                auto book = BookId(String(r, Ref(r, row, "get_interactOverrideParams", kString)));
                if (!book) return;
                const auto options = CopyIds(r, Ref(r, row, "get_interactOptions", kIds));
                // Handbook collection's configured action ID (not an object ID or memory layout).
                constexpr auto kCollectBookAction = 4150;
                if (std::find(options.begin(), options.end(), kCollectBookAction) == options.end()) return;
                auto* store = Static(r, kBookStore, "GetStore", kBookStore);
                if (!store || Get<bool>(r, store, "IsLibraryBookCollect", kBool, {kInt}, {&book})) return;
                spawnerId = Get<std::int32_t>(r, row, "get_spawnerId");
                Push(category, id, Get<Point>(r, row, "get_Position", kVector), SpawnerName(r, spawnerId), false,
                    static_cast<std::uint32_t>(book));
                return;
            }
            if (permanent) {
                bool currentMap = true;
                constexpr auto owner = "Lens.Gameplay.UI.MiniMapTraceNodeOverlayFeature";
                auto* complete = r.TryMethod(owner, "IsTraceWorldMapNodeComplete", kBool, {kMapRow, kInt, kBool}, true);
                if (!complete) complete = r.TryMethod("Lens.Gameplay.UI.ModuleMainMiniMap",
                    "IsTraceWorldMapNodeComplete", kBool, {kMapRow, kInt, kBool}, true);
                if (Get<bool>(r,mapManager,"IsWorldMapNodeComplete",kBool,{kMapRow,kInt,kBool},
                              {r.Payload(row), &id, &currentMap}) ||
                    (complete && r.Value<bool>(r.Invoke(complete, nullptr, {r.Payload(row), &id, &currentMap})))) {
                    completed_.Complete(category, id);
                    ++progress_.node;
                    return;
                }
            }
            if (category == CategoryId::challenge) {
                const auto expand = Get<int>(r, row, "get_expandId");
                if (expand > 0) {
                    auto playId = static_cast<std::uint32_t>(expand);
                    if (Get<bool>(r, mapManager, "CheckMapPlayableIdFinish", kBool, {"System.UInt32"}, {&playId}) ||
                        (plays && Get<bool>(r, plays, "CheckIsCompleted", kBool, {"System.UInt32"}, {&playId}))) {
                        completed_.Complete(category, id);
                        ++progress_.node;
                        return;
                    }
                    auto* playable = TableRow(r, "Azur.Gameplay.Table.TDPlayableTable", "Azur.Gameplay.Table.TDPlayable", expand);
                    if (playable && Get<int>(r, playable, "get_type") == 22) category = CategoryId::photo;
                }
            }
            point = Get<Point>(r, row, "get_Position", kVector);
            spawnerId = Get<std::int32_t>(r, row, "get_spawnerId");
        }
        if (permanent) ++progress_.shown;
        Push(category, id, point, SpawnerName(r, spawnerId), !server);
    }

    std::string SpawnerName(Runtime& r, std::int32_t id) {
        if (id <= 0) return {};
        if (const auto found = names_.find(id); found != names_.end()) return found->second;
        auto* row = managed::TableRow(r, kSpawnerTable, kSpawner, id);
        auto value = row && managed::Get<std::int32_t>(r, row, "get_id") == id ? managed::Name(r, row) : std::string{};
        return names_.emplace(id, std::move(value)).first->second;
    }

    cabbird::plugins::native::Cache metadata_;
    WorldIdentity identity_{};
    SceneMemory memory_;
    CompletedGoals completed_;
    std::map<std::int32_t, std::string> names_;
    struct { unsigned shown{}, unknown{}, account{}, node{}, excluded{}, loaded{}, noData{}, mapOpen{}; } progress_;
    std::set<std::tuple<CategoryId, std::int32_t, std::uint32_t>> seen_;
    std::vector<WorldTarget> pending_;
    static constexpr auto kUnitInterval = std::chrono::milliseconds(2700);
    struct {
        std::vector<std::int32_t> ids;
        std::vector<WorldTarget> marks;
        std::size_t cursor{}, review{};
        Clock::time_point next{};
    } localEggs_;
    std::vector<std::int32_t> ids_;
    std::size_t phase_{}, cursor_{};
    bool dynamic_{}, eggsEnabled_{};
    Clock::time_point next_{}, nextCheck_{}, lastPoll_{};
    std::uint64_t lastMask_{};
    std::size_t review_{};
};

class SpeciesReader {
    static constexpr auto kPet = "Azur.Gameplay.Table.TDPet";
    static constexpr auto kPetTable = "Azur.Gameplay.Table.TDPetTable";
    static constexpr auto kEnemy = "Azur.Gameplay.Table.TDEnemy";
public:
    struct Live { std::uint32_t species{}, trait{}; bool dead{}; };

    Live Inspect(const CabbirdIl2CppApiV2& api, std::uint64_t address) {
        using namespace managed;
        Runtime r(api, &metadata_);
        cabbird::plugins::native::Root data(r, reinterpret_cast<Object*>(static_cast<std::uintptr_t>(address)));
        auto* object = data.Get();
        if (!object) return {};
        const auto type = r.TypeName(object);
        const bool monster = type == "Lens.Gameplay.Modules.BigWorld.MonsterData";
        if (!monster && type != "Lens.Gameplay.Modules.BigWorld.KiBoMonsterData") return {};
        if (!Get<bool>(r, object, "get_isAlive")) return {0, 0, true};
        auto* enemy = Ref(r, object, "get_config", kEnemy);
        if (!enemy || !Get<bool>(r, enemy, "CanCatchPet")) return {};
        const auto id = Get<std::int32_t>(r, enemy, "GetBasePetId");
        if (id <= 0) return {};
        std::uint32_t trait{};
        if (monster) {
            constexpr auto special = "Lens.Gameplay.Modules.BigWorld.EMonsterSpecialType";
            constexpr std::array names{"Color", "Flash", "FlashAndColor", "Colorful", "FlashAndColorful"};
            auto* cls = r.Api().v1.il2cpp_object_get_class(object);
            if (const auto* getSpecial = r.TryMethod(cls, "get_SpecialTypeParam", special)) {
                if (!special_values_) {
                    std::array<std::int32_t, names.size()> values{};
                    for (std::size_t i = 0; i < names.size(); ++i) values[i] = r.Enum(special, names[i]);
                    special_values_ = values;
                }
                const auto value = r.Value<std::int32_t>(r.Invoke(getSpecial, object), special);
                const auto match = std::find(special_values_->begin(), special_values_->end(), value);
                if (match != special_values_->end()) trait = static_cast<std::uint32_t>(match - special_values_->begin() + 1);
            }
        }
        return {static_cast<std::uint32_t>(id), trait};
    }

    std::shared_ptr<const std::vector<Species>> ReadCatalog(const CabbirdIl2CppApiV2& api) {
        using namespace managed;
        Runtime r(api, &metadata_);
        if (ids_.empty()) {
            ids_ = TableIds(r, kPetTable);
            std::erase_if(ids_, [](std::int32_t id) { return id <= 0; });
            if (ids_.empty()) return {};
            std::sort(ids_.begin(), ids_.end());
            rows_.reserve(ids_.size());
            return {};
        }
        const auto deadline = Clock::now() + std::chrono::microseconds(650);
        for (unsigned n{}; n < 16 && cursor_ < ids_.size() && (n == 0 || Clock::now() < deadline); ++n) {
            const auto id = ids_[cursor_++];
            auto* row = TableRow(r, kPetTable, kPet, id);
            if (!row || Get<std::int32_t>(r, row, "get_id") != id) continue;
            auto name = Name(r, row);
            if (name.empty()) continue;
            auto elements = CopyIds(r, Ref(r, row, "get_element", kIds));
            rows_.push_back({static_cast<std::uint32_t>(id), std::move(name), std::move(elements)});
        }
        if (cursor_ < ids_.size()) return {};
        return std::make_shared<const std::vector<Species>>(std::move(rows_));
    }

private:
    cabbird::plugins::native::Cache metadata_;
    std::optional<std::array<std::int32_t, 5>> special_values_;
    std::vector<std::int32_t> ids_;
    std::vector<Species> rows_;
    std::size_t cursor_{};
};
}  // namespace radar
