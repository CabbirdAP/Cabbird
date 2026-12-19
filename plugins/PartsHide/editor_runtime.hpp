#pragma once

#include "part_hide_runtime.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace partshide {

struct CursorState {
    int lockState{};
    bool visible{true};
    bool valid{};
    void Capture(Runtime& r) {
        try {
            lockState = r.Value<int>(CallStatic(r, "UnityEngine.Cursor", "get_lockState", "UnityEngine.CursorLockMode"));
            visible = r.Value<bool>(CallStatic(r, "UnityEngine.Cursor", "get_visible", "System.Boolean"));
            valid = true;
        } catch (...) { valid = false; }
    }
    void Set(Runtime& r, int lock, bool show) {
        try {
            int value = lock;
            CallStatic(r, "UnityEngine.Cursor", "set_lockState", "System.Void", {"UnityEngine.CursorLockMode"}, {&value});
            bool v = show;
            CallStatic(r, "UnityEngine.Cursor", "set_visible", "System.Void", {"System.Boolean"}, {&v});
        } catch (...) {}
    }
    void Restore(Runtime& r) { if (valid) Set(r, lockState, visible); }
};

struct GameInputBlock {
    std::vector<std::pair<GcRef, bool>> assets;
    void Capture(Runtime& r) {
        try {
            auto* all = CallStatic(r, "UnityEngine.Resources", "FindObjectsOfTypeAll", "UnityEngine.Object[]", {"System.Type"},
                                   {r.SystemType("UnityEngine.InputSystem.InputActionAsset")});
            if (!all) return;
            const auto count = ArrayLength(r, all);
            if (count > 1024) return;
            std::vector<Object*> found;
            {
                PinnedArray pinned(r, all);
                auto** items = pinned.Typed<Object*>();
                for (std::size_t i = 0; i < count; ++i) if (items[i]) found.push_back(items[i]);
            }
            for (auto* asset : found) {
                if (!asset || NameOf(r, asset) != "InputActions") continue;
                bool wasEnabled = false;
                try { wasEnabled = r.Value<bool>(Call(r, asset, "get_enabled", "System.Boolean")); } catch (...) { continue; }
                if (!wasEnabled) continue;
                try {
                    assets.emplace_back(GcRef(r, asset), true);
                    InvokeVoid(r, asset, "Disable");
                } catch (...) { assets.pop_back(); }
            }
        } catch (...) {}
    }
    void Restore(Runtime& r) {
        for (auto& [ref, enabled] : assets) {
            auto* asset = ref.Get(r);
            if (asset && Alive(r, asset)) {
                try { InvokeVoid(r, asset, "Enable"); } catch (...) {}
            }
        }
        assets.clear();
    }
};

struct FrozenTransform {
    GcRef transform;
    Vec3 localPosition{};
    Quat localRotation{};
    Vec3 localScale{1, 1, 1};
};
struct FrozenAnimator { GcRef animator; float speed{1.f}; };
struct FrozenShapes { GcRef renderer; std::vector<float> weights; };

class FrozenCharacter {
public:
    GcRef model, root;
    Vec3 position{}, localPosition{};
    Quat rotation{}, localRotation{};
    std::vector<FrozenTransform> transforms;
    std::vector<FrozenAnimator> animators;
    std::vector<FrozenShapes> shapes;

