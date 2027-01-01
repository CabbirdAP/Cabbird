#pragma once

#include "cabbird/plugin_support/automation.hpp"
#include "cabbird/plugin_support/native_runtime.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <unordered_map>

namespace auto_loot {
namespace n = cabbird::plugins::native;

// A collection node is taken in two requests: the break syncs HP 0 and the final step, then the node's
// own update asks the map to complete it. When that second request is lost the server keeps the node at
// HP 0 and not complete, the game refuses its button, and nothing collects it again. This sends the
// completion the game would have sent.
class CollectionFinish final {
    using Object = n::Object;
    static constexpr auto kWorld = "Lens.Gameplay.Modules.Azur.AzurWorld";
    static constexpr auto kService = "Azur.Gameplay.World.Service.SceneService";
    static constexpr auto kMap = "Azur.Gameplay.World.Service.Map.MapService";
    static constexpr auto kManager = "Azur.Gameplay.World.WorldInteract.WorldInteractManager";
    static constexpr auto kInteraction = "Azur.Gameplay.World.WorldInteract.WorldInteractObject";
    static constexpr auto kAction = "Azur.Gameplay.World.WorldInteract.WorldInteractActionBase";
    static constexpr auto kCollection = "Azur.Gameplay.World.WorldInteract.SimpleCollectionAction";
    static constexpr auto kHost = "Azur.Gameplay.World.WorldInteract.WorldInteractHost";
    static constexpr auto kEntity = "Lens.Gameplay.Modules.BigWorld.WorldEntity";
    static constexpr auto kBreakable = "Azur.Gameplay.Units.World.BreakableItem";
    static constexpr auto kComponent = "Lens.Gameplay.Modules.Azur.BreakItemComponent";
    static constexpr auto kInteractType = "Protocal.Cs.WorldObjInteractType";
    // A completion the game has just sent is given this long to be answered.
    static constexpr std::uint64_t kAnswer = 5000;
    // A node the server keeps refusing is asked again ever less often.
    static constexpr std::uint64_t kRetry = 12000;
    static constexpr std::uint64_t kRetryLimit = 300000;
    struct Attempt { std::uint64_t due{}, wait{kRetry}; };

