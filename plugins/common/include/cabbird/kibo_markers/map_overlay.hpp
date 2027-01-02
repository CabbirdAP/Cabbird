// Map markers from z1364525045 / Stars426 (#352), adapted to the JP native runtime.
#pragma once

#include "cabbird/plugin_support/world_hud_data.hpp"
#include "cabbird/map/map_runtime.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

namespace special_kibo_map {
namespace hud = cabbird::plugins::world_hud;
namespace native = cabbird::plugins::native;
using native::Object;
using native::Runtime;
using hud::Get;
using hud::Ref;
using hud::Static;
using hud::kInt;
using hud::kBool;
using hud::kString;
using hud::kVector;
using hud::Point;
using player_teleport::Vec2;
constexpr auto kUnity = "UnityEngine.Object";
constexpr auto kRect = "UnityEngine.RectTransform";
constexpr auto kVector2 = "UnityEngine.Vector2";
constexpr auto kVoid = "System.Void";
constexpr auto kHud = "Lens.Gameplay.Modules.Azur.WorldHud.SpecialMonsterHudManager";
constexpr auto kTargets = "System.Collections.Generic.Dictionary<System.Int32,Lens.Gameplay.Modules.Azur.WorldHud.SpecialMonsterHudManager.MainScreenTipsTarget>";
constexpr auto kMapData = "Lens.Gameplay.UI.Map.MapBuilderData";

struct Target { std::int32_t id; Point point; };

// HUD positions are live. Fill in map-only nodes without drawing a second
// copy of a target when the two sources report the same world-map ID.
inline void AddTarget(std::vector<Target>& targets, std::int32_t id, Point p) {
    if (!hud::Valid(p) || std::ranges::any_of(targets, [=](const Target& item) {
            return (id > 0 && item.id == id) || (item.point.x == p.x && item.point.z == p.z);
        })) return;
    targets.push_back({id, p});
}

inline constexpr std::int32_t kMaxOverlayTargets = 4096;
inline float IconSize(float scale) {
    return scale > 0.f && std::isfinite(scale) ? std::clamp(60.f / scale, 4.f, 256.f) : 0.f;
}
inline std::vector<Target> Targets(Runtime& r, std::int32_t scene, bool& limited) {
    limited = false;
    std::vector<Target> result;
    auto* manager = Static(r, hud::kWorld, "get_SpecialMonsterHudManager", kHud);
    auto* dictionary = manager ? r.Ref(manager, "m_MainScreenTipsTargets", kTargets) : nullptr;
    if (dictionary) {
        auto ids = hud::CopyIds(r, Ref(r, dictionary, "get_Keys", "@ref"));
        if (ids.size() > kMaxOverlayTargets) {
            limited = true;
            ids.resize(kMaxOverlayTargets);
        }
        const auto* lookup = r.Method(kHud, "TryGetMainScreenTipsTarget", kBool, {kInt, "UnityEngine.Vector3&",
            "System.Int32&", "Lens.Gameplay.Modules.Azur.WorldHud.SpecialMonsterHudManager.EMainScreenTipsState&"});
        const auto& api = r.Api();
        auto* stateClass = api.il2cpp_class_from_type(api.v1.il2cpp_method_get_param(lookup, 3));
        std::uint32_t alignment{};
        native::Require(stateClass && api.il2cpp_class_is_enum(stateClass) &&
            api.il2cpp_class_value_size(stateClass, &alignment) == sizeof(std::int32_t), "Special Kibo state layout mismatch");
        for (auto id : ids) {
            Point point{};
            std::int32_t entity{}, state{};
            if (r.Value<bool>(r.Invoke(lookup, manager, {&id, &point, &entity, &state})))
                AddTarget(result, id, point);
        }
    }
    auto* maps = Static(r, hud::kWorld, "get_MapMgr", "Azur.Gameplay.MapManager.MapManager");
    bool big = true;
    auto* nodes = maps ? Ref(r, maps, "GetAllSpecialPetNode", "System.Collections.Generic.List<Lens.Gameplay.UI.MapNodeBase>",
                            {kInt, kBool}, {&scene, &big}) : nullptr;
    if (nodes) {
        const auto count = Get<std::int32_t>(r, nodes, "get_Count");
        native::Require(count >= 0 && count <= 30000, "Special Kibo node count is invalid");
        if (count > kMaxOverlayTargets) limited = true;
        const auto bound = std::min(count, kMaxOverlayTargets);
        for (std::int32_t i{}; i < bound; ++i) {
            auto* node = Ref(r, nodes, "get_Item", "Lens.Gameplay.UI.MapNodeBase", {kInt}, {&i});
            if (!node) continue;
            const auto world = r.Read<std::int32_t>(node, "sceneId", kInt);
            if (world > 0 && world != scene) continue;
            AddTarget(result, r.Read<std::int32_t>(node, "worldMapId", kInt), r.Read<Point>(node, "configPos", kVector));
        }
    }
    return result;
}

inline bool Alive(Runtime& r, Object* object) {
    return object && r.Value<bool>(Static(r, kUnity, "op_Implicit", kBool, {kUnity}, {object}));
}

struct Icon {
    CabbirdIl2CppGCHandleV1 handle{};
    Vec2 previous{};
    float size{};

