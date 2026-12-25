#pragma once

#include "cabbird/sdk/il2cpp.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

namespace special_kibo_map {
using Runtime = cabbird::sdk::il2cpp::Context;
using Object = CabbirdIl2CppObjectV1;
using Method = CabbirdMethodInfoV1;

struct Vec3 { float x, y, z; };
struct Vec2 { float x, y; };

struct OverlayState {
    Object* page{};
    Object* root{};
    std::size_t iconCount{};
    std::uint64_t nextRefresh{};
};

inline void Debug(std::string_view) noexcept {}

inline Object* Call(const Runtime& r, const Method* method, Object* self = nullptr, void** args = nullptr) noexcept {
    if (!method) return nullptr;
    Object* result{};
    return r.Invoke(method, self, args, &result) ? result : nullptr;
}

inline bool CallVoid(const Runtime& r, const Method* method, Object* self = nullptr, void** args = nullptr) noexcept {
    Object* result{};
    return method && r.Invoke(method, self, args, &result);
}

inline Object* FieldObject(const Runtime& r, Object* object, const char* name) noexcept {
    if (!object) return nullptr;
    const auto& api = r.Functions();
    auto* field = r.FindField(api.il2cpp_object_get_class(object), name);
    if (!field) return nullptr;
    Object* value{};
    api.il2cpp_field_get_value(object, field, &value);
    return value;
}

template<class T>
inline bool FieldValue(const Runtime& r, Object* object, const char* name, T& value) noexcept {
    if (!object) return false;
    const auto& api = r.Functions();
    auto* field = r.FindField(api.il2cpp_object_get_class(object), name);
    if (!field) return false;
    api.il2cpp_field_get_value(object, field, &value);
    return true;
}

inline int UnboxInt(const Runtime& r, Object* boxed) noexcept {
    return boxed ? *static_cast<const int*>(r.Functions().il2cpp_object_unbox(boxed)) : 0;
}
inline float UnboxFloat(const Runtime& r, Object* boxed) noexcept {
    return boxed ? *static_cast<const float*>(r.Functions().il2cpp_object_unbox(boxed)) : 0.0f;
}

inline Object* FindOpenBigMap(const Runtime& r) noexcept {
    auto* uiManager = r.FindClassAnyImage("Azur.Gameplay.UI", "UIManager");
    auto* bigMapClass = r.FindClassAnyImage("Lens.Gameplay.UI", "PageBigMap");
    if (!uiManager || !bigMapClass) return nullptr;
    const auto* top = r.FindMethodBySignature(uiManager, "GetShowedTopPage", {"Azur.Gameplay.EUIGroup"});
    if (!top) return nullptr;
    for (int group = 0; group < 4; ++group) {
        void* args[]{&group};
        Object* page = Call(r, top, nullptr, args);
        if (page && r.Functions().il2cpp_object_get_class(page) == bigMapClass) return page;
    }
    return nullptr;
}

inline void DestroyRoot(const Runtime& r, OverlayState& state) noexcept {
    if (state.root) {
        if (auto* objectClass = r.FindClassAnyImage("UnityEngine", "Object")) {
            if (auto* destroy = r.FindMethodBySignature(objectClass, "Destroy", {"UnityEngine.Object"})) {
                void* args[]{state.root};
                CallVoid(r, destroy, nullptr, args);
            }
        }
    }
    state.root = nullptr;
    state.page = nullptr;
    state.iconCount = 0;
}

inline Object* MakeGameObject(const Runtime& r, const CabbirdIl2CppApiV2* api2, const char* name) noexcept {
    const auto& api = r.Functions();
    auto* goClass = r.FindClassAnyImage("UnityEngine", "GameObject");
    auto* ctor = goClass ? r.FindMethodBySignature(goClass, ".ctor", {"System.String"}) : nullptr;
    if (!ctor) return nullptr;
    auto* object = api2 ? api2->il2cpp_object_new(goClass) : nullptr;
    if (!object) return nullptr;
    auto* text = api.il2cpp_string_new(name);
    void* args[]{text};
    if (!CallVoid(r, ctor, object, args)) return nullptr;
    return object;
}

inline Object* AddImage(const Runtime& r, Object* gameObject) noexcept {
    const auto& api = r.Functions();
    auto* imageClass = r.FindClassAnyImage("Lens.Framework.UI", "LImage");
    auto* add = r.FindMethodBySignature(api.il2cpp_object_get_class(gameObject), "AddComponent", {"System.Type"});
    if (!imageClass || !add) return nullptr;
    auto* typeObject = api.il2cpp_type_get_object(api.il2cpp_class_get_type(imageClass));
    if (!typeObject) return nullptr;
    void* args[]{typeObject};
    return Call(r, add, gameObject, args);
}

inline bool BuildIcons(const Runtime& r, const CabbirdIl2CppApiV2* api2, OverlayState& state, Object* page) noexcept {
    const auto& api = r.Functions();
    Object* data = FieldObject(r, page, "mapData");
    Object* layer = FieldObject(r, page, "m_entityNode");
    if (!data || !layer) return false;
    int mapId{};
    if (!FieldValue(r, data, "sceneId", mapId)) {
        auto* get = r.FindMethodBySignature(api.il2cpp_object_get_class(data), "get_sceneId", {});
        mapId = UnboxInt(r, Call(r, get, data));
    }
    auto* scaleMethod = r.FindMethodBySignature(api.il2cpp_object_get_class(data), "get_imgScale", {});
    float imgScale = UnboxFloat(r, Call(r, scaleMethod, data));
    if (!(imgScale > 0.0f) || !std::isfinite(imgScale)) return false;

    std::vector<Vec3> positions;
    auto* worldClass = r.FindClassAnyImage("Lens.Gameplay.Modules.Azur", "AzurWorld");
    auto* getMapMgr = worldClass ? r.FindMethodBySignature(worldClass, "get_MapMgr", {}) : nullptr;
    Object* mapManager = Call(r, getMapMgr);
    if (mapManager) {
        auto* getNodes = r.FindMethodBySignature(api.il2cpp_object_get_class(mapManager),
            "GetAllSpecialPetNode", {"System.Int32", "System.Boolean"});
        bool all = true;
        void* nodeArgs[]{&mapId, &all};
        Object* list = getNodes ? Call(r, getNodes, mapManager, nodeArgs) : nullptr;
        if (list) {
            auto* getCount = r.FindMethodBySignature(api.il2cpp_object_get_class(list), "get_Count", {});
            auto* getItem = r.FindMethodBySignature(api.il2cpp_object_get_class(list), "get_Item", {"System.Int32"});
            int count = getCount ? UnboxInt(r, Call(r, getCount, list)) : 0;
            for (int i = 0; getItem && i < count; ++i) {
                void* indexArgs[]{&i};
                Object* node = Call(r, getItem, list, indexArgs);
                Vec3 world{};
                if (node && FieldValue(r, node, "configPos", world)) positions.push_back(world);
            }
            if (count > 0) Debug("bigmap node count=" + std::to_string(count));
        }
    }
    if (positions.empty()) {
        try {
            auto* getHud = worldClass ? r.FindMethodBySignature(worldClass, "get_SpecialMonsterHudManager", {}) : nullptr;
            Object* hud = Call(r, getHud);
            Object* dict = FieldObject(r, hud, "m_MainScreenTipsTargets");
            if (dict) {
                auto* dcls = api.il2cpp_object_get_class(dict);
                auto* getKeys = r.FindMethodBySignature(dcls, "get_Keys", {});
                Object* keys = Call(r, getKeys, dict);
                if (keys) {
                    auto* kcc = api.il2cpp_object_get_class(keys);
                    auto* getKC = r.FindMethodBySignature(kcc, "get_Count", {});
                    int kc = getKC ? UnboxInt(r, Call(r, getKC, keys)) : 0;
                    if (kc > 0 && kc < 64) {
                        auto* intCls = r.FindClassAnyImage("System", "Int32");
                        auto* arr = (api2 && intCls) ? api2->il2cpp_array_new(intCls, static_cast<size_t>(kc)) : nullptr;
                        auto* copy = r.FindMethodBySignature(kcc, "CopyTo", {"System.Int32[]", "System.Int32"});
                        std::int32_t start{};
                        if (arr && copy) {
                            void* ca[]{arr, &start};
                            CallVoid(r, copy, keys, ca);
                            int len = kc;
                            std::vector<int> ids(static_cast<size_t>(kc), 0);
                            auto* marshalCls = r.FindClassAnyImage("System.Runtime.InteropServices", "Marshal");
                            auto* marshalCopy = marshalCls ? r.FindMethodBySignature(marshalCls, "Copy",
                                {"System.Int32[]", "System.Int32", "System.IntPtr", "System.Int32"}) : nullptr;
                            auto dest = reinterpret_cast<std::uintptr_t>(ids.data());
                            void* ma[]{arr, &start, &dest, &len};
                            if (marshalCopy) CallVoid(r, marshalCopy, nullptr, ma);
                            auto* hudClass = api.il2cpp_object_get_class(hud);
                            auto* getTarget = r.FindMethodBySignature(hudClass, "TryGetMainScreenTipsTarget",
                                {"System.Int32", "UnityEngine.Vector3&", "System.Int32&",
                                 "Lens.Gameplay.Modules.Azur.WorldHud.SpecialMonsterHudManager.EMainScreenTipsState&"});
                            for (int id : ids) {
                                Vec3 pos{};
                                std::int32_t typeValue{};
                                std::int32_t stateValue{};
                                void* ha[]{&id, &pos, &typeValue, &stateValue};
                                Object* ok{};
                                bool got = getTarget && r.Invoke(getTarget, hud, ha, &ok) && ok;
                                if (got && std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z)) {
                                    positions.push_back(pos);
                                    Debug("hud target id=" + std::to_string(id) + " pos=" + std::to_string(pos.x) + "," +
                                          std::to_string(pos.y) + "," + std::to_string(pos.z));
                                }
                            }
                        }
                    }
                }
            }
        } catch (...) {}
    }
    Debug("bigmap targets=" + std::to_string(positions.size()) + " mapId=" + std::to_string(mapId));
    if (positions.empty()) return true;

