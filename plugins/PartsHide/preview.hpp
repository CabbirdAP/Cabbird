#pragma once

#include "part_hide_runtime.hpp"

#include <array>
#include <map>
#include <string>
#include <vector>

namespace partshide {

// RGBA state colours used by the original editor preview.
inline constexpr Color4 kPreviewColors[] = {
    {1.f, 1.f, 1.f, 1.f},          // base
    {0.62f, 1.f, 0.72f, 1.f},      // shown
    {1.f, 0.72f, 0.43f, 1.f},      // hidden
    {0.48f, 0.80f, 1.f, 1.f},      // selected
};

struct PreviewRenderer {
    GcRef go, rr, mesh, block;
    std::vector<GcRef> materials;
    std::uint64_t rrAddr{}, meshAddr{};
    float lastAlpha{-1.f};
    std::string lastState;
    std::string lastSig;
    bool enabled{};
};

struct PreviewLayer {
    std::size_t itemIndex{};
    GcRef fill; // empty mesh assigned to the original renderer while editing
    std::uint64_t fillAddr{};
    PreviewRenderer base, visible, hidden, selected;
    std::vector<float> shapeWeights;
};

class GpuPreview {
public:
    std::vector<PreviewLayer> layers;
    GcRef backdropGo, backdropMat;
    std::uint64_t backdropGoAddr{}, backdropMatAddr{};
    bool active{};

    static Object* FindShader(Runtime& r) {
        const char* name = "Lens Render Pipeline/Effect/Common";
        auto* shader = CallStatic(r, "UnityEngine.Shader", "Find", "UnityEngine.Shader", {"System.String"}, {MakeString(r, name)});
        if (shader && Alive(r, shader)) return shader;
        auto* all = CallStatic(r, "UnityEngine.Resources", "FindObjectsOfTypeAll", "UnityEngine.Object[]", {"System.Type"},
                               {r.SystemType("UnityEngine.Shader")});
        if (!all) return nullptr;
        const auto count = ArrayLength(r, all);
        Require(count <= 4096, "Shader list is too large");
        PinnedArray pinned(r, all);
        auto** items = pinned.Typed<Object*>();
        for (std::size_t i = 0; i < count; ++i) {
            if (items[i] && NameOf(r, items[i]) == name) return items[i];
        }
        return nullptr;
    }

    static Object* NewMaterial(Runtime& r, Object* shader) {
        auto* material = r.New("UnityEngine.Material", false);
        InvokeVoid(r, material, ".ctor", {"UnityEngine.Shader"}, {shader});
        return material;
    }

    static Object* SetArrayProperty(Runtime& r, Object* material, const char* name, float value) {
        if (!material) return nullptr;
        float v = value;
        if (r.Value<bool>(Call(r, material, "HasProperty", "System.Boolean", {"System.String"}, {MakeString(r, name)})))
            InvokeVoid(r, material, "SetFloat", {"System.String", "System.Single"}, {MakeString(r, name), &v});
        return material;
    }

    static void SetMaterialColor(Runtime& r, Object* material, const char* name, const Color4& value) {
        Color4 color = value;
        InvokeVoid(r, material, "SetColor", {"System.String", "UnityEngine.Color"}, {MakeString(r, name), &color});
    }

    static Object* FreshMaterial(Runtime& r, Object* shader, int renderQueue, const Color4& color) {
        auto* material = NewMaterial(r, shader);
        int queue = renderQueue;
        InvokeVoid(r, material, "set_renderQueue", {"System.Int32"}, {&queue});
        const std::pair<const char*, float> values[] = {
            {"_SrcBlend", 5.0f}, {"_DstBlend", 10.0f}, {"_SrcBlendAlpha", 1.0f}, {"_ZWriteMode", 0.0f}, {"_Cull", 2.0f},
            {"_AlphaMulti", 0.0f}, {"_AlphaClip", 0.0f}, {"_UseTexcoord", 0.0f}, {"_ZTest", 8.0f}, {"_StencilComp", 8.0f},
            {"_StencilRef", 0.0f}, {"_UseVertexColor", 0.0f}, {"_UseAdditionalLights", 0.0f}, {"_Layer1PreMultiAlpha", 0.0f},
            {"_Layer1Intensity", 1.0f}, {"_Layer1Panner", 0.0f}, {"_UseFog", 0.0f}, {"_Fade", 0.0f}, {"_FadeClip", 1.0f},
            {"_FadeControl", 1.0f}, {"_FadeSelf", 1.0f}, {"_FXFadeControl", 1.0f}};
        for (const auto& [key, value] : values) SetArrayProperty(r, material, key, value);
        SetMaterialColor(r, material, "_Color", color);
        SetMaterialColor(r, material, "_ColorBack", color);
        auto* white = CallStatic(r, "UnityEngine.Texture2D", "get_whiteTexture", "UnityEngine.Texture2D");
        if (white) InvokeVoid(r, material, "SetTexture", {"System.String", "UnityEngine.Texture"}, {MakeString(r, "_Layer1Map"), white});
        return material;
    }

