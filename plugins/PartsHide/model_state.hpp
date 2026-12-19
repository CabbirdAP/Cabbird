#pragma once

#include "mesh_tools.hpp"
#include "part_names.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace partshide {

struct GroupTri {
    std::string key;
    std::string raw; // plain label before PartNames translation (or legacy key)
    std::vector<std::uint8_t> tris;
    int size{};
    bool editable{};
};

struct PartItem {
    GcRef rr;
    GcRef orig;
    std::uint64_t rrAddr{};
    std::uint64_t origAddr{};
    int layerHash{};
    std::string path;
    std::string rendererName;
    bool legacy{};
    MeshGeometry geometry;
    std::vector<GroupTri> groups;
    std::map<std::string, int> groupByKey;
    std::vector<int> pickGroup;
    // Last cut mesh generated from the original for this renderer.
    GcRef cut;
    std::uint64_t cutAddr{};
    std::string cutSig;
};

struct UiGroupInfo {
    std::string key;
    std::string raw;
    std::string display;
    bool editable{};
};

struct ModelState {
    GcRef model;
    std::uint64_t modelAddr{};
    std::string modelName;
    bool known{};
    std::string profile;
    std::vector<PartItem> items;
    std::vector<UiGroupInfo> groups;
    std::map<std::string, std::string> labels;
    std::map<std::string, std::vector<std::string>> pairs;

    void Reset() {
        for (auto& item : items) DestroyObjectRef(item);
        items.clear();
        groups.clear();
        labels.clear();
        pairs.clear();
        model.Clear();
        modelAddr = 0;
        modelName.clear();
        profile.clear();
        known = false;
    }
    static void DestroyObjectRef(PartItem& item) {
        // Destroy references before dropping their GC handles.
        // Caller supplies a Runtime when destruction is possible; see ClearCut below.
        item.cut.Clear();
        item.cutAddr = 0;
        item.cutSig.clear();
    }
};

namespace detail {

inline bool GetMemberRef(Runtime& r, Object* object, const char* name, const char* type, Object*& out) {
    out = nullptr;
    if (!object) return false;
    try {
        if (r.TryMethod(r.Api().v1.il2cpp_object_get_class(object), (std::string("get_") + name).c_str(), type, {}, false)) {
            out = Call(r, object, (std::string("get_") + name).c_str(), type);
            return out != nullptr;
        }
    } catch (...) {
    }
    try {
        if (r.TryField(r.Api().v1.il2cpp_object_get_class(object), name, type)) {
            out = r.Ref(object, name, type);
            return out != nullptr;
        }
    } catch (...) {
    }
    return false;
}

// Component to GameObject/Transform helpers.
inline std::string ObjectName(Runtime& r, Object* object) { return object ? NameOf(r, object) : std::string{}; }

inline std::string TransformPath(Runtime& r, Object* component, Object* model) {
    // rr.transform walking up to the model transform.
    Object* tr = Call(r, component, "get_transform", "UnityEngine.Transform");
    Object* modelTransform = model ? Call(r, model, "get_transform", "UnityEngine.Transform") : nullptr;
    std::vector<std::string> names;
    for (int depth = 0; depth < 64 && tr; ++depth) {
        if (modelTransform && reinterpret_cast<std::uintptr_t>(tr) == reinterpret_cast<std::uintptr_t>(modelTransform)) break;
        names.insert(names.begin(), NameOf(r, tr));
        Object* parent = Call(r, tr, "get_parent", "UnityEngine.Transform");
        if (!parent) break;
        tr = parent;
    }
    std::string path;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (i) path += '/';
        path += names[i];
    }
    return path;
}

inline std::string StripCloneSuffix(std::string text) {
    static const std::regex kClone("\\s*\\(Clone\\)");
    return std::regex_replace(text, kClone, "");
}

inline float HalfToFloat(std::uint16_t h) {
    const float sign = (h & 0x8000) ? -1.f : 1.f;
    const unsigned e = (h >> 10) & 31, m = h & 1023;
    Require(e != 31, "Non-finite native mesh half float");
    return sign * std::ldexp(e ? 1.f + static_cast<float>(m) / 1024.f : static_cast<float>(m) / 1024.f, e ? int(e) - 15 : -14);
}

