#pragma once

#include "ps_runtime.hpp"

#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace partshide {

struct TriRef {
    int slot{};                  // index-buffer slot of the first index of this triangle
    std::array<int, 3> vertex{}; // source vertex indices (with baseVertex applied)
};

struct IndexSlot {
    int slot{};
};

struct MeshGeometry {
    int vertexCount{};
    int subMeshCount{};
    int stride{2};
    std::vector<std::uint32_t> indices;
    std::vector<TriRef> triangles; // triangle-topology triangles across submeshes
    std::vector<int> submeshOfTri;
};

// Returns true if the renderer still refers to a live object.
inline Object* GetTransform(Runtime& r, Object* component) { return Call(r, component, "get_transform", "UnityEngine.Transform"); }

inline Object* GetGameObject(Runtime& r, Object* component) { return Call(r, component, "get_gameObject", "UnityEngine.GameObject"); }

inline Object* GetIndexBuffer(Runtime& r, Object* mesh) {
    // Unity exposes a whole-mesh index buffer without arguments; older wrappers bind GetIndexBuffer(int).
    if (r.TryMethod("UnityEngine.Mesh", "GetIndexBuffer", "UnityEngine.GraphicsBuffer", {}, false)) {
        return Call(r, mesh, "GetIndexBuffer", "UnityEngine.GraphicsBuffer");
    }
    int submesh = 0;
    return Call(r, mesh, "GetIndexBuffer", "UnityEngine.GraphicsBuffer", {"System.Int32"}, {&submesh});
}

inline Object* GetVertexBuffer(Runtime& r, Object* mesh, int stream) {
    return Call(r, mesh, "GetVertexBuffer", "UnityEngine.GraphicsBuffer", {"System.Int32"}, {&stream});
}

struct SubMeshInfo {
    int indexStart{};
    int indexCount{};
    int firstVertex{};
    int vertexCount{};
    int baseVertex{};
    int topology{};
};

inline SubMeshInfo ReadSubMesh(Runtime& r, Object* descriptor) {
    SubMeshInfo info;
    // UnityEngine.Rendering.SubMeshDescriptor.topology is UnityEngine.MeshTopology (not under
    // UnityEngine.Rendering); IL2CPP exposes it through the get_topology accessor. Accept either
    // type name, then the backing field, and fall back to Triangles if none resolves.
    auto* cls = r.Api().v1.il2cpp_object_get_class(descriptor);
    bool topologyRead = false;
    for (const char* type : {"UnityEngine.MeshTopology", "UnityEngine.Rendering.MeshTopology"}) {
        if (r.TryMethod(cls, "get_topology", type, {}, false)) {
            info.topology = r.Value<int>(Call(r, descriptor, "get_topology", type));
            topologyRead = true;
            break;
        }
        for (const char* field : {"topology", "<topology>k__BackingField"}) {
            if (r.TryField(cls, field, type)) {
                info.topology = r.Value<int>(r.FieldBox(descriptor, field, type));
                topologyRead = true;
                break;
            }
        }
        if (topologyRead) break;
    }
    if (!topologyRead) info.topology = r.Enum("UnityEngine.MeshTopology", "Triangles");
    info.indexStart = r.Value<int>(Call(r, descriptor, "get_indexStart", "System.Int32"));
    info.indexCount = r.Value<int>(Call(r, descriptor, "get_indexCount", "System.Int32"));
    info.firstVertex = r.Value<int>(Call(r, descriptor, "get_firstVertex", "System.Int32"));
    info.vertexCount = r.Value<int>(Call(r, descriptor, "get_vertexCount", "System.Int32"));
    if (r.TryMethod(cls, "get_baseVertex", "System.Int32", {}, false)) {
        info.baseVertex = r.Value<int>(Call(r, descriptor, "get_baseVertex", "System.Int32"));
    } else if (r.TryField(cls, "baseVertex", "System.Int32")) {
        // SubMeshDescriptor exposes baseVertex as a field on some Unity builds.
        info.baseVertex = r.Value<int>(r.FieldBox(descriptor, "baseVertex", "System.Int32"));
    } else {
        info.baseVertex = 0;
    }
    return info;
}