    static Object* MakeObjectArray(Runtime& r, std::string_view type, const std::vector<Object*>& objects) {
        auto* array = r.Array(r.Class(type), objects.size());
        if (!objects.empty()) {
            PinnedArray pinned(r, array);
            auto** slot = pinned.Typed<Object*>();
            for (std::size_t i = 0; i < objects.size(); ++i) slot[i] = objects[i];
        }
        return array;
    }

    static PreviewRenderer MakePreview(Runtime& r, ModelState& state, PartItem& item, Object* shader,
                                       const std::string& suffix) {
        (void)state;
        PreviewRenderer part;
        part.mesh = GcRef(r, [&] {
            auto* mesh = InstantiateMesh(r, item.orig.Get(r), "azlua_cut_universal_" + suffix + "_" + std::to_string(item.rrAddr));
            std::vector<std::uint8_t> empty(item.geometry.triangles.size(), 0);
            PatchMeshIndices(r, mesh, item.geometry, empty, item.geometry.stride);
            return mesh;
        }());
        part.meshAddr = reinterpret_cast<std::uintptr_t>(part.mesh.Get(r));
        auto* go = r.New("UnityEngine.GameObject", false);
        InvokeVoid(r, go, ".ctor", {"System.String"}, {MakeString(r, "AzurLua_Preview_" + suffix)});
        part.go = GcRef(r, go);
        auto* sourceGo = GetGameObject(r, item.rr.Get(r));
        if (sourceGo) {
            int layer = r.Value<int>(Call(r, sourceGo, "get_layer", "System.Int32"));
            InvokeVoid(r, go, "set_layer", {"System.Int32"}, {&layer});
        }
        auto* transform = Call(r, go, "get_transform", "UnityEngine.Transform");
        if (auto* parent = Call(r, item.rr.Get(r), "get_transform", "UnityEngine.Transform")) {
            bool world = false;
            InvokeVoid(r, transform, "SetParent", {"UnityEngine.Transform", "System.Boolean"}, {parent, &world});
        }
        auto* rr = Call(r, go, "AddComponent", "UnityEngine.Component", {"System.Type"}, {r.SystemType("UnityEngine.SkinnedMeshRenderer")});
        Require(rr != nullptr, "Cannot add preview SkinnedMeshRenderer");
        part.rr = GcRef(r, rr);
        part.rrAddr = reinterpret_cast<std::uintptr_t>(rr);
        auto* source = item.rr.Get(r);
        InvokeVoid(r, rr, "set_sharedMesh", {"UnityEngine.Mesh"}, {part.mesh.Get(r)});
        if (auto* bones = Call(r, source, "get_bones", "UnityEngine.Transform[]"))
            InvokeVoid(r, rr, "set_bones", {"UnityEngine.Transform[]"}, {bones});
        if (auto* root = Call(r, source, "get_rootBone", "UnityEngine.Transform"))
            InvokeVoid(r, rr, "set_rootBone", {"UnityEngine.Transform"}, {root});
        if (auto* boundsObj = Call(r, source, "get_localBounds", "UnityEngine.Bounds")) {
            auto bounds = Unbox<Bounds>(r, boundsObj, "UnityEngine.Bounds");
            InvokeVoid(r, rr, "set_localBounds", {"UnityEngine.Bounds"}, {&bounds});
        }
        bool updateOffscreen = true;
        InvokeVoid(r, rr, "set_updateWhenOffscreen", {"System.Boolean"}, {&updateOffscreen});
        std::uint32_t renderingMask = r.Value<std::uint32_t>(Call(r, source, "get_renderingLayerMask", "System.UInt32"));
        InvokeVoid(r, rr, "set_renderingLayerMask", {"System.UInt32"}, {&renderingMask});
        int shadowOff = r.Enum("UnityEngine.Rendering.ShadowCastingMode", "Off");
        InvokeVoid(r, rr, "set_shadowCastingMode", {"UnityEngine.Rendering.ShadowCastingMode"}, {&shadowOff});
        bool noShadows = false;
        InvokeVoid(r, rr, "set_receiveShadows", {"System.Boolean"}, {&noShadows});

        auto* sourceMaterials = Call(r, source, "get_sharedMaterials", "UnityEngine.Material[]");
        std::size_t materialCount = sourceMaterials ? ArrayLength(r, sourceMaterials) : 0;
        if (materialCount == 0) materialCount = 1;
        Require(materialCount <= 64, "Preview material count exceeds limit");
        std::vector<Object*> own;
        own.reserve(materialCount);
        for (std::size_t i = 0; i < materialCount; ++i) {
            auto* material = FreshMaterial(r, shader, 4999, Color4{1, 1, 1, 1});
            part.materials.emplace_back(r, material);
            own.push_back(material);
        }
        InvokeVoid(r, rr, "set_sharedMaterials", {"UnityEngine.Material[]"}, {MakeObjectArray(r, "UnityEngine.Material", own)});
        auto* block = r.New("UnityEngine.MaterialPropertyBlock");
        part.block = GcRef(r, block);
        return part;
    }