inline float ComponentValue(const std::uint8_t* bytes, std::size_t offset, int format) {
    switch (format) {
        case 0: { float v{}; std::memcpy(&v, bytes + offset, 4); return v; }
        case 1: { std::uint16_t v{}; std::memcpy(&v, bytes + offset, 2); return HalfToFloat(v); }
        case 2: return static_cast<float>(bytes[offset]) / 255.f;
        case 4: { std::uint16_t v{}; std::memcpy(&v, bytes + offset, 2); return static_cast<float>(v) / 65535.f; }
        case 6: return static_cast<float>(static_cast<std::int8_t>(bytes[offset]));
        case 8: { std::int16_t v{}; std::memcpy(&v, bytes + offset, 2); return static_cast<float>(v); }
        case 10: { std::uint32_t v{}; std::memcpy(&v, bytes + offset, 4); return static_cast<float>(v); }
        default: Require(false, "Unsupported native vertex attribute format"); return 0.f;
    }
}

inline int ComponentWidth(int format) {
    switch (format) {
        case 0: case 10: return 4;
        case 1: case 4: case 8: return 2;
        case 2: case 6: return 1;
        default: Require(false, "Unsupported native vertex attribute format"); return 0;
    }
}

inline std::vector<std::uint8_t> ReadGpuBuffer(Runtime& r, Object* buffer) {
    Require(buffer != nullptr, "Native mesh GPU buffer is unavailable");
    std::vector<std::uint8_t> result;
    try {
        const int count = r.Value<int>(Call(r, buffer, "get_count", "System.Int32"));
        const int stride = r.Value<int>(Call(r, buffer, "get_stride", "System.Int32"));
        Require(count > 0 && stride > 0 && static_cast<std::uint64_t>(count) * stride <= 128ull * 1024 * 1024, "Unexpected native GPU buffer size");
        auto* bytes = r.Array(r.Class("System.Byte"), static_cast<std::size_t>(count) * static_cast<std::size_t>(stride));
        InvokeVoid(r, buffer, "GetData", {"System.Array"}, {bytes});
        PinnedArray pinned(r, bytes);
        result.resize(static_cast<std::size_t>(count) * static_cast<std::size_t>(stride));
        std::memcpy(result.data(), pinned.Data(), result.size());
        InvokeVoid(r, buffer, "Dispose");
        return result;
    } catch (...) {
        auto failure = std::current_exception();
        try { InvokeVoid(r, buffer, "Dispose"); } catch (...) {}
        std::rethrow_exception(failure);
    }
}