inline bool ReadMeshGeometry(Runtime& r, Object* mesh, MeshGeometry& geometry) {
    if (!mesh || !Alive(r, mesh)) return false;
    geometry = {};
    geometry.vertexCount = r.Value<int>(Call(r, mesh, "get_vertexCount", "System.Int32"));
    geometry.subMeshCount = r.Value<int>(Call(r, mesh, "get_subMeshCount", "System.Int32"));
    if (geometry.vertexCount <= 0 || geometry.subMeshCount <= 0 || geometry.subMeshCount > 256) return false;

    const int trianglesTopology = r.Enum("UnityEngine.MeshTopology", "Triangles");
    Object* buffer = GetIndexBuffer(r, mesh);
    if (!buffer) return false;
    // Native GraphicsBuffer must be disposed on every exit path, including exceptions.
    struct BufferGuard {
        Runtime& r;
        Object* buffer;
        ~BufferGuard() {
            if (buffer) {
                try { InvokeVoid(r, buffer, "Dispose"); } catch (...) {}
            }
        }
    } guard{r, buffer};
    const int count = r.Value<int>(Call(r, buffer, "get_count", "System.Int32"));
    const int stride = r.Value<int>(Call(r, buffer, "get_stride", "System.Int32"));
    if (count <= 0 || (stride != 2 && stride != 4) || count > 40000000) return false;
    geometry.stride = stride;
    auto* bytes = r.Array(r.Class("System.Byte"), static_cast<std::size_t>(count) * static_cast<std::size_t>(stride));
    InvokeVoid(r, buffer, "GetData", {"System.Array"}, {bytes});
    {
        PinnedArray pinned(r, bytes);
        const auto* raw = pinned.Typed<std::uint8_t>();
        geometry.indices.resize(static_cast<std::size_t>(count));
        if (stride == 2) {
            for (int i = 0; i < count; ++i) {
                std::uint16_t value{};
                std::memcpy(&value, raw + static_cast<std::size_t>(i) * 2, 2);
                geometry.indices[static_cast<std::size_t>(i)] = value;
            }
        } else {
            std::memcpy(geometry.indices.data(), raw, static_cast<std::size_t>(count) * 4);
        }
    }

    for (int sub = 0; sub < geometry.subMeshCount; ++sub) {
        auto* desc = Call(r, mesh, "GetSubMesh", "UnityEngine.Rendering.SubMeshDescriptor", {"System.Int32"}, {&sub});
        if (!desc) continue;
        const auto info = ReadSubMesh(r, desc);
        if (info.topology != trianglesTopology) continue;
        if (info.indexCount < 0 || info.indexStart < 0 || info.indexCount % 3 != 0 ||
            info.indexStart + info.indexCount > count)
            continue;
        for (int slot = info.indexStart; slot + 2 < info.indexStart + info.indexCount; slot += 3) {
            TriRef tri{};
            tri.slot = slot;
            bool valid = true;
            for (int k = 0; k < 3; ++k) {
                const auto index = static_cast<int>(geometry.indices[static_cast<std::size_t>(slot + k)]);
                const int vertex = index + info.baseVertex;
                if (vertex < 0 || vertex >= geometry.vertexCount) { valid = false; break; }
                tri.vertex[k] = vertex;
            }
            if (!valid) continue; // never keep a triangle with a zeroed out-of-range corner
            geometry.triangles.push_back(tri);
            geometry.submeshOfTri.push_back(sub);
        }
    }
    return !geometry.triangles.empty();
}

inline Object* InstantiateMesh(Runtime& r, Object* original, const std::string& name) {
    auto* copy = CallStatic(r, "UnityEngine.Object", "Instantiate", "UnityEngine.Object", {"UnityEngine.Object"}, {original});
    Require(copy != nullptr && HasType(r, copy, "UnityEngine.Mesh"), "Cannot clone UnityEngine.Mesh");
    InvokeVoid(r, copy, "set_name", {"System.String"}, {MakeString(r, name)});
    return copy;
}

inline void DestroyObject(Runtime& r, Object* object) {
    if (!object) return;
    try {
        CallStatic(r, "UnityEngine.Object", "Destroy", "System.Void", {"UnityEngine.Object"}, {object});
    } catch (...) {}
}

// Collapse excluded triangles by writing the index buffer of a cloned mesh (MeshAccess.patch).
inline void PatchMeshIndices(Runtime& r, Object* mesh, const MeshGeometry& geometry,
                             const std::vector<std::uint8_t>& keep, int stride) {
    const int count = static_cast<int>(geometry.indices.size());
    std::vector<std::uint32_t> values(geometry.indices.begin(), geometry.indices.end());
    for (std::size_t t = 0; t < geometry.triangles.size(); ++t) {
        if (t < keep.size() && keep[t]) continue;
        const int slot = geometry.triangles[t].slot;
        if (slot + 2 >= count) continue;
        values[static_cast<std::size_t>(slot) + 1] = values[static_cast<std::size_t>(slot)];
        values[static_cast<std::size_t>(slot) + 2] = values[static_cast<std::size_t>(slot)];
    }
    Object* typed = nullptr;
    if (stride == 2) {
        std::vector<std::uint16_t> narrow(static_cast<std::size_t>(count));
        for (int i = 0; i < count; ++i) narrow[static_cast<std::size_t>(i)] = static_cast<std::uint16_t>(values[static_cast<std::size_t>(i)]);
        typed = MakeArrayRaw(r, "System.UInt16", static_cast<std::size_t>(count), narrow.data(), 2);
    } else {
        typed = MakeArrayRaw(r, "System.UInt32", static_cast<std::size_t>(count), values.data(), 4);
    }
    Object* buffer = GetIndexBuffer(r, mesh);
    Require(buffer != nullptr, "Cloned mesh index buffer unavailable");
    try {
        InvokeVoid(r, buffer, "SetData", {"System.Array"}, {typed});
    } catch (...) {
        try { InvokeVoid(r, buffer, "Dispose"); } catch (...) {}
        throw;
    }
    InvokeVoid(r, buffer, "Dispose");
}

} // namespace partshide