    bool Build(Runtime& r, ModelState& state, std::string& error) {
        try {
            auto* shader = FindShader(r);
            Require(shader != nullptr, "Native unlit preview shader is unavailable");
            shader_ = GcRef(r, shader);
            layers.reserve(state.items.size());
            for (std::size_t index = 0; index < state.items.size(); ++index) {
                auto& item = state.items[index];
                auto* orig = item.orig.Get(r);
                auto* rr = item.rr.Get(r);
                Require(orig && rr, "Preview source mesh is unavailable");
                PreviewLayer layer;
                layer.itemIndex = index;
                auto* fill = InstantiateMesh(r, orig, "azlua_cut_universal_fill_" + std::to_string(item.rrAddr));
                try {
                    std::vector<std::uint8_t> empty(item.geometry.triangles.size(), 0);
                    PatchMeshIndices(r, fill, item.geometry, empty, item.geometry.stride);
                    layer.fill = GcRef(r, fill);
                } catch (...) {
                    DestroyObject(r, fill);
                    throw;
                }
                layer.fillAddr = reinterpret_cast<std::uintptr_t>(fill);
                layer.base = MakePreview(r, state, item, shader, "Body");
                layer.visible = MakePreview(r, state, item, shader, "Visible");
                layer.hidden = MakePreview(r, state, item, shader, "Hidden");
                layer.selected = MakePreview(r, state, item, shader, "Selected");
                auto* mesh = item.orig.Get(r);
                const int shapes = r.Value<int>(Call(r, mesh, "get_blendShapeCount", "System.Int32"));
                layer.shapeWeights.assign(static_cast<std::size_t>(std::max(shapes, 0)), -999.f);
                SetSharedMesh(r, rr, fill);
                layers.push_back(std::move(layer));
            }
            CreateBackdrop(r, state);
            active = true;
            return true;
        } catch (const std::exception& e) {
            error = e.what();
            RestoreRenderers(r, state);
            Dispose(r);
            return false;
        }
    }

    static Color4 StateColor(const char* state) {
        if (std::string_view(state) == "shown") return kPreviewColors[1];
        if (std::string_view(state) == "hidden") return kPreviewColors[2];
        if (std::string_view(state) == "selected") return kPreviewColors[3];
        return kPreviewColors[0];
    }

    static void SetAlpha(Runtime& r, PreviewRenderer& part, float alpha, const char* state) {
        if (part.lastAlpha == alpha && part.lastState == state) return;
        part.lastAlpha = alpha;
        part.lastState = state;
        auto* rr = part.rr.Get(r);
        auto* block = part.block.Get(r);
        if (!rr || !block) return;
        bool enable = alpha > 0.f;
        InvokeVoid(r, rr, "set_enabled", {"System.Boolean"}, {&enable});
        part.enabled = enable;
        if (!enable) return;
        const std::pair<const char*, float> values[] = {{"_AlphaIntensity", alpha}, {"_FadeClip", 1.f}, {"_FadeControl", 1.f},
                                                        {"_FadeSelf", 1.f}, {"_FXFadeControl", 1.f}};
        for (const auto& [key, value] : values) {
            float v = value;
            InvokeVoid(r, block, "SetFloat", {"System.String", "System.Single"}, {MakeString(r, key), &v});
        }
        Color4 color = StateColor(state);
        InvokeVoid(r, block, "SetColor", {"System.String", "UnityEngine.Color"}, {MakeString(r, "_Color"), &color});
        InvokeVoid(r, block, "SetColor", {"System.String", "UnityEngine.Color"}, {MakeString(r, "_ColorBack"), &color});
        InvokeVoid(r, rr, "SetPropertyBlock", {"UnityEngine.MaterialPropertyBlock"}, {block});
    }