// Reads 4 skin weights and bone indices per vertex from Unity's public vertex channels.
inline bool ReadSkinWeights(Runtime& r, Object* mesh, int vertexCount, std::vector<std::array<float, 4>>& weights,
                            std::vector<std::array<int, 4>>& indices) {
    weights.assign(static_cast<std::size_t>(vertexCount), {0, 0, 0, 0});
    indices.assign(static_cast<std::size_t>(vertexCount), {0, 0, 0, 0});
    const char* attributes[] = {"BlendWeight", "BlendIndices"};
    std::map<int, std::vector<std::uint8_t>> streams;
    bool any = false;
    for (int channel = 0; channel < 2; ++channel) {
        int attr = r.Enum("UnityEngine.Rendering.VertexAttribute", attributes[channel]);
        if (!r.Value<bool>(Call(r, mesh, "HasVertexAttribute", "System.Boolean", {"UnityEngine.Rendering.VertexAttribute"}, {&attr})))
            continue;
        const int dimension = r.Value<int>(Call(r, mesh, "GetVertexAttributeDimension", "System.Int32", {"UnityEngine.Rendering.VertexAttribute"}, {&attr}));
        const int format = r.Value<int>(Call(r, mesh, "GetVertexAttributeFormat", "UnityEngine.Rendering.VertexAttributeFormat", {"UnityEngine.Rendering.VertexAttribute"}, {&attr}));
        const int stream = r.Value<int>(Call(r, mesh, "GetVertexAttributeStream", "System.Int32", {"UnityEngine.Rendering.VertexAttribute"}, {&attr}));
        const int offset = r.Value<int>(Call(r, mesh, "GetVertexAttributeOffset", "System.Int32", {"UnityEngine.Rendering.VertexAttribute"}, {&attr}));
        const int stride = r.Value<int>(Call(r, mesh, "GetVertexBufferStride", "System.Int32", {"System.Int32"}, {&stream}));
        Require(dimension > 0 && dimension <= 4 && offset >= 0 && stride > 0 &&
                    offset + dimension * ComponentWidth(format) <= stride,
                "Native vertex skin attribute differs");
        if (!streams.contains(stream)) streams.emplace(stream, ReadGpuBuffer(r, GetVertexBuffer(r, mesh, stream)));
        const auto& bytes = streams.at(stream);
        Require(bytes.size() >= static_cast<std::size_t>(vertexCount) * static_cast<std::size_t>(stride), "Native vertex stream is too small");
        any = true;
        for (int i = 0; i < vertexCount; ++i) {
            for (int k = 0; k < dimension; ++k) {
                const float value = ComponentValue(bytes.data(),
                    static_cast<std::size_t>(i) * stride + offset + k * ComponentWidth(format), format);
                if (channel == 0) weights[static_cast<std::size_t>(i)][static_cast<std::size_t>(k)] = value;
                else {
                    Require(std::isfinite(value) && value >= 0.f && value < 4096.f, "Native bone index differs");
                    indices[static_cast<std::size_t>(i)][static_cast<std::size_t>(k)] = static_cast<int>(value + 0.5f);
                }
            }
        }
    }
    if (!any) return false;
    for (auto& weight : weights) {
        float total = 0;
        for (float v : weight) total += v;
        if (total <= 0) continue;
        for (float& v : weight) v /= total;
    }
    return true;
}

inline std::string MeshName(Runtime& r, Object* mesh) { return NameOf(r, mesh); }

} // namespace detail

// ---- Public name helpers used by the state builder ----

inline std::vector<std::string> ReadBoneNames(Runtime& r, Object* renderer) {
    std::vector<std::string> names;
    auto* bones = Call(r, renderer, "get_bones", "UnityEngine.Transform[]");
    if (!bones) return names;
    const auto count = ArrayLength(r, bones);
    Require(count <= 4096, "Renderer bone count exceeds limit");
    PinnedArray pinned(r, bones);
    auto** items = pinned.Typed<Object*>();
    names.reserve(count);
    for (std::size_t i = 0; i < count; ++i) names.push_back(items[i] ? NameOf(r, items[i]) : std::string("?"));
    return names;
}

inline std::vector<std::string> ReadMaterialNames(Runtime& r, Object* renderer) {
    std::vector<std::string> names;
    auto* materials = Call(r, renderer, "get_sharedMaterials", "UnityEngine.Material[]");
    if (!materials) return names;
    const auto count = ArrayLength(r, materials);
    Require(count <= 256, "Renderer material count exceeds limit");
    PinnedArray pinned(r, materials);
    auto** items = pinned.Typed<Object*>();
    names.reserve(count);
    for (std::size_t i = 0; i < count; ++i) names.push_back(items[i] ? NameOf(r, items[i]) : std::string{});
    return names;
}

inline std::string RendererLabel(Runtime& r, Object* renderer, const std::vector<std::string>& materialNames, int sub, int subMeshCount) {
    const std::string name = NameOf(r, renderer);
    const auto lower = LowerAscii(name);
    std::string label = name;
    struct Entry { const char* key; const char* zh; };
    const Entry entries[] = {
        {"hair", data::kZhHair}, {"face", data::kZhFace}, {"body", data::kZhBody}, {"eyebrow", data::kZhEyebrow},
        {"eye", data::kZhEye}, {"head", data::kZhHead}, {"cloth", data::kZhCloth}, {"weapon", data::kZhWeapon},
        {"teeth", data::kZhTeeth}, {"tongue", data::kZhTongue}};
    for (const auto& entry : entries) {
        if (lower.find(entry.key) != std::string::npos) {
            label = std::string(entry.zh) + data::kZhDot + name;
            break;
        }
    }
    if (subMeshCount > 1) {
        std::string material;
        if (sub >= 0 && static_cast<std::size_t>(sub) < materialNames.size() && !materialNames[static_cast<std::size_t>(sub)].empty())
            material = materialNames[static_cast<std::size_t>(sub)];
        else
            material = std::string(data::kZhMaterial) + std::to_string(sub + 1);
        label += " / " + material;
    }
    return label;
}