    auto* root = MakeGameObject(r, api2, "Cabbird.SpecialKiboMapIcons");
    if (!root) return false;
    auto* getTransform = r.FindMethodBySignature(api.il2cpp_object_get_class(root), "get_transform", {});
    Object* rootTransform = Call(r, getTransform, root);
    if (!rootTransform) return false;
    auto* setRootParent = r.FindMethodBySignature(api.il2cpp_object_get_class(rootTransform),
        "SetParent", {"UnityEngine.Transform", "System.Boolean"});
    bool worldPositionStays = false;
    void* parentArgs[]{layer, &worldPositionStays};
    if (!CallVoid(r, setRootParent, rootTransform, parentArgs)) return false;

    auto* worldToLocal = r.FindMethodBySignature(api.il2cpp_object_get_class(data),
        "WorldToLocal", {"UnityEngine.Vector3"});
    if (!worldToLocal) return false;
    auto* setSize = r.FindMethodBySignature(
        r.FindClassAnyImage("UnityEngine", "RectTransform"), "set_sizeDelta", {"UnityEngine.Vector2"});
    auto* setPos = r.FindMethodBySignature(
        r.FindClassAnyImage("UnityEngine", "RectTransform"), "set_anchoredPosition", {"UnityEngine.Vector2"});
    auto* setPreserve = r.FindMethodBySignature(
        r.FindClassAnyImage("Lens.Framework.UI", "LImage"), "set_preserveAspect", {"System.Boolean"});
    auto* loadSprite = r.FindMethodBySignature(
        r.FindClassAnyImage("Lens.Framework.UI", "LImage"), "LoadSprite",
        {"System.String", "System.Boolean", "Azur.Gameplay.UI.ELImageLoadType", "System.Action"});
    if (!setSize || !setPos || !setPreserve || !loadSprite) return false;