    static void UpdatePreviewMesh(Runtime& r, PreviewRenderer& part, const MeshGeometry& geometry,
                                  const std::vector<std::uint8_t>& keep, const std::string& sig) {
        if (part.lastSig == sig) return;
        auto* mesh = part.mesh.Get(r);
        if (!mesh) return;
        int kept = 0;
        for (auto value : keep) if (value) ++kept;
        PatchMeshIndices(r, mesh, geometry, keep, geometry.stride);
        part.lastSig = sig;
        auto* rr = part.rr.Get(r);
        if (rr) {
            bool enable = kept > 0;
            InvokeVoid(r, rr, "set_enabled", {"System.Boolean"}, {&enable});
            part.enabled = enable;
        }
    }

    // Recomputes the four preview meshes and their alpha/colour state from the work configuration.
    void Rebuild(Runtime& r, ModelState& state, const std::map<std::string, bool>& cfg,
                 const std::string& selectedKey, const std::string& feedback) {
        if (!active) return;
        for (auto& layer : layers) {
            if (layer.itemIndex >= state.items.size()) continue;
            auto& item = state.items[layer.itemIndex];
            const int ntri = static_cast<int>(item.geometry.triangles.size());
            std::vector<std::uint8_t> keepBase(static_cast<std::size_t>(ntri), 0);
            std::vector<std::uint8_t> keepVisible(static_cast<std::size_t>(ntri), 0);
            std::vector<std::uint8_t> keepHidden(static_cast<std::size_t>(ntri), 0);
            std::vector<std::uint8_t> keepSelected(static_cast<std::size_t>(ntri), 0);
            const std::vector<std::uint8_t>* selectedTris = nullptr;
            if (!selectedKey.empty()) {
                for (const auto& group : item.groups)
                    if (group.editable && group.key == selectedKey) { selectedTris = &group.tris; break; }
            }
            for (int t = 0; t < ntri; ++t) {
                bool member = false, hidden = false;
                for (const auto& group : item.groups) {
                    if (!group.editable) continue;
                    if (t >= static_cast<int>(group.tris.size()) || !group.tris[static_cast<std::size_t>(t)]) continue;
                    member = true;
                    auto it = cfg.find(group.key);
                    if (it != cfg.end() && it->second) hidden = true;
                }
                if (!member) keepBase[static_cast<std::size_t>(t)] = 1; // translucent base covers non-editable geometry
                if (member && !hidden) keepVisible[static_cast<std::size_t>(t)] = 1;
                if (member && hidden) keepHidden[static_cast<std::size_t>(t)] = 1;
                if (selectedTris && t < static_cast<int>(selectedTris->size()) && (*selectedTris)[static_cast<std::size_t>(t)])
                    keepSelected[static_cast<std::size_t>(t)] = 1;
            }
            auto sig = [](const std::vector<std::uint8_t>& keep) { return GroupHash(std::string_view(reinterpret_cast<const char*>(keep.data()), keep.size())); };
            const bool hasFeedback = feedback == "shown" || feedback == "hidden";
            SetAlpha(r, layer.base, 0.10f, "base");
            SetAlpha(r, layer.visible, 0.10f, "shown");
            SetAlpha(r, layer.hidden, 0.10f, "hidden");
            SetAlpha(r, layer.selected, hasFeedback ? 0.10f : 1.0f, hasFeedback ? feedback.c_str() : "selected");
            UpdatePreviewMesh(r, layer.base, item.geometry, keepBase, sig(keepBase));
            UpdatePreviewMesh(r, layer.visible, item.geometry, keepVisible, sig(keepVisible));
            UpdatePreviewMesh(r, layer.hidden, item.geometry, keepHidden, sig(keepHidden));
            UpdatePreviewMesh(r, layer.selected, item.geometry, keepSelected, sig(keepSelected));
        }
    }