    void Capture(Runtime& r, ModelState& state) {
        Clear();
        auto* modelObject = state.model.Get(r);
        Require(modelObject != nullptr, "Editor model is unavailable");
        model = GcRef(r, modelObject);
        auto* rootTransform = Call(r, modelObject, "get_transform", "UnityEngine.Transform");
        Require(rootTransform != nullptr, "Character root transform is unavailable");
        root = GcRef(r, rootTransform);
        position = Unbox<Vec3>(r, Call(r, rootTransform, "get_position", "UnityEngine.Vector3"), "UnityEngine.Vector3");
        rotation = Unbox<Quat>(r, Call(r, rootTransform, "get_rotation", "UnityEngine.Quaternion"), "UnityEngine.Quaternion");
        localPosition = Unbox<Vec3>(r, Call(r, rootTransform, "get_localPosition", "UnityEngine.Vector3"), "UnityEngine.Vector3");
        localRotation = Unbox<Quat>(r, Call(r, rootTransform, "get_localRotation", "UnityEngine.Quaternion"), "UnityEngine.Quaternion");

        bool includeInactive = true;
        auto* array = Call(r, modelObject, "GetComponentsInChildren", "UnityEngine.Component[]", {"System.Type", "System.Boolean"},
                           {r.SystemType("UnityEngine.Transform"), &includeInactive});
        if (array) {
            const auto count = ArrayLength(r, array);
            Require(count <= 8192, "Character transform count exceeds limit");
            std::vector<Object*> items;
            {
                PinnedArray pinned(r, array);
                auto** ptr = pinned.Typed<Object*>();
                for (std::size_t i = 0; i < count; ++i) if (ptr[i]) items.push_back(ptr[i]);
            }
            transforms.reserve(items.size());
            for (auto* tr : items) {
                FrozenTransform record;
                record.transform = GcRef(r, tr);
                record.localPosition = Unbox<Vec3>(r, Call(r, tr, "get_localPosition", "UnityEngine.Vector3"), "UnityEngine.Vector3");
                record.localRotation = Unbox<Quat>(r, Call(r, tr, "get_localRotation", "UnityEngine.Quaternion"), "UnityEngine.Quaternion");
                record.localScale = Unbox<Vec3>(r, Call(r, tr, "get_localScale", "UnityEngine.Vector3"), "UnityEngine.Vector3");
                transforms.push_back(std::move(record));
            }
        }
        auto* animatorsArray = Call(r, modelObject, "GetComponentsInChildren", "UnityEngine.Component[]", {"System.Type", "System.Boolean"},
                                    {r.SystemType("UnityEngine.Animator"), &includeInactive});
        if (animatorsArray) {
            const auto count = ArrayLength(r, animatorsArray);
            if (count <= 256) {
                std::vector<Object*> items;
                {
                    PinnedArray pinned(r, animatorsArray);
                    auto** ptr = pinned.Typed<Object*>();
                    for (std::size_t i = 0; i < count; ++i) if (ptr[i]) items.push_back(ptr[i]);
                }
                for (auto* animator : items) {
                    FrozenAnimator record;
                    record.animator = GcRef(r, animator);
                    record.speed = r.Value<float>(Call(r, animator, "get_speed", "System.Single"));
                    float zero = 0.f;
                    InvokeVoid(r, animator, "set_speed", {"System.Single"}, {&zero});
                    animators.push_back(std::move(record));
                }
            }
        }
        for (auto& item : state.items) {
            auto* mesh = item.orig.Get(r);
            auto* rr = item.rr.Get(r);
            if (!mesh || !rr) continue;
            const int count = r.Value<int>(Call(r, mesh, "get_blendShapeCount", "System.Int32"));
            if (count <= 0 || count > 512) continue;
            FrozenShapes record;
            record.renderer = GcRef(r, rr);
            record.weights.resize(static_cast<std::size_t>(count));
            for (int i = 0; i < count; ++i) {
                record.weights[static_cast<std::size_t>(i)] =
                    r.Value<float>(Call(r, rr, "GetBlendShapeWeight", "System.Single", {"System.Int32"}, {&i}));
            }
            shapes.push_back(std::move(record));
        }
    }