inline std::string StripPathPrefix(const std::string& raw, const std::string& path) {
    const std::string prefix = path + data::kZhDot;
    if (raw.starts_with(prefix)) return raw.substr(prefix.size());
    return raw;
}

inline std::string DisplayLabelForKey(const std::string& key, const std::string& raw) {
    const auto& legacy = LegacyLabel(key);
    if (!legacy.empty()) return legacy;
    return PartNames::Label(raw);
}

// Renderer discovery order and path generation used by the universal profile signature.
inline std::vector<Object*> CollectSkinnedRenderers(Runtime& r, Object* model) {
    std::vector<Object*> result;
    bool includeInactive = true;
    auto* array = Call(r, model, "GetComponentsInChildren", "UnityEngine.Component[]", {"System.Type", "System.Boolean"},
                       {r.SystemType("UnityEngine.SkinnedMeshRenderer"), &includeInactive});
    if (!array) return result;
    const auto count = ArrayLength(r, array);
    Require(count <= 4096, "Character renderer count exceeds limit");
    PinnedArray pinned(r, array);
    auto** items = pinned.Typed<Object*>();
    result.reserve(count);
    for (std::size_t i = 0; i < count; ++i) result.push_back(items[i]);
    return result;
}

// Builds the universal part model: grouping, legacy precise masks for 101029, side pairing and UI groups.
inline void BuildModelState(Runtime& r, Object* model, ModelState& state) {
    state.Reset();
    Require(model != nullptr && Alive(r, model), "Current controlled model is unavailable");
    state.model = GcRef(r, model);
    state.modelAddr = reinterpret_cast<std::uintptr_t>(model);
    state.modelName = NameOf(r, model);
    state.known = state.modelName.find("101029") != std::string::npos;

    struct Candidate {
        Object* rr{};
        Object* orig{};
        std::string rendererName;
        std::string path;
        int layerHash{};
        int vertexCount{};
        int subMeshCount{};
        bool legacy{};
        bool shadow{};
        std::vector<std::string> boneNames;
        std::vector<std::string> materialNames;
        std::vector<std::string> submeshKeys;
    };
    std::vector<Candidate> candidates;
    std::map<std::string, int> duplicates;
    std::vector<std::string> signature;
    signature.push_back(detail::StripCloneSuffix(state.modelName));

    const auto renderers = CollectSkinnedRenderers(r, model);
    for (auto* rr : renderers) {
        if (!rr || !Alive(r, rr)) continue;
        const std::string name = NameOf(r, rr);
        if (name.starts_with("AzurLua_Preview_") || name.starts_with("AzurLua_") || name.starts_with("CabbirdParts_")) continue;
        auto* mesh = Call(r, rr, "get_sharedMesh", "UnityEngine.Mesh");
        if (!mesh || !Alive(r, mesh)) continue;
        const std::string meshName = NameOf(r, mesh);
        if (meshName.find("azlua_cut_") != std::string::npos || meshName.find("cabbird_cut_") != std::string::npos) continue;

        Candidate candidate;
        candidate.rr = rr;
        candidate.orig = mesh;
        candidate.rendererName = name;
        candidate.vertexCount = r.Value<int>(Call(r, mesh, "get_vertexCount", "System.Int32"));
        candidate.subMeshCount = r.Value<int>(Call(r, mesh, "get_subMeshCount", "System.Int32"));
        candidate.path = detail::TransformPath(r, rr, model);
        ++duplicates[candidate.path];
        candidate.path += "#" + std::to_string(duplicates[candidate.path]);
        candidate.legacy = state.known &&
            ((name == "mesh_clothtrans" && candidate.vertexCount == 17692) ||
             (name == "mesh_clothtrans01" && candidate.vertexCount == 1796));
        candidate.shadow = LowerAscii(name).find("shadowproxy") != std::string::npos;
        candidate.boneNames = ReadBoneNames(r, rr);
        candidate.materialNames = ReadMaterialNames(r, rr);

        std::string shape = candidate.path + "|" + meshName + "|" + std::to_string(candidate.vertexCount) + "|" + std::to_string(candidate.subMeshCount);
        for (int sub = 0; sub < candidate.subMeshCount; ++sub) {
            auto* desc = Call(r, mesh, "GetSubMesh", "UnityEngine.Rendering.SubMeshDescriptor", {"System.Int32"}, {&sub});
            const auto info = ReadSubMesh(r, desc);
            shape += "|" + std::to_string(info.indexStart) + ":" + std::to_string(info.indexCount) + ":" + std::to_string(info.baseVertex);
        }
        for (const auto& bone : candidate.boneNames) shape += "|" + bone;
        signature.push_back(shape);
        candidates.push_back(std::move(candidate));
    }
    Require(!candidates.empty(), "No editable character renderers");
    std::string joined;
    for (std::size_t i = 0; i < signature.size(); ++i) {
        if (i) joined += '\n';
        joined += signature[i];
    }
    state.profile = GroupHash(joined, "p_") + "_";

    // Prepare geometry and groups for each renderer.
    bool anyLegacyItem = false;
    for (std::size_t index = 0; index < candidates.size(); ++index) {
        auto& candidate = candidates[index];
        if (candidate.shadow) continue;
        PartItem item;
        item.rr = GcRef(r, candidate.rr);
        item.orig = GcRef(r, candidate.orig);
        item.rrAddr = reinterpret_cast<std::uintptr_t>(candidate.rr);
        item.origAddr = reinterpret_cast<std::uintptr_t>(candidate.orig);
        item.path = candidate.path;
        item.rendererName = candidate.rendererName;
        item.legacy = candidate.legacy;
        anyLegacyItem = anyLegacyItem || candidate.legacy;
        Require(ReadMeshGeometry(r, candidate.orig, item.geometry), "Character mesh indices are unavailable");
        const int ntri = static_cast<int>(item.geometry.triangles.size());
        std::vector<std::array<int, 3>> unusedSlots;
        (void)unusedSlots;

        std::vector<std::array<float, 4>> weights;
        std::vector<std::array<int, 4>> boneIndices;
        const bool hasWeights = detail::ReadSkinWeights(r, candidate.orig, item.geometry.vertexCount, weights, boneIndices);
        const int subMeshCount = candidate.subMeshCount;
        std::vector<std::string> fallback(static_cast<std::size_t>(std::max(subMeshCount, 1)));
        for (int sub = 0; sub < subMeshCount; ++sub)
            fallback[static_cast<std::size_t>(sub)] = RendererLabel(r, candidate.rr, candidate.materialNames, sub, subMeshCount);

        struct RawGroup { std::string key; std::string raw; std::vector<std::uint8_t> tris; };
        std::map<std::string, RawGroup> rawGroups;
        auto addTri = [&](const std::string& key, const std::string& raw, int tri) {
            auto [it, inserted] = rawGroups.try_emplace(key, RawGroup{key, raw, std::vector<std::uint8_t>(static_cast<std::size_t>(ntri), 0)});
            it->second.tris[static_cast<std::size_t>(tri)] = 1;
        };

        const PreciseMask* precise = nullptr;
        if (candidate.legacy) {
            const auto& mask = LegacyMaskForLayer(candidate.rendererName, ntri);
            if (mask.ntri == ntri) precise = &mask;
        }

        for (int tri = 0; tri < ntri; ++tri) {
            bool matched = false;
            if (precise) {
                for (const auto& [name, bits] : precise->groups) {
                    if (tri < static_cast<int>(bits.size()) && bits[static_cast<std::size_t>(tri)]) {
                        addTri(name, name, tri);
                        matched = true;
                    }
                }
            }
            if (matched) continue;
            std::map<std::string, double> scores;
            if (hasWeights) {
                for (int k = 0; k < 3; ++k) {
                    const auto vertex = item.geometry.triangles[static_cast<std::size_t>(tri)].vertex[k];
                    if (vertex < 0 || vertex >= item.geometry.vertexCount) continue;
                    const auto& bw = weights[static_cast<std::size_t>(vertex)];
                    const auto& bi = boneIndices[static_cast<std::size_t>(vertex)];
                    for (int j = 0; j < 4; ++j) {
                        if (bw[static_cast<std::size_t>(j)] <= 0.f) continue;
                        const int bone = bi[static_cast<std::size_t>(j)];
                        if (bone < 0 || static_cast<std::size_t>(bone) >= candidate.boneNames.size()) continue;
                        const auto branch = BoneBranch(candidate.boneNames[static_cast<std::size_t>(bone)]);
                        if (branch) scores[*branch] += bw[static_cast<std::size_t>(j)];
                    }
                }
            }
            std::string selected;
            double score = 0;
            for (const auto& [name, value] : scores) {
                if (value > score || (value == score && (selected.empty() || name < selected))) {
                    selected = name;
                    score = value;
                }
            }
            if (score < 1.5) selected.clear();
            const int sub = item.geometry.submeshOfTri[static_cast<std::size_t>(tri)];
            const std::string baseLabel = fallback[static_cast<std::size_t>(sub >= 0 && sub < subMeshCount ? sub : 0)];
            std::string plain = baseLabel + (selected.empty() ? std::string{} : " / " + selected);
            std::string full = candidate.path + data::kZhDot + plain;
            addTri(GroupHash(full, "g_"), plain, tri);
        }
        // Whole-renderer group (never editable; listed with the whole suffix).
        {
            const std::string key = GroupHash(candidate.path + " / whole", "g_");
            RawGroup whole{key, fallback[0] + data::kZhWholeSuffix, std::vector<std::uint8_t>(static_cast<std::size_t>(ntri), 1)};
            rawGroups.emplace(key, std::move(whole));
        }

        for (auto& [key, raw] : rawGroups) {
            GroupTri group;
            group.key = key;
            group.raw = raw.raw;
            group.tris = std::move(raw.tris);
            group.size = 0;
            for (auto v : group.tris) group.size += v ? 1 : 0;
            const std::string display = PartNames::Label(group.raw);
            const auto detailPos = display.find(data::kZhDot);
            const std::string detail = detailPos == std::string::npos ? std::string{} : display.substr(detailPos + std::string_view(data::kZhDot).size());
            std::string armRemainder;
            bool arm = false;
            const std::string leftArm = std::string(data::kZhLeft) + data::kZhArm;
            const std::string rightArm = std::string(data::kZhRight) + data::kZhArm;
            if (detail.starts_with(leftArm)) { arm = true; armRemainder = detail.substr(leftArm.size()); }
            else if (detail.starts_with(rightArm)) { arm = true; armRemainder = detail.substr(rightArm.size()); }
            bool clothingArm = false;
            if (display.find(data::kZhCloth) != std::string::npos && arm) {
                clothingArm = armRemainder.empty() ||
                    std::isspace(static_cast<unsigned char>(armRemainder.front())) ||
                    armRemainder.starts_with(data::kZhOpenParen);
            }
            group.editable = !clothingArm &&
                display.find(data::kZhMain) == std::string::npos &&
                display.find(data::kZhOverallSuffix) == std::string::npos;
            item.groupByKey.emplace(group.key, static_cast<int>(item.groups.size()));
            item.groups.push_back(std::move(group));
        }
        state.items.push_back(std::move(item));
    }
    (void)anyLegacyItem;

    // PartGroups.merge_sides: pair matching left/right accessory labels into a single "both sides" group.
    struct SideRef { std::size_t item; std::string key; };
    struct Bucket { std::string label; std::vector<SideRef> left, right; };
    std::map<std::string, Bucket> buckets;
    for (std::size_t ii = 0; ii < state.items.size(); ++ii) {
        auto& item = state.items[ii];
        for (auto& group : item.groups) {
            if (!group.editable) continue;
            const std::string display = PartNames::Label(group.raw);
            const auto left = display.find(data::kZhLeft);
            const auto right = display.find(data::kZhRight);
            const bool hasLeft = left != std::string::npos, hasRight = right != std::string::npos;
            if (hasLeft == hasRight) continue;
            std::string label = display;
            label.replace(hasLeft ? left : right, std::string_view(hasLeft ? data::kZhLeft : data::kZhRight).size(), data::kZhBoth);
            const std::string identity = PairPathKey(item.path) + " / " + label;
            auto& bucket = buckets[identity];
            bucket.label = label;
            (hasLeft ? bucket.left : bucket.right).push_back({ii, group.key});
        }
    }
    for (auto& [identity, bucket] : buckets) {
        if (bucket.left.size() != 1 || bucket.right.size() != 1) continue;
        const std::string key = GroupHash("paired / " + identity, "g_");
        auto& leftRef = bucket.left.front();
        auto& rightRef = bucket.right.front();
        std::vector<std::string> children{leftRef.key, rightRef.key};
        std::sort(children.begin(), children.end());
        state.pairs[key] = children;
        for (const auto& ref : {leftRef, rightRef}) {
            auto& item = state.items[ref.item];
            auto existing = item.groupByKey.find(key);
            std::vector<std::uint8_t> combined(static_cast<std::size_t>(item.geometry.triangles.size()), 0);
            std::size_t count = 0;
            if (existing != item.groupByKey.end()) {
                combined = item.groups[static_cast<std::size_t>(existing->second)].tris;
            }
            for (const auto& childKey : children) {
                auto child = item.groupByKey.find(childKey);
                if (child == item.groupByKey.end()) continue;
                auto& childGroup = item.groups[static_cast<std::size_t>(child->second)];
                for (std::size_t t = 0; t < combined.size() && t < childGroup.tris.size(); ++t)
                    if (childGroup.tris[t]) combined[t] = 1;
                childGroup.editable = false; // kept in mask.groups but removed from editable groups
            }
            for (auto v : combined) count += v ? 1 : 0;
            GroupTri paired{key, bucket.label, std::move(combined), static_cast<int>(count), true};
            if (existing != item.groupByKey.end()) {
                item.groups[static_cast<std::size_t>(existing->second)] = std::move(paired);
            } else {
                item.groupByKey.emplace(key, static_cast<int>(item.groups.size()));
                item.groups.push_back(std::move(paired));
            }
        }
    }

    // Remove stale pair children that were merged away from global editable set; collect labels.
    for (const auto& item : state.items) {
        for (const auto& group : item.groups) {
            if (!group.editable) continue;
            state.labels.emplace(group.key, group.raw);
        }
    }

    // Precompute per-triangle pick target (smallest editable group, key tie-break).
    for (auto& item : state.items) {
        const int ntri = static_cast<int>(item.geometry.triangles.size());
        item.pickGroup.assign(static_cast<std::size_t>(ntri), -1);
        for (int tri = 0; tri < ntri; ++tri) {
            int best = -1;
            int bestSize = 0;
            std::string bestKey;
            for (std::size_t gi = 0; gi < item.groups.size(); ++gi) {
                const auto& group = item.groups[gi];
                if (!group.editable || tri >= static_cast<int>(group.tris.size()) || !group.tris[static_cast<std::size_t>(tri)]) continue;
                if (best < 0 || group.size < bestSize || (group.size == bestSize && group.key < bestKey)) {
                    best = static_cast<int>(gi);
                    bestSize = group.size;
                    bestKey = group.key;
                }
            }
            item.pickGroup[static_cast<std::size_t>(tri)] = best;
        }
    }

    // Global editable group list for UI (sorted by translated label).
    std::map<std::string, bool> editableAny;
    for (const auto& item : state.items)
        for (const auto& group : item.groups)
            if (group.editable) editableAny[group.key] = true;
    for (const auto& [key, editable] : editableAny) {
        if (!editable) continue;
        const auto labelIt = state.labels.find(key);
        if (labelIt == state.labels.end()) continue;
        UiGroupInfo info;
        info.key = key;
        info.raw = labelIt->second;
        info.display = DisplayLabelForKey(key, info.raw);
        info.editable = true;
        state.groups.push_back(std::move(info));
    }
    std::sort(state.groups.begin(), state.groups.end(), [](const UiGroupInfo& a, const UiGroupInfo& b) {
        if (a.display != b.display) return a.display < b.display;
        return a.key < b.key;
    });
}

} // namespace partshide