    void CreateBackdrop(Runtime& r, ModelState& state) {
        int quad = r.Enum("UnityEngine.PrimitiveType", "Quad");
        auto* go = CallStatic(r, "UnityEngine.GameObject", "CreatePrimitive", "UnityEngine.GameObject", {"UnityEngine.PrimitiveType"}, {&quad});
        Require(go != nullptr, "Cannot create preview backdrop");
        backdropGo = GcRef(r, go);
        backdropGoAddr = reinterpret_cast<std::uintptr_t>(go);
        InvokeVoid(r, go, "set_name", {"System.String"}, {MakeString(r, "AzurLua_Editor_BlackBackground")});
        if (!state.items.empty()) {
            auto* sourceGo = GetGameObject(r, state.items.front().rr.Get(r));
            if (sourceGo) {
                int layer = r.Value<int>(Call(r, sourceGo, "get_layer", "System.Int32"));
                InvokeVoid(r, go, "set_layer", {"System.Int32"}, {&layer});
            }
        }
        auto* collider = Call(r, go, "GetComponent", "UnityEngine.Component", {"System.Type"}, {r.SystemType("UnityEngine.Collider")});
        if (collider) DestroyObject(r, collider);
        auto* renderer = Call(r, go, "GetComponent", "UnityEngine.Component", {"System.Type"}, {r.SystemType("UnityEngine.MeshRenderer")});
        Require(renderer != nullptr, "Preview backdrop renderer is unavailable");
        if (!state.items.empty()) {
            auto* sourceRr = state.items.front().rr.Get(r);
            if (sourceRr) {
                // renderingLayerMask is a Renderer property, not a GameObject one.
                std::uint32_t mask = r.Value<std::uint32_t>(Call(r, sourceRr, "get_renderingLayerMask", "System.UInt32"));
                InvokeVoid(r, renderer, "set_renderingLayerMask", {"System.UInt32"}, {&mask});
            }
        }
        backdropRenderer_ = GcRef(r, renderer);
        int shadowOff = r.Enum("UnityEngine.Rendering.ShadowCastingMode", "Off");
        InvokeVoid(r, renderer, "set_shadowCastingMode", {"UnityEngine.Rendering.ShadowCastingMode"}, {&shadowOff});
        bool noShadows = false;
        InvokeVoid(r, renderer, "set_receiveShadows", {"System.Boolean"}, {&noShadows});
        auto* material = NewMaterial(r, shader_.Get(r));
        int queue = 4998;
        InvokeVoid(r, material, "set_renderQueue", {"System.Int32"}, {&queue});
        const std::pair<const char*, float> values[] = {
            {"_SrcBlend", 1.0f}, {"_DstBlend", 0.0f}, {"_SrcBlendAlpha", 1.0f}, {"_ZWriteMode", 0.0f}, {"_Cull", 0.0f},
            {"_ZTest", 8.0f}, {"_AlphaIntensity", 1.0f}, {"_AlphaMulti", 0.0f}, {"_AlphaClip", 0.0f}, {"_UseTexcoord", 0.0f},
            {"_UseVertexColor", 0.0f}, {"_UseAdditionalLights", 0.0f}, {"_Layer1PreMultiAlpha", 0.0f}, {"_Layer1Intensity", 1.0f},
            {"_Layer1Panner", 0.0f}, {"_UseFog", 0.0f}, {"_Fade", 0.0f}, {"_FadeClip", 1.0f}, {"_FadeControl", 1.0f},
            {"_FadeSelf", 1.0f}, {"_FXFadeControl", 1.0f}};
        for (const auto& [key, value] : values) SetArrayProperty(r, material, key, value);
        SetMaterialColor(r, material, "_Color", Color4{0, 0, 0, 1});
        SetMaterialColor(r, material, "_ColorBack", Color4{0, 0, 0, 1});
        auto* white = CallStatic(r, "UnityEngine.Texture2D", "get_whiteTexture", "UnityEngine.Texture2D");
        if (white) InvokeVoid(r, material, "SetTexture", {"System.String", "UnityEngine.Texture"}, {MakeString(r, "_Layer1Map"), white});
        backdropMat = GcRef(r, material);
        backdropMatAddr = reinterpret_cast<std::uintptr_t>(material);
        InvokeVoid(r, renderer, "set_sharedMaterial", {"UnityEngine.Material"}, {material});
        FitBackdrop(r);
    }