    void Update(Runtime& r) {
        for (auto& record : transforms) {
            auto* tr = record.transform.Get(r);
            if (!tr || !Alive(r, tr)) continue;
            const auto pos = Unbox<Vec3>(r, Call(r, tr, "get_localPosition", "UnityEngine.Vector3"), "UnityEngine.Vector3");
            if (!Near(pos, record.localPosition)) {
                Vec3 value = record.localPosition;
                InvokeVoid(r, tr, "set_localPosition", {"UnityEngine.Vector3"}, {&value});
            }
            const auto rot = Unbox<Quat>(r, Call(r, tr, "get_localRotation", "UnityEngine.Quaternion"), "UnityEngine.Quaternion");
            if (!Near(rot, record.localRotation)) {
                Quat value = record.localRotation;
                InvokeVoid(r, tr, "set_localRotation", {"UnityEngine.Quaternion"}, {&value});
            }
            const auto scale = Unbox<Vec3>(r, Call(r, tr, "get_localScale", "UnityEngine.Vector3"), "UnityEngine.Vector3");
            if (!Near(scale, record.localScale)) {
                Vec3 value = record.localScale;
                InvokeVoid(r, tr, "set_localScale", {"UnityEngine.Vector3"}, {&value});
            }
        }
        if (auto* rootTransform = root.Get(r); rootTransform && Alive(r, rootTransform)) {
            const auto pos = Unbox<Vec3>(r, Call(r, rootTransform, "get_position", "UnityEngine.Vector3"), "UnityEngine.Vector3");
            if (!Near(pos, position)) {
                Vec3 value = position;
                InvokeVoid(r, rootTransform, "set_position", {"UnityEngine.Vector3"}, {&value});
            }
            const auto rot = Unbox<Quat>(r, Call(r, rootTransform, "get_rotation", "UnityEngine.Quaternion"), "UnityEngine.Quaternion");
            if (!Near(rot, rotation)) {
                Quat value = rotation;
                InvokeVoid(r, rootTransform, "set_rotation", {"UnityEngine.Quaternion"}, {&value});
            }
        }
        for (auto& record : animators) {
            auto* animator = record.animator.Get(r);
            if (!animator || !Alive(r, animator)) continue;
            float speed = r.Value<float>(Call(r, animator, "get_speed", "System.Single"));
            if (speed != 0.f) {
                float zero = 0.f;
                InvokeVoid(r, animator, "set_speed", {"System.Single"}, {&zero});
            }
        }
        for (auto& record : shapes) {
            auto* rr = record.renderer.Get(r);
            if (!rr || !Alive(r, rr)) continue;
            for (std::size_t i = 0; i < record.weights.size(); ++i) {
                const int index = static_cast<int>(i);
                float current = r.Value<float>(Call(r, rr, "GetBlendShapeWeight", "System.Single", {"System.Int32"}, {&index}));
                if (current != record.weights[i]) {
                    float value = record.weights[i];
                    InvokeVoid(r, rr, "SetBlendShapeWeight", {"System.Int32", "System.Single"}, {&index, &value});
                }
            }
        }
    }

    void Restore(Runtime& r) {
        for (auto& record : animators) {
            auto* animator = record.animator.Get(r);
            if (animator && Alive(r, animator)) {
                try {
                    float speed = r.Value<float>(Call(r, animator, "get_speed", "System.Single"));
                    if (speed == 0.f) {
                        float value = record.speed;
                        InvokeVoid(r, animator, "set_speed", {"System.Single"}, {&value});
                    }
                } catch (...) {}
            }
        }
        if (auto* rootTransform = root.Get(r); rootTransform && Alive(r, rootTransform)) {
            try {
                Vec3 localPos = localPosition;
                Quat localRot = localRotation;
                InvokeVoid(r, rootTransform, "set_localPosition", {"UnityEngine.Vector3"}, {&localPos});
                InvokeVoid(r, rootTransform, "set_localRotation", {"UnityEngine.Quaternion"}, {&localRot});
            } catch (...) {}
        }
        Clear();
    }

    void Clear() {
        transforms.clear();
        animators.clear();
        shapes.clear();
        root.Clear();
        model.Clear();
    }
    bool Active() const { return static_cast<bool>(model); }
};

} // namespace partshide