    const std::string spritePath = "Assets/Arts/UI/Icon/MapNode/tex_icon_mapnode_specialqibo.png";
    float size = 60.0f / imgScale;
    Vec2 iconSize{size, size};
    bool preserve = true;
    std::int32_t loadMode{};
    int made{};
    for (const Vec3& world : positions) {
        void* worldArgs[]{const_cast<Vec3*>(&world)};
        Object* localBoxed = Call(r, worldToLocal, data, worldArgs);
        if (!localBoxed) continue;
        auto* local = static_cast<const Vec3*>(api.il2cpp_object_unbox(localBoxed));
        if (!local || !std::isfinite(local->x) || !std::isfinite(local->y)) continue;
        auto* icon = MakeGameObject(r, api2, "Cabbird.SpecialKiboMapIcon");
        if (!icon) continue;
        auto* image = AddImage(r, icon);
        auto* getRect = image ? r.FindMethodBySignature(api.il2cpp_object_get_class(image),
            "get_rectTransform", {}) : nullptr;
        auto* rect = Call(r, getRect, image);
        if (!rect) continue;
        auto* setParent = r.FindMethodBySignature(api.il2cpp_object_get_class(rect),
            "SetParent", {"UnityEngine.Transform", "System.Boolean"});
        void* pArgs[]{rootTransform, &worldPositionStays};
        if (!CallVoid(r, setParent, rect, pArgs)) continue;
        bool raycast = false;
        if (auto* setRay = r.FindMethodBySignature(api.il2cpp_object_get_class(image),
                "set_raycastTarget", {"System.Boolean"})) {
            void* a[]{&raycast};
            CallVoid(r, setRay, image, a);
        }
        void* sizeArgs[]{&iconSize};
        CallVoid(r, setSize, rect, sizeArgs);
        Vec2 anchored{local->x, local->y};
        void* anchoredArgs[]{&anchored};
        CallVoid(r, setPos, rect, anchoredArgs);
        void* preserveArgs[]{&preserve};
        CallVoid(r, setPreserve, image, preserveArgs);
        auto* spriteString = api.il2cpp_string_new(spritePath.c_str());
        bool atlas{};
        void* loadArgs[]{spriteString, &atlas, &loadMode, nullptr};
        CallVoid(r, loadSprite, image, loadArgs);
        ++made;
    }
    state.root = root;
    state.page = page;
    state.iconCount = static_cast<std::size_t>(made);
    state.nextRefresh = GetTickCount64() + 1000;
    Debug("created icon nodes=" + std::to_string(made));
    return made > 0;
}

inline void Update(const Runtime& r, const CabbirdIl2CppApiV2* api2, OverlayState& state) noexcept {
    const auto now = GetTickCount64();
    Object* page = FindOpenBigMap(r);
    if (!page) {
        if (now >= state.nextRefresh) {
            Debug("probe: PageBigMap not found");
            state.nextRefresh = now + 2000;
        }
        if (state.root) DestroyRoot(r, state);
        return;
    }
    if (state.page != page && !state.root) Debug("probe: PageBigMap found");
    if (state.root && state.page == page) return;
    if (state.page == page && now < state.nextRefresh) return;
    if (state.root) DestroyRoot(r, state);
    bool built = false;
    try { built = BuildIcons(r, api2, state, page); }
    catch (...) {}
    state.page = page;
    state.nextRefresh = now + (state.root ? 5000 : 2000);
    if (!built) state.nextRefresh = now + 2000;
}
}  // namespace special_kibo_map
