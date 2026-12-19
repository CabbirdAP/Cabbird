#pragma once

#include "model_state.hpp"

#include <map>
#include <string>
#include <vector>

namespace partshide {

inline Object* GetSharedMesh(Runtime& r, Object* renderer) {
    return Call(r, renderer, "get_sharedMesh", "UnityEngine.Mesh");
}
inline void SetSharedMesh(Runtime& r, Object* renderer, Object* mesh) {
    InvokeVoid(r, renderer, "set_sharedMesh", {"UnityEngine.Mesh"}, {mesh});
}

inline void DestroyCut(Runtime& r, PartItem& item) {
    if (item.cut) {
        auto* cut = item.cut.Get(r);
        if (cut && Alive(r, cut)) {
            if (auto* rr = item.rr.Get(r); rr && Alive(r, rr)) {
                auto* current = GetSharedMesh(r, rr);
                if (current && reinterpret_cast<std::uintptr_t>(current) == item.cutAddr && item.orig) {
                    if (auto* orig = item.orig.Get(r); orig && Alive(r, orig)) SetSharedMesh(r, rr, orig);
                }
            }
            DestroyObject(r, cut);
        }
    }
    item.cut.Clear();
    item.cutAddr = 0;
    item.cutSig.clear();
}

// Restores every rendered mesh we replaced and releases the cut cache of this model.
inline void RestoreModel(Runtime& r, ModelState& state) {
    for (auto& item : state.items) {
        auto* rr = item.rr.Get(r);
        auto* cut = item.cut ? item.cut.Get(r) : nullptr;
        if (rr && Alive(r, rr) && cut && Alive(r, cut)) {
            auto* current = GetSharedMesh(r, rr);
            if (current && reinterpret_cast<std::uintptr_t>(current) == item.cutAddr) {
                if (auto* orig = item.orig.Get(r); orig && Alive(r, orig)) SetSharedMesh(r, rr, orig);
            }
        }
    }
    for (auto& item : state.items) DestroyCut(r, item);
    state.items.clear();
    state.groups.clear();
    state.labels.clear();
    state.pairs.clear();
    state.model.Clear();
    state.modelAddr = 0;
    state.modelName.clear();
    state.profile.clear();
    state.known = false;
}

// Applies the hidden group configuration by swapping each renderer to a collapsed-triangle mesh clone.
// Returns the number of hidden triangles across all renderers. Throws on managed failures.
inline int ApplyHiddenConfig(Runtime& r, ModelState& state, const std::map<std::string, bool>& cfg) {
    int hiddenTotal = 0;
    for (auto& item : state.items) {
        auto* rr = item.rr.Get(r);
        auto* orig = item.orig.Get(r);
        if (!rr || !Alive(r, rr) || !orig || !Alive(r, orig)) continue;
        const int ntri = static_cast<int>(item.geometry.triangles.size());
        std::vector<std::uint8_t> keep(static_cast<std::size_t>(ntri), 1);
        std::vector<std::string> hiddenKeys;
        for (const auto& group : item.groups) {
            if (!group.editable) continue;
            const auto it = cfg.find(group.key);
            if (it == cfg.end() || !it->second) continue;
            bool touched = false;
            for (int t = 0; t < ntri; ++t) {
                if (t < static_cast<int>(group.tris.size()) && group.tris[static_cast<std::size_t>(t)] && keep[static_cast<std::size_t>(t)]) {
                    keep[static_cast<std::size_t>(t)] = 0;
                    touched = true;
                }
            }
            if (touched) hiddenKeys.push_back(group.key);
        }
        std::sort(hiddenKeys.begin(), hiddenKeys.end());
        hiddenKeys.erase(std::unique(hiddenKeys.begin(), hiddenKeys.end()), hiddenKeys.end());
        int hidden = 0;
        for (auto v : keep) hidden += v ? 0 : 1;
        hiddenTotal += hidden;
        if (hidden == 0) {
            if (item.cut) {
                // Put the original back before releasing the cut mesh.
                SetSharedMesh(r, rr, orig);
                DestroyCut(r, item);
            } else {
                auto* current = GetSharedMesh(r, rr);
                if (current != orig) {
                    // The game assigned a new mesh; leave it for the model refresh pass.
                }
            }
            continue;
        }
        std::string sig;
        for (const auto& key : hiddenKeys) {
            if (!sig.empty()) sig += '|';
            sig += key;
        }
        if (!item.cut || item.cutSig != sig) {
            auto* clone = InstantiateMesh(r, orig, "cabbird_cut_parts_" + std::to_string(static_cast<std::uint64_t>(item.rrAddr) ^ std::hash<std::string>{}(sig)));
            try {
                PatchMeshIndices(r, clone, item.geometry, keep, item.geometry.stride);
            } catch (...) {
                DestroyObject(r, clone);
                throw;
            }
            DestroyCut(r, item);
            try {
                item.cut = GcRef(r, clone);
            } catch (...) {
                DestroyObject(r, clone);
                throw;
            }
            item.cutAddr = reinterpret_cast<std::uintptr_t>(clone);
            item.cutSig = sig;
        }
        auto* cut = item.cut.Get(r);
        auto* current = GetSharedMesh(r, rr);
        if (cut && reinterpret_cast<std::uintptr_t>(current) != item.cutAddr) SetSharedMesh(r, rr, cut);
    }
    return hiddenTotal;
}

} // namespace partshide
