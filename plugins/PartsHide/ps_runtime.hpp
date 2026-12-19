#pragma once

#include "cabbird/plugin_support/native_runtime.hpp"
#include "cabbird/sdk/services/game_lifecycle.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <array>
#include <string>
#include <utility>
#include <vector>

namespace partshide {

using cabbird::plugins::native::Cache;
using cabbird::plugins::native::Object;
using cabbird::plugins::native::Require;
using cabbird::sdk::StringView;

struct Vec2 { float x{}, y{}; };
struct Vec3 { float x{}, y{}, z{}; };
struct Quat { float x{}, y{}, z{}, w{1}; };
struct Color4 { float r{}, g{}, b{}, a{1}; };
struct Bounds { Vec3 center{}, extents{}; };
static_assert(sizeof(Vec2) == 8 && sizeof(Vec3) == 12 && sizeof(Quat) == 16 && sizeof(Color4) == 16 && sizeof(Bounds) == 24);

inline bool Near(float a, float b) { return std::fabs(a - b) < 1e-5f; }
inline bool Near(const Vec3& a, const Vec3& b) { return Near(a.x, b.x) && Near(a.y, b.y) && Near(a.z, b.z); }
inline bool Near(const Quat& a, const Quat& b) {
    return Near(a.x, b.x) && Near(a.y, b.y) && Near(a.z, b.z) && Near(a.w, b.w);
}
inline Vec3 Add(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 Sub(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 Mul(const Vec3& a, float k) { return {a.x * k, a.y * k, a.z * k}; }
inline float Dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 Cross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float Length(const Vec3& a) { return std::sqrt(Dot(a, a)); }

class Runtime final : public cabbird::plugins::native::Runtime {
    const CabbirdIl2CppServiceV2* service_{};
public:
    Runtime(const CabbirdIl2CppApiV2& api, Cache* cache, const CabbirdIl2CppServiceV2* service)
        : cabbird::plugins::native::Runtime(api, cache), service_(service) {
        Require(service && service->release_handles, "IL2CPP GC release service unavailable");
    }
    const CabbirdIl2CppServiceV2* Service() const noexcept { return service_; }
    using cabbird::plugins::native::Runtime::Invoke;
    using cabbird::plugins::native::Runtime::Method;
};

inline Object* InvokeWithArgs(Runtime& r, const CabbirdMethodInfoV1* method, Object* object, std::initializer_list<const void*> args) {
    std::array<void*, 16> storage{};
    Require(args.size() <= storage.size(), "Managed invocation has too many arguments");
    std::size_t index = 0;
    for (const void* arg : args) storage[index++] = const_cast<void*>(arg);
    return r.Invoke(method, object, std::span<void* const>(storage.data(), index));
}
inline Object* Call(Runtime& r, Object* object, const char* name, const char* result,
                    std::initializer_list<std::string_view> parameters = {}, std::initializer_list<const void*> args = {}) {
    Require(object != nullptr, std::string(name) + " receiver is unavailable");
    const auto* method = r.Method(r.Api().v1.il2cpp_object_get_class(object), name, result, parameters);
    return InvokeWithArgs(r, method, object, args);
}
inline Object* CallStatic(Runtime& r, std::string_view type, const char* name, const char* result,
                          std::initializer_list<std::string_view> parameters = {}, std::initializer_list<const void*> args = {}) {
    const auto* method = r.Method(type, name, result, parameters, true);
    return InvokeWithArgs(r, method, nullptr, args);
}
inline bool Alive(Runtime& r, Object* object) {
    if (!object) return false;
    return r.Value<bool>(r.Invoke(r.Method("UnityEngine.Object", "op_Implicit", "System.Boolean", {"UnityEngine.Object"}, true), nullptr, {object}));
}
inline Object* InvokeVoid(Runtime& r, Object* object, const char* name,
                          std::initializer_list<std::string_view> parameters = {}, std::initializer_list<const void*> args = {}) {
    return Call(r, object, name, "System.Void", parameters, args);
}

template <class T> T Unbox(Runtime& r, Object* boxed, const char* type) {
    Require(boxed != nullptr, std::string("Boxed ") + type + " is null");
    Require(r.TypeName(boxed) == type, std::string("Boxed value type mismatch: ") + type);
    T value{};
    std::memcpy(&value, r.Payload(boxed, sizeof(T)), sizeof(T));
    return value;
}
inline std::string ReadString(Runtime& r, Object* object) {
    if (!object) return {};
    auto text = r.View().ReadString(object, 1u << 20);
    return text ? *text : std::string{};
}
// GameObject.name / Object names are bounded game data; reject oversized strings.
inline std::string NameOf(Runtime& r, Object* object) {
    if (!object) return {};
    auto* value = Call(r, object, "get_name", "System.String");
    if (!value) return {};
    auto text = r.View().ReadString(value, 4096);
    return text ? *text : std::string{};
}
inline bool HasType(Runtime& r, Object* object, std::string_view type) {
    return object && r.Is(object, r.Class(type));
}

class GcRef {
    const CabbirdIl2CppServiceV2* service_{};
    CabbirdIl2CppGCHandleV1 handle_{};
    void Reset() noexcept {
        if (handle_ && service_) service_->release_handles(service_->user, &handle_, 1);
        handle_ = nullptr;
    }
public:
    GcRef() = default;
    GcRef(Runtime& r, Object* object, bool pinned = false) : service_(r.Service()) {
        if (object) {
            handle_ = r.Api().v1.il2cpp_gchandle_new(object, pinned);
            Require(handle_ != nullptr, "GC handle unavailable");
        }
    }
    GcRef(const GcRef&) = delete;
    GcRef& operator=(const GcRef&) = delete;
    GcRef(GcRef&& other) noexcept : service_(other.service_), handle_(std::exchange(other.handle_, nullptr)) {}
    GcRef& operator=(GcRef&& other) noexcept {
        if (this != &other) { Reset(); service_ = other.service_; handle_ = std::exchange(other.handle_, nullptr); }
        return *this;
    }
    ~GcRef() { Reset(); }
    explicit operator bool() const { return handle_ != nullptr; }
    Object* Get(Runtime& r) const { return handle_ ? r.Keep(r.Api().v1.il2cpp_gchandle_get_target(handle_)) : nullptr; }
    void Clear() { Reset(); }
};

// Temporarily pins a managed array to read or fill raw element storage.
class PinnedArray {
    Runtime& r_;
    CabbirdIl2CppGCHandleV1 handle_{};
    void* address_{};
public:
    PinnedArray(Runtime& r, Object* array) : r_(r) {
        Require(array != nullptr, "Managed array is null");
        handle_ = r.Api().v1.il2cpp_gchandle_new(array, true);
        Require(handle_ != nullptr, "Pinned array handle unavailable");
        int zero = 0;
        intptr_t address = r.Value<intptr_t>(
            r.Invoke(r.Method("System.Runtime.InteropServices.Marshal", "UnsafeAddrOfPinnedArrayElement", "System.IntPtr",
                              {"System.Array", "System.Int32"}, true), nullptr, {array, &zero}), "System.IntPtr");
        Require(address != 0, "Pinned array address unavailable");
        address_ = reinterpret_cast<void*>(address);
    }
    PinnedArray(const PinnedArray&) = delete;
    PinnedArray& operator=(const PinnedArray&) = delete;
    ~PinnedArray() { if (handle_) r_.Service()->release_handles(r_.Service()->user, &handle_, 1); }
    void* Data() const { return address_; }
    template <class T> T* Typed() const { return static_cast<T*>(address_); }
};

inline std::size_t ArrayLength(Runtime& r, Object* array) {
    Require(array != nullptr && r.Api().v1.il2cpp_array_length, "Managed array unavailable");
    return r.Api().v1.il2cpp_array_length(array);
}
inline Object* MakeArrayRaw(Runtime& r, std::string_view elementType, std::size_t count, const void* bytes, std::size_t stride) {
    auto* cls = r.Class(elementType);
    std::uint32_t alignment{};
    const auto size = r.Api().il2cpp_class_value_size(cls, &alignment);
    Require(count <= 2000000 && (size <= 0 || static_cast<std::size_t>(size) == stride), "Managed array element layout differs");
    auto* array = r.Array(cls, count);
    Require(array != nullptr, "Managed array allocation failed");
    if (count) {
        PinnedArray pinned(r, array);
        std::memcpy(pinned.Data(), bytes, count * stride);
    }
    return array;
}
inline Object* MakeString(Runtime& r, const std::string& text) { return r.String(text); }

inline Object* NewStruct(Runtime& r, std::string_view type) { return r.New(type, false); }
inline Object* MakeVec3(Runtime& r, const Vec3& v) {
    auto* boxed = r.New("UnityEngine.Vector3", false);
    float x = v.x, y = v.y, z = v.z;
    InvokeVoid(r, boxed, ".ctor", {"System.Single", "System.Single", "System.Single"}, {&x, &y, &z});
    return boxed;
}
inline Object* MakeQuat(Runtime& r, const Quat& q) {
    auto* boxed = r.New("UnityEngine.Quaternion", false);
    float x = q.x, y = q.y, z = q.z, w = q.w;
    InvokeVoid(r, boxed, ".ctor", {"System.Single", "System.Single", "System.Single", "System.Single"}, {&x, &y, &z, &w});
    return boxed;
}
inline Vec3 ReadVec3(Runtime& r, Object* boxed) { return Unbox<Vec3>(r, boxed, "UnityEngine.Vector3"); }
inline Quat ReadQuat(Runtime& r, Object* boxed) { return Unbox<Quat>(r, boxed, "UnityEngine.Quaternion"); }

inline bool PointInBounds(const Vec3& point, const Bounds& bounds) {
    return std::fabs(point.x - bounds.center.x) <= bounds.extents.x &&
           std::fabs(point.y - bounds.center.y) <= bounds.extents.y &&
           std::fabs(point.z - bounds.center.z) <= bounds.extents.z;
}

} // namespace partshide