    void FitBackdrop(Runtime& r) {
        if (!backdropGo) return;
        auto* bg = backdropGo.Get(r);
        auto* camera = CallStatic(r, "UnityEngine.Camera", "get_main", "UnityEngine.Camera");
        if (!bg || !camera || !Alive(r, camera)) return;
        auto* bgTr = Call(r, bg, "get_transform", "UnityEngine.Transform");
        auto* camTr = Call(r, camera, "get_transform", "UnityEngine.Transform");
        if (!bgTr || !camTr) return;
        bool world = false;
        InvokeVoid(r, bgTr, "SetParent", {"UnityEngine.Transform", "System.Boolean"}, {camTr, &world});
        const float nearClip = r.Value<float>(Call(r, camera, "get_nearClipPlane", "System.Single"));
        const float z = nearClip + 0.01f;
        Vec3 localPos{0, 0, z};
        InvokeVoid(r, bgTr, "set_localPosition", {"UnityEngine.Vector3"}, {&localPos});
        Quat identity{0, 0, 0, 1};
        InvokeVoid(r, bgTr, "set_localRotation", {"UnityEngine.Quaternion"}, {&identity});
        bool ortho = r.Value<bool>(Call(r, camera, "get_orthographic", "System.Boolean"));
        float half = 0.f;
        if (ortho) half = r.Value<float>(Call(r, camera, "get_orthographicSize", "System.Single"));
        else half = z * std::tan(r.Value<float>(Call(r, camera, "get_fieldOfView", "System.Single")) * 3.14159265358979323846f / 360.f);
        const float aspect = r.Value<float>(Call(r, camera, "get_aspect", "System.Single"));
        Vec3 scale{half * aspect * 2.1f, half * 2.1f, 1.f};
        InvokeVoid(r, bgTr, "set_localScale", {"UnityEngine.Vector3"}, {&scale});
    }

    void Animate(Runtime& r, ModelState& state) {
        if (!active) return;
        FitBackdrop(r);
        for (auto& layer : layers) {
            if (layer.itemIndex >= state.items.size()) continue;
            auto& item = state.items[layer.itemIndex];
            auto* mesh = item.orig.Get(r);
            auto* source = item.rr.Get(r);
            if (!mesh || !source) continue;
            const int shapes = static_cast<int>(layer.shapeWeights.size());
            for (int i = 0; i < shapes; ++i) {
                float value = r.Value<float>(Call(r, source, "GetBlendShapeWeight", "System.Single", {"System.Int32"}, {&i}));
                if (value == layer.shapeWeights[static_cast<std::size_t>(i)]) continue;
                layer.shapeWeights[static_cast<std::size_t>(i)] = value;
                for (auto* part : {&layer.base, &layer.visible, &layer.hidden, &layer.selected}) {
                    auto* rr = part->rr.Get(r);
                    if (rr) InvokeVoid(r, rr, "SetBlendShapeWeight", {"System.Int32", "System.Single"}, {&i, &value});
                }
            }
        }
    }

    void Dispose(Runtime& r) {
        active = false;
        for (auto& layer : layers) {
            for (auto* part : {&layer.base, &layer.visible, &layer.hidden, &layer.selected}) {
                if (part->go) DestroyObject(r, part->go.Get(r));
                if (part->mesh) DestroyObject(r, part->mesh.Get(r));
                for (auto& material : part->materials)
                    if (material) DestroyObject(r, material.Get(r));
                part->go.Clear();
                part->mesh.Clear();
                part->block.Clear();
                part->materials.clear();
            }
            if (layer.fill) DestroyObject(r, layer.fill.Get(r));
            layer.fill.Clear();
        }
        layers.clear();
        if (backdropRenderer_) {
            backdropRenderer_.Clear();
        }
        if (backdropGo) DestroyObject(r, backdropGo.Get(r));
        if (backdropMat) DestroyObject(r, backdropMat.Get(r));
        backdropGo.Clear();
        backdropMat.Clear();
        backdropGoAddr = 0;
        backdropMatAddr = 0;
        shader_.Clear();
    }

    // Restores original renderers that still point at the fill mesh before the preview objects are destroyed.
    void RestoreRenderers(Runtime& r, ModelState& state) {
        for (auto& layer : layers) {
            if (layer.itemIndex >= state.items.size()) continue;
            auto& item = state.items[layer.itemIndex];
            auto* rr = item.rr.Get(r);
            auto* orig = item.orig.Get(r);
            auto* fill = layer.fill.Get(r);
            if (rr && Alive(r, rr) && orig && Alive(r, orig) && fill) {
                auto* current = GetSharedMesh(r, rr);
                if (current && reinterpret_cast<std::uintptr_t>(current) == layer.fillAddr) SetSharedMesh(r, rr, orig);
            }
            layer.itemIndex = static_cast<std::size_t>(-1);
        }
    }

private:
    GcRef shader_;
    GcRef backdropRenderer_;
};

} // namespace partshide