    static Object* Static(n::Runtime& r, const char* type, const char* name, const char* result) {
        return r.Invoke(r.Method(type, name, result, {}, true));
    }
    // HP 0 and the last step on both sides, not complete on the server, and no completion of the game's own to come.
    static bool Stuck(n::Runtime& r, Object* map, Object* action, std::int32_t id) {
        auto* data = r.Invoke(r.Method(kMap, "GetServerData",
            "Azur.Gameplay.World.Service.Map.ObjectServerData", {"System.Int32"}), map, {&id});
        if (!data || r.Read<bool>(data, "complete", "System.Boolean")) return false;
        auto* state = r.FieldBox(data, "stateData", "Azur.Gameplay.World.Service.Map.CommonState.StateData");
        if (!state || r.Read<std::uint32_t>(state, "curHp", "System.UInt32") != 0) return false;
        auto* unit = r.Invoke(r.Method(kCollection, "GetBreakableItem", kBreakable), action);
        if (!unit || r.Value<std::int32_t>(r.Invoke(r.Method(kBreakable, "GetHp", "System.Int32"), unit)) != 0) return false;
        const auto steps = r.Value<std::int32_t>(r.Invoke(r.Method(kBreakable, "GetAllStep", "System.Int32"), unit));
        if (steps <= 0 || r.Read<std::uint32_t>(state, "step", "System.UInt32") < static_cast<std::uint32_t>(steps)) return false;
        // A break in this session sets m_isBreaked; the component then sends the completion itself once the
        // node's drop time has passed and sets m_isRequestDrop. A node loaded already broken has neither.
        auto* component = r.Ref(unit, "m_BreakComponent", kComponent);
        return component && (!r.Read<bool>(component, "m_isBreaked", "System.Boolean") ||
            r.Read<bool>(component, "m_isRequestDrop", "System.Boolean"));
    }
public:
    void Reset() { due_.clear(); scene_ = 0; }
    // True when one completion was sent.
    bool Tick(const CabbirdIl2CppApiV2& api, const CabbirdUnityPlayerSnapshotV1& player, float distance,
              std::uint64_t now) {
        n::Runtime r(api, &cache_);
        auto* world = Static(r, kWorld, "get_Instance", kWorld);
        if (!world) return false;
        const auto city = r.Value<std::int32_t>(r.Invoke(
            r.Method(r.Api().v1.il2cpp_object_get_class(world), "get_CurWorldId", "System.Int32"), world));
        if (city != scene_) { Reset(); scene_ = city; }
        if (city <= 0) return false;
        auto* service = Static(r, kWorld, "get_service", kService);
        auto* map = service ? r.Ref(service, "map", kMap) : nullptr;
        if (!map || !r.Value<bool>(r.Invoke(r.Method(kMap, "get_IsScenePrepared", "System.Boolean"), map))) return false;
        auto* manager = Static(r, kWorld, "get_InteractMgr", kManager);
        if (!manager) return false;
        const auto* getAll = r.Method(kManager, "GetAllWorldInteracts", "System.Void", {
            "System.Collections.Generic.List<Azur.Gameplay.World.WorldInteract.WorldInteractObject>&"});
        // The game clears and fills this ref input list; it does not allocate it.
        Object* list = r.New(r.Api().il2cpp_class_from_type(r.Api().v1.il2cpp_method_get_param(getAll, 0)));
        r.Invoke(getAll, manager, {&list});
        auto* listClass = r.Api().v1.il2cpp_object_get_class(list);
        const auto count = std::min(r.Value<std::int32_t>(
            r.Invoke(r.Method(listClass, "get_Count", "System.Int32"), list)), 4096);
        const auto* item = r.Method(listClass, "get_Item", "@ref", {"System.Int32"});
        for (std::int32_t index{}; index < count; ++index) {
            auto* object = r.Invoke(item, list, {&index});
            if (!object) continue;
            auto* action = r.Invoke(r.Method(kInteraction, "GetAction", kAction), object);
            if (!r.Is(action, r.Class(kCollection))) continue;
            auto* host = r.Invoke(r.Method(kInteraction, "get_Host", kHost), object);
            auto* entity = host ? r.Invoke(r.Method(kHost, "GetWorldEntity", kEntity), host) : nullptr;
            if (!entity) continue;
            auto id = r.Value<std::int32_t>(r.Invoke(r.Method(kEntity, "GetWorldGuid", "System.Int32"), entity));
            if (id <= 0) continue;
            if (!Stuck(r, map, action, id)) { due_.erase(id); continue; }
            const auto [slot, first] = due_.try_emplace(id, Attempt{now + kAnswer});
            if (first || now < slot->second.due) continue;
            const auto point = r.Value<std::array<float, 3>>(r.Invoke(r.Method(kInteraction, "GetWorldPosition",
                "UnityEngine.Vector3"), object), "UnityEngine.Vector3");
            if (!cabbird::plugins::automation::InDistance({point[0], point[1], point[2]}, player, distance)) continue;
            auto entityId = r.Read<std::int32_t>(action, "m_EntityId", "System.Int32");
            if (entityId <= 0) continue;
            // The arguments BreakItemComponent.OnRewardResult passes for a node broken without a tool.
            auto kind = r.Enum(kInteractType, "InteractAttacked");
            bool yes{true}; std::int32_t zero{}; std::uint32_t zeroUnsigned{};
            r.Invoke(r.Method(kMap, "TryInteractObject", "System.Void", {
                "System.Int32", "System.Int32", "System.Boolean", kInteractType, "System.Boolean",
                "Azur.Gameplay.Core.Net.OnNetMsgCallback", "System.Int32", "System.Int32",
                "Protocal.Cs.ExtWorldContext", "System.UInt32", "System.UInt32"}),
                map, {&id, &entityId, &yes, &kind, &yes, nullptr, &zero, &zero, nullptr, &zeroUnsigned, &zeroUnsigned});
            slot->second.due = now + slot->second.wait;
            slot->second.wait = std::min(slot->second.wait * 2, kRetryLimit);
            return true;
        }
        return false;
    }
private:
    n::Cache cache_;
    std::unordered_map<std::int32_t, Attempt> due_;
    std::int32_t scene_{};
};
} // namespace auto_loot