    Object* Target(Runtime& r) const { return handle ? r.Api().v1.il2cpp_gchandle_get_target(handle) : nullptr; }
    void Destroy(Runtime& r) {
        if (!handle) return;
        auto* gameObject = Target(r);
        if (Alive(r, gameObject)) Static(r, kUnity, "Destroy", kVoid, {kUnity}, {gameObject});
        r.Api().v1.il2cpp_gchandle_free(handle);
        *this = {};
    }

    Object* Create(Runtime& r, Object* layer) {
        constexpr auto game = "UnityEngine.GameObject";
        constexpr auto image = "Lens.Framework.UI.LImage";
        constexpr auto loadType = "Azur.Gameplay.UI.ELImageLoadType";
        auto* object = r.New(game, false);
        handle = r.Api().v1.il2cpp_gchandle_new(object, false);
        native::Require(handle != nullptr, "Special Kibo icon GC handle is unavailable");
        r.Invoke(r.Method(game, ".ctor", kVoid, {kString}), object, {r.String("Cabbird.SpecialKiboMapIcon")});
        auto* component = Ref(r, object, "AddComponent", "UnityEngine.Component", {"System.Type"}, {r.SystemType(image)});
        native::Require(r.Is(component, r.Class(image)), "Special Kibo map image unavailable");
        auto* rect = Ref(r, component, "get_rectTransform", kRect);
        bool no{}, yes = true;
        Ref(r, rect, "SetParent", kVoid, {"UnityEngine.Transform", kBool}, {layer, &no});
        Ref(r, component, "set_raycastTarget", kVoid, {kBool}, {&no});
        Ref(r, component, "set_preserveAspect", kVoid, {kBool}, {&yes});
        auto mode = r.Enum(loadType, "None");
        // JP world_filter_mark records 9901..9905 use this native sprite.
        auto* path = r.String("Assets/Arts/UI/Icon/MapNode/tex_icon_mapnode_specialqibo.png");
        Ref(r, component, "LoadSprite", kVoid, {kString, kBool, loadType, "System.Action"}, {path, &no, &mode, nullptr});
        return rect;
    }

    void Place(Runtime& r, Object* layer, Vec2 point, float nextSize) {
        auto* object = Target(r);
        if (!Alive(r, object)) {
            if (handle) r.Api().v1.il2cpp_gchandle_free(handle);
            *this = {};
            object = nullptr;
        }
        if (object && !Get<bool>(r, object, "get_activeSelf")) {
            bool active = true;
            Ref(r, object, "SetActive", kVoid, {kBool}, {&active});
            size = 0;
        }
        if (object && size == nextSize && previous.x == point.x && previous.y == point.y) return;
        auto* rect = object ? Ref(r, object, "get_transform", "UnityEngine.Transform") : Create(r, layer);
        if (size != nextSize) {
            Vec2 dimensions{nextSize, nextSize};
            Ref(r, rect, "set_sizeDelta", kVoid, {kVector2}, {&dimensions});
        }
        Ref(r, rect, "set_anchoredPosition", kVoid, {kVector2}, {&point});
        previous = point;
        size = nextSize;
    }
};

struct OverlayState {
    native::Cache cache;
    std::vector<Icon> icons;
    std::int32_t layerId{}, scene{};
    bool limited{};
    std::chrono::steady_clock::time_point nextRefresh{};

    void Trim(Runtime& r, std::size_t count) {
        while (icons.size() > count) {
            icons.back().Destroy(r);
            icons.pop_back();
        }
    }
    void Clear(Runtime& r) {
        Trim(r, 0);
        layerId = scene = 0;
        limited = false;
    }
    void Update(Runtime& r, player_teleport::MapRuntime& map, const player_teleport::Managed& m) {
        // Dialogs block map input, but do not invalidate the map's icon layer.
        auto* page = map.ShownMap(m);
        const auto world = map.OpenWorld(m, page);
        auto* layer = world ? r.Ref(page, "m_entityNode", kRect) : nullptr;
        if (!Alive(r, layer)) return Clear(r);
        const auto currentLayer = Get<std::int32_t>(r, layer, "GetInstanceID");
        if (world != scene || currentLayer != layerId) {
            Clear(r);
            layerId = currentLayer;
            scene = world;
        }
        auto* data = r.Ref(page, "mapData", kMapData);
        const float size = IconSize(Get<float>(r, data, "get_imgScale"));
        if (!size) return Clear(r);
        std::size_t count{};
        for (auto target : Targets(r, world, limited)) {
            const auto local = Get<Point>(r, data, "WorldToLocal", kVector, {kVector}, {&target.point});
            if (!std::isfinite(local.x) || !std::isfinite(local.y)) continue;
            if (count == icons.size()) icons.emplace_back();
            icons[count++].Place(r, layer, {local.x, local.y}, size);
        }
        Trim(r, count);
    }
};
} // namespace special_kibo_map
