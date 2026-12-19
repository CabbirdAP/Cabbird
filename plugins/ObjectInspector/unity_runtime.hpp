#pragma once

#include "math_gizmo.hpp"
#include "cabbird/sdk/cpp.hpp"
#include "cabbird/sdk/services/il2cpp.h"
#include "cabbird/sdk/services/unity.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace object_inspector {

using Il2CppObject = CabbirdIl2CppObjectV1;
using Il2CppClass = CabbirdIl2CppClassV1;
using Il2CppType = CabbirdIl2CppTypeV1;
using Il2CppField = CabbirdFieldInfoV1;
using Il2CppMethod = CabbirdMethodInfoV1;
using Il2CppGCHandle = CabbirdIl2CppGCHandleV1;

// Unity unmanaged value-type layouts (verified Unity 2022.3 standard ABI).
struct UnityVec2 { float x{}, y{}; };
struct UnityVec3 { float x{}, y{}, z{}; };
struct UnityVec4 { float x{}, y{}, z{}, w{}; };
struct UnityQuat { float x{}, y{}, z{}, w{1.f}; };
struct UnityColor { float r{}, g{}, b{}, a{1.f}; };
struct UnityColor32 { uint8_t r{}, g{}, b{}, a{255}; };
struct UnityRect { float x{}, y{}, w{}, h{}; };
struct UnityBounds { UnityVec3 center{}; UnityVec3 extents{}; };
struct UnityLayerMask { int32_t bits{}; };
struct UnityVec2Int { int32_t x{}, y{}; };
struct UnityVec3Int { int32_t x{}, y{}, z{}; };
struct UnityRectInt { int32_t x{}, y{}, w{}, h{}; };
struct UnityMat4 { float m[16]{}; };
struct UnityRay { UnityVec3 origin{}; UnityVec3 direction{}; };
struct UnityScene { int32_t handle{}; };

static_assert(sizeof(UnityVec2) == 8);
static_assert(sizeof(UnityVec3) == 12);
static_assert(sizeof(UnityVec4) == 16);
static_assert(sizeof(UnityQuat) == 16);
static_assert(sizeof(UnityColor) == 16);
static_assert(sizeof(UnityColor32) == 4);
static_assert(sizeof(UnityRect) == 16);
static_assert(sizeof(UnityBounds) == 24);
static_assert(sizeof(UnityLayerMask) == 4);
static_assert(sizeof(UnityVec2Int) == 8);
static_assert(sizeof(UnityVec3Int) == 12);
static_assert(sizeof(UnityRectInt) == 16);
static_assert(sizeof(UnityMat4) == 64);
static_assert(sizeof(UnityRay) == 24);

inline Vec3 FromUnity(const UnityVec3& v) noexcept {
    return {static_cast<double>(v.x), static_cast<double>(v.y), static_cast<double>(v.z)};
}
inline UnityVec3 ToUnity(const Vec3& v) noexcept {
    return {static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)};
}
inline Quat FromUnity(const UnityQuat& q) noexcept {
    return Quat{static_cast<double>(q.w), static_cast<double>(q.x),
                static_cast<double>(q.y), static_cast<double>(q.z)}.Normalized();
}
inline UnityQuat ToUnity(const Quat& q) noexcept {
    const Quat n = q.Normalized();
    return {static_cast<float>(n.x), static_cast<float>(n.y),
            static_cast<float>(n.z), static_cast<float>(n.w)};
}

// POD-only SEH leaf helpers (compiled with /EHa and noinline so SEH boundaries stay isolated).
namespace seh {

__declspec(noinline) inline bool Invoke(const CabbirdIl2CppApiV2& api, const Il2CppMethod* method,
                   void* instance, void** args, Il2CppObject** outResult,
                   Il2CppObject** outException = nullptr) noexcept {
    if (outResult) *outResult = nullptr;
    if (outException) *outException = nullptr;
    if (!method) return false;
    __try {
        Il2CppObject* exc = nullptr;
        Il2CppObject* res = api.v1.il2cpp_runtime_invoke(method, instance, args, &exc);
        if (outResult) *outResult = res;
        if (outException) *outException = exc;
        return exc == nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (outResult) *outResult = nullptr;
        return false;
    }
}

__declspec(noinline) inline const Il2CppMethod* ResolveVirtual(const CabbirdIl2CppApiV2& api,
                                          Il2CppObject* instance,
                                          const Il2CppMethod* method) noexcept {
    if (!instance || !method) return method;
    __try {
        const uint32_t flags = api.v1.il2cpp_method_get_flags(method, nullptr);
        if ((flags & 0x0010u) != 0) return method; // static
        const Il2CppMethod* virt = api.il2cpp_object_get_virtual_method(instance, method);
        return virt ? virt : method;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return method;
    }
}

__declspec(noinline) inline bool InvokeVirtual(const CabbirdIl2CppApiV2& api, const Il2CppMethod* method,
                          Il2CppObject* instance, void** args, Il2CppObject** outResult,
                          Il2CppObject** outException = nullptr) noexcept {
    const Il2CppMethod* target = instance ? ResolveVirtual(api, instance, method) : method;
    void* thisPtr = instance;
    if (instance && target) {
        __try {
            const uint32_t flags = api.v1.il2cpp_method_get_flags(target, nullptr);
            if ((flags & 0x0010u) == 0) {
                Il2CppClass* targetCls = api.il2cpp_method_get_class(target);
                if (targetCls && api.il2cpp_class_is_valuetype(targetCls)) {
                    void* unboxed = api.v1.il2cpp_object_unbox(instance);
                    if (unboxed) thisPtr = unboxed;
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            thisPtr = instance;
        }
    }
    return Invoke(api, target, thisPtr, args, outResult, outException);
}

__declspec(noinline) inline bool ObjectNew(const CabbirdIl2CppApiV2& api, Il2CppClass* cls,
                      Il2CppObject** outObj) noexcept {
    if (outObj) *outObj = nullptr;
    if (!cls || !outObj) return false;
    __try {
        *outObj = api.il2cpp_object_new(cls);
        return *outObj != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *outObj = nullptr;
        return false;
    }
}

__declspec(noinline) inline bool UnboxCopy(const CabbirdIl2CppApiV2& api, Il2CppObject* boxed,
                      void* dst, size_t size) noexcept {
    if (!boxed || !dst || size == 0) return false;
    __try {
        void* raw = api.v1.il2cpp_object_unbox(boxed);
        if (!raw) return false;
        std::memcpy(dst, raw, size);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) inline bool BoxValue(const CabbirdIl2CppApiV2& api, Il2CppClass* cls,
                     const void* src, size_t size, Il2CppObject** outBoxed) noexcept {
    if (outBoxed) *outBoxed = nullptr;
    if (!cls || !src || size == 0 || !outBoxed) return false;
    __try {
        Il2CppObject* obj = api.il2cpp_object_new(cls);
        if (!obj) return false;
        void* raw = api.v1.il2cpp_object_unbox(obj);
        if (!raw) return false;
        std::memcpy(raw, src, size);
        *outBoxed = obj;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (outBoxed) *outBoxed = nullptr;
        return false;
    }
}

__declspec(noinline) inline bool FieldGetValue(const CabbirdIl2CppApiV2& api, Il2CppObject* obj,
                          Il2CppField* field, void* outBuf) noexcept {
    if (!obj || !field || !outBuf) return false;
    __try {
        api.v1.il2cpp_field_get_value(obj, field, outBuf);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) inline bool FieldSetValue(const CabbirdIl2CppApiV2& api, Il2CppObject* obj,
                          Il2CppField* field, void* inBuf) noexcept {
    if (!obj || !field) return false;
    __try {
        api.il2cpp_field_set_value(obj, field, inBuf);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) inline bool FieldStaticGetValue(const CabbirdIl2CppApiV2& api, Il2CppField* field,
                                void* outBuf) noexcept {
    if (!field || !outBuf) return false;
    __try {
        api.v1.il2cpp_field_static_get_value(field, outBuf);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) inline bool ReadRaw(uintptr_t addr, void* dst, size_t size) noexcept {
    if (!addr || !dst || size == 0) return false;
    __try {
        std::memcpy(dst, reinterpret_cast<const void*>(addr), size);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) inline bool WriteRaw(uintptr_t addr, const void* src, size_t size) noexcept {
    if (!addr || !src || size == 0) return false;
    __try {
        std::memcpy(reinterpret_cast<void*>(addr), src, size);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) inline Il2CppClass* ObjectGetClass(const CabbirdIl2CppApiV2& api, Il2CppObject* obj) noexcept {
    if (!obj) return nullptr;
    __try {
        return api.v1.il2cpp_object_get_class(obj);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

__declspec(noinline) inline bool ReadIl2CppStringLength(const CabbirdIl2CppApiV2& api,
                                                        Il2CppObject* strObj,
                                                        int32_t& outLen) noexcept {
    outLen = 0;
    if (!strObj || !api.v1.il2cpp_string_length) return false;
    __try {
        const int32_t len = api.v1.il2cpp_string_length(strObj);
        if (len < 0) return false;
        outLen = len;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outLen = 0;
        return false;
    }
}

__declspec(noinline) inline bool CopyIl2CppStringSlice(const CabbirdIl2CppApiV2& api,
                                                       Il2CppObject* strObj,
                                                       int32_t offset,
                                                       int32_t count,
                                                       wchar_t* outBuf) noexcept {
    if (!strObj || offset < 0 || count < 0 || !api.v1.il2cpp_string_length || !api.v1.il2cpp_string_chars) {
        return false;
    }
    if (count == 0) return true;
    if (!outBuf) return false;
    __try {
        const int32_t len = api.v1.il2cpp_string_length(strObj);
        if (len < 0 || offset > len || count > (len - offset)) return false;
        const auto* chars = api.v1.il2cpp_string_chars(strObj);
        if (!chars) return false;
        std::memcpy(outBuf, chars + offset, static_cast<size_t>(count) * sizeof(wchar_t));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace seh

// ---------- Shared Data Snapshots (Game -> Render) ----------

enum class ValueKind : uint8_t {
    Unknown = 0,
    Null,
    Bool,
    Int64,
    UInt64,
    Double,
    String,
    Enum,
    Vec2,
    Vec3,
    Vec4,
    Quat,
    Color,
    Rect,
    Bounds,
    Mat4,
    Decimal,
    Pointer,
    ObjectRef,
    ArrayLike
};

struct EnumOption {
    std::string name;
    int64_t value{};
};

struct EnumInfo {
    bool isFlags{};
    std::vector<EnumOption> options;
};

struct MemberEntry {
    std::string id;            // Stable key for edit/backup ("F:DeclType:Name" or "P:DeclType:Name")
    std::string name;
    std::string declaringType;
    std::string typeName;
    bool isProperty{};
    bool isStatic{};
    bool isPublic{};
    bool isInherited{};
    bool canRead{true};
    bool canWrite{};
    bool isLazy{};
    bool isBlacklisted{};
    bool isBoxedValueType{};
    bool hasBackup{};
    ValueKind kind{ValueKind::Unknown};
    std::string displayValue;
    std::string editText;
    uint64_t refObjId{};
    std::string refLabel;
    int32_t arrayCount{-1};
    // Raw pointers for Game-thread write/restore (never dereferenced on Render)
    uintptr_t fieldPtr{};
    uintptr_t declaringClassPtr{};
    uintptr_t propInfoHandleIdx{};
    bool boolVal{};
    int64_t intVal{};
    uint64_t uintVal{};
    double doubleVal{};
    std::array<double, 6> vecVal{};
};

struct MethodParamDesc {
    std::string name;
    std::string typeName;
    bool isByRef{};
    bool isOut{};
    bool isOptional{};
    std::string defaultValue;
};

struct MethodEntry {
    std::string id;
    std::string name;
    std::string declaringType;
    std::string returnType;
    std::string signature;
    bool isStatic{};
    bool isPublic{};
    bool isInherited{};
    bool isSpecial{}; // get_/set_/add_/remove_/op_
    bool isConstructor{};
    bool isSyntheticDefaultCtor{};
    bool isIndexer{};
    bool isGeneric{};
    bool canInvoke{};
    uintptr_t methodPtr{};
    uintptr_t declaringClassPtr{};
    std::vector<std::string> genericParamNames;
    std::vector<MethodParamDesc> params;
};

struct ComponentEntry {
    uint64_t objId{};
    std::string typeName;
    bool hasEnabled{};
    bool enabled{};
};

struct ChildEntry {
    uint64_t objId{};
    std::string name;
    bool activeSelf{};
    bool activeInHierarchy{};
    int32_t childCount{};
};

struct HierarchyNode {
    uint64_t objId{};
    std::string name;
    bool activeSelf{};
    bool activeInHierarchy{};
    int32_t childCount{};
    int32_t depth{};
    bool expanded{};
    bool isSelected{};
};

struct SceneSummary {
    int32_t index{-1}; // -1 for DontDestroyOnLoad
    std::string name;
    int32_t rootCount{};
};

enum class InspectorErrorCode : uint8_t {
    None = 0,
    ObjectDead,
    BackupCaptureFailed,
    BackupVerificationFailed,
    NoMemberBackup,
    DictIndexUnsupported,
    DictKeyNotFound,
    DictKeyAmbiguous,
    ArrayRestoreConflict,
    ListRestoreConflict,
    DictRestoreConflict,
    StructWritebackFailed,
    HookUnavailable,
    HookRefreshFailed,
    NoActiveCamera,
    UguiUnavailable,
    UguiEnumFailed,
    NoPickHits,
    RestorePartialFailed,
    RestoreBudgetExceeded,
    TypeNotFound,
    TypeNotUnityObject,
    FindObjectsUnavailable,
    FindObjectsFailed,
    InvalidValueFormat,
    CollectionInvalidated,
    WriteFailed,
    PropertyGetterFailed,
    InvokeFailed,
    PickTruncated,
    DdolUnverified,
    CollectionReadFailed,
    CollectionTargetChanged,
    CollectionUnverifiedSnapshot,
    PickHardLimit,
    UguiSlowFallback
};

struct ExpectedArrayElement {
    bool enabled{};
    bool expectNullRef{};
    bool hasExpectedValue{};
    uint64_t expectedRefObjId{};
    uint64_t expectedStringObjId{};
    std::string expectedEditText;
    int32_t expectedListCount{-1};
};

inline std::chrono::steady_clock::time_point ComputeBoundedDeadline(
    std::chrono::steady_clock::time_point callerDeadline,
    std::chrono::milliseconds localCap) noexcept {
    const auto localEnd = std::chrono::steady_clock::now() + localCap;
    if (callerDeadline == std::chrono::steady_clock::time_point{}) return localEnd;
    return (callerDeadline < localEnd) ? callerDeadline : localEnd;
}

struct HierarchySnapshot {
    uint64_t revision{};
    std::vector<SceneSummary> scenes;
    int32_t activeSceneIndex{0};
    uint64_t highlightedObjId{};
    std::vector<uint64_t> revealedExpandedIds;
    std::vector<HierarchyNode> nodes;
    bool truncated{};
    bool ddolUnverified{};
    std::string error;
};

struct SearchItem {
    uint64_t objId{};
    std::string name;
    std::string typeName;
    std::string extra;
    bool active{true};
    uintptr_t rawPtr{};
};

struct SearchSnapshot {
    uint64_t revision{};
    size_t page{};
    size_t totalMatched{};
    size_t scannedCount{};
    size_t rawTotal{};
    bool scanComplete{true};
    bool truncated{};
    bool hasNextPage{};
    bool canContinueScan{};
    bool hasMore{};
    std::vector<SearchItem> items;
    std::string error;
    InspectorErrorCode errorCode{InspectorErrorCode::None};
};

struct TypeItem {
    uintptr_t classPtr{};
    std::string assembly;
    std::string fullName;
    bool isValueType{};
    bool isEnum{};
};

struct TypesSnapshot {
    uint64_t revision{};
    size_t page{};
    size_t totalMatched{};
    bool truncated{};
    bool hasNextPage{};
    bool canContinueScan{};
    bool hasMore{};
    std::vector<TypeItem> items;
    std::string error;
};

enum class SnapshotConsumer : uint8_t {
    Ui = 0,
    Mcp = 1
};

struct PickCandidate {
    uint64_t objId{};
    std::string name;
    std::string detail;
    double distance{};
    bool active{true};
    bool isUi{};
    bool hasBounds{};
    std::array<Vec3, 8> boundsCorners{};
    std::array<Vec2, 4> uiCorners{};
};

struct PickSnapshot {
    uint64_t revision{};
    bool isUiMode{};
    float clickX{};
    float clickY{};
    int selectedIndex{-1};
    bool truncated{};
    bool canContinue{};
    std::vector<PickCandidate> hits;
    std::string status;
    InspectorErrorCode statusCode{InspectorErrorCode::None};
};

struct ArrayElemEntry {
    int32_t index{};
    ValueKind kind{ValueKind::Unknown};
    std::string displayValue;
    std::string editText;
    bool canWrite{};
    uint64_t refObjId{};
    uint64_t valueObjId{}; // Exact live Il2CppString* identity for string elements (H2)
    std::string refLabel;
    // Populated for IDictionary entries
    std::string keyDisplay;
    std::string keyEditText;
    uint64_t keyRefObjId{};
    bool keyIsNavigable{};
    std::string keyRefLabel;
};

struct BaseClassEntry {
    uintptr_t classPtr{};
    std::string shortName;
    std::string fullName;
};

struct InspectorTabSnapshot {
    uint64_t tabId{};
    uint64_t objId{};
    uintptr_t staticClassPtr{}; // Non-zero for Static Class Inspector tabs
    uintptr_t classPtr{};       // Always populated from resolved Il2CppClass*
    bool isStaticClass{};
    bool isUnityObject{};
    bool alive{true};
    std::string title;
    std::string fullTypeName;
    std::string assemblyName;
    std::vector<BaseClassEntry> superChain;
    size_t modifiedMemberCount{};
    size_t totalBackupCount{};
    std::string hierarchyPath;
    std::string sceneName;
    std::string tag;
    int32_t layer{};
    uintptr_t rawPtr{};

    bool hasStructParent{};
    uint64_t structParentObjId{};
    std::string structParentLabel;

    bool isGameObject{};
    bool isComponent{};
    uint64_t ownerGameObjectId{};
    uint64_t parentGameObjectId{};
    std::string parentName;
    bool activeSelf{};
    bool activeInHierarchy{};
    bool hasEnabled{};
    bool enabled{};

    bool hasTransform{};
    bool hasOriginalTransform{};
    TransformPose worldPose{};
    Vec3 worldEuler{};
    Vec3 localPos{};
    Vec3 localEuler{};
    Vec3 localScale{1.0, 1.0, 1.0};

    std::vector<ChildEntry> children;
    std::vector<ComponentEntry> components;
    std::vector<MemberEntry> members;
    std::vector<MethodEntry> methods;
    bool membersTruncated{};
    bool membersHitHardLimit{};
    std::unordered_map<std::string, EnumInfo> enumCatalog;

    bool isArrayLike{};
    bool isDictionary{};
    std::string collectionKind; // "array", "list", "dictionary", "enumerable"
    bool arrayCanWrite{};
    int32_t arrayLength{};
    size_t arrayPage{};
    bool arrayHasMore{};
    bool arrayHasNextPage{};
    bool arrayCanContinue{};
    bool arrayTruncated{};
    bool arrayInvalidated{};
    std::string arrayElemType;
    std::vector<ArrayElemEntry> arrayElements;

    std::string lastInvokeResult;
    uint64_t lastInvokeResultObjId{};
    std::string lastInvokeResultObjLabel;
    std::string lastNotice;
    std::string lastError;
    InspectorErrorCode lastErrorCode{InspectorErrorCode::None};
};

struct GizmoRenderSnapshot {
    CameraProjection camera{};
    bool hasTarget{};
    uint64_t targetObjId{};
    std::string targetName;
    TransformPose pose{};
    Vec3 anchor{};
    bool hasBounds{};
    std::array<Vec3, 8> boundsCorners{};
    bool hasHoverBox{};
    std::array<Vec3, 8> hoverCorners{};
    std::string hoverLabel;
    bool hasPlayerPos{};
    Vec3 playerPos{};
    bool runtimeReady{};
};

// ---------- Helper String / Number Utilities ----------

inline std::string ToLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

inline bool ContainsCaseInsensitive(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return true;
    const std::string h = ToLowerAscii(haystack);
    const std::string n = ToLowerAscii(needle);
    return h.find(n) != std::string::npos;
}

inline std::string FormatDouble(double v, int prec = 4) {
    if (!std::isfinite(v)) return "NaN";
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "%.*f", prec, v);
    std::string s(buf);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

inline std::string FormatFloatRoundTrip(float v) {
    if (!std::isfinite(v)) return "NaN";
    if (v == 0.f) return "0";
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "%.9g", static_cast<double>(v));
    return std::string(buf);
}

inline std::string FormatDoubleRoundTrip(double v) {
    if (!std::isfinite(v)) return "NaN";
    if (v == 0.0) return "0";
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "%.17g", v);
    return std::string(buf);
}

inline std::string FormatHexPtr(uintptr_t p) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "0x%llX", static_cast<unsigned long long>(p));
    return buf;
}

// M2: Strict numeric list parser — rejects trailing garbage, empty comma slots, and non-finite values.
inline bool ParseDoublesStrict(std::string_view text, std::vector<double>& out) {
    out.clear();
    auto isWs = [](char c) noexcept {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    };
    while (!text.empty() && isWs(text.front())) text.remove_prefix(1);
    while (!text.empty() && isWs(text.back())) text.remove_suffix(1);
    if (text.size() >= 2 &&
        ((text.front() == '(' && text.back() == ')') ||
         (text.front() == '[' && text.back() == ']'))) {
        text.remove_prefix(1);
        text.remove_suffix(1);
        while (!text.empty() && isWs(text.front())) text.remove_prefix(1);
        while (!text.empty() && isWs(text.back())) text.remove_suffix(1);
    }
    if (text.empty()) return false;

    size_t i = 0;
    const size_t n = text.size();
    bool expectToken = true;
    while (i < n) {
        while (i < n && isWs(text[i])) ++i;
        if (i >= n) break;
        if (text[i] == ',') {
            return false; // leading or consecutive comma
        }
        const size_t start = i;
        while (i < n && !isWs(text[i]) && text[i] != ',') ++i;
        const std::string tok(text.substr(start, i - start));
        try {
            size_t pos = 0;
            const double v = std::stod(tok, &pos);
            if (pos != tok.size() || !std::isfinite(v)) return false;
            out.push_back(v);
        } catch (...) {
            return false;
        }
        expectToken = false;
        while (i < n && isWs(text[i])) ++i;
        if (i < n && text[i] == ',') {
            ++i;
            expectToken = true;
        }
    }
    return !expectToken && !out.empty();
}

// ---------- Game-Thread IL2CPP Bridge ----------

class UnityInspectorRuntime {
public:
    static constexpr uint32_t kBindingAllDeclared = 2 | 4 | 8 | 16 | 32; // DeclaredOnly | Instance | Static | Public | NonPublic
    static constexpr uint32_t kFieldStatic = 0x0010;
    static constexpr uint32_t kFieldPublic = 0x0006;
    static constexpr uint32_t kFieldLiteral = 0x0040;
    static constexpr uint32_t kMethodStatic = 0x0010;
    static constexpr uint32_t kMethodPublic = 0x0006;
    static constexpr uint32_t kMethodSpecialName = 0x0800;
    static constexpr uint32_t kMaxInvokeParams = 10;
    static constexpr size_t kArrayPageSize = 50;

    struct CachedMeta {
        bool resolved{};

        Il2CppClass* clsObject{};
        Il2CppClass* clsArray{};
        Il2CppClass* clsType{};
        Il2CppClass* clsFieldInfo{};
        Il2CppClass* clsMethodBase{};
        Il2CppClass* clsEnum{};
        Il2CppClass* clsString{};
        Il2CppClass* clsBool{};
        Il2CppClass* clsSByte{};
        Il2CppClass* clsByte{};
        Il2CppClass* clsInt16{};
        Il2CppClass* clsUInt16{};
        Il2CppClass* clsInt32{};
        Il2CppClass* clsUInt32{};
        Il2CppClass* clsInt64{};
        Il2CppClass* clsUInt64{};
        Il2CppClass* clsSingle{};
        Il2CppClass* clsDouble{};
        Il2CppClass* clsChar{};
        Il2CppClass* clsDecimal{};
        Il2CppClass* clsIntPtr{};
        Il2CppClass* clsUIntPtr{};
        Il2CppClass* clsICollection{};
        Il2CppClass* clsIList{};
        Il2CppClass* clsIDictionary{};
        Il2CppClass* clsIDictEnum{};
        Il2CppClass* clsIEnumerable{};
        Il2CppClass* clsIEnumerator{};
        Il2CppClass* clsAttribute{};
        Il2CppClass* clsFlagsAttribute{};
        Il2CppClass* clsMethodInfo{};
        Il2CppClass* clsParameterInfo{};

        Il2CppClass* clsUnityObject{};
        Il2CppClass* clsGameObject{};
        Il2CppClass* clsComponent{};
        Il2CppClass* clsBehaviour{};
        Il2CppClass* clsTransform{};
        Il2CppClass* clsRectTransform{};
        Il2CppClass* clsCamera{};
        Il2CppClass* clsRenderer{};
        Il2CppClass* clsSkinnedMeshRenderer{};
        Il2CppClass* clsCollider{};
        Il2CppClass* clsMeshCollider{};
        Il2CppClass* clsPhysics{};
        Il2CppClass* clsRaycastHit{};
        Il2CppClass* clsResources{};
        Il2CppClass* clsSceneManager{};
        Il2CppClass* clsScene{};
        Il2CppClass* clsCanvas{};
        Il2CppClass* clsCanvasRenderer{};
        Il2CppClass* clsGraphic{};
        Il2CppClass* clsGraphicRegistry{};
        Il2CppClass* clsEventSystem{};
        Il2CppClass* clsScreen{};

        Il2CppClass* clsVec2{};
        Il2CppClass* clsVec3{};
        Il2CppClass* clsVec4{};
        Il2CppClass* clsQuat{};
        Il2CppClass* clsColor{};
        Il2CppClass* clsColor32{};
        Il2CppClass* clsRect{};
        Il2CppClass* clsBounds{};
        Il2CppClass* clsLayerMask{};
        Il2CppClass* clsVec2Int{};
        Il2CppClass* clsVec3Int{};
        Il2CppClass* clsRectInt{};
        Il2CppClass* clsMat4{};

        // System methods
        const Il2CppMethod* mObjToString{};
        const Il2CppMethod* mObjEquals{};
        const Il2CppMethod* mArrayGetValue{};
        const Il2CppMethod* mArraySetValue{};
        const Il2CppMethod* mTypeGetFields{};
        const Il2CppMethod* mMemberGetName{};
        const Il2CppMethod* mFieldGetValue{};
        const Il2CppMethod* mFieldSetValue{};
        const Il2CppMethod* mMethodInvoke{};
        const Il2CppMethod* mEnumParse{};
        const Il2CppMethod* mICollectionGetCount{};
        const Il2CppMethod* mIListGetItem{};
        const Il2CppMethod* mIListSetItem{};
        const Il2CppMethod* mIDictGetEnumerator{};
        const Il2CppMethod* mIDictContains{};
        const Il2CppMethod* mIDictGetItem{};
        const Il2CppMethod* mIDictSetItem{};
        const Il2CppMethod* mIDictGetIsReadOnly{};
        const Il2CppMethod* mIDictEnumGetKey{};
        const Il2CppMethod* mIDictEnumGetValue{};
        const Il2CppMethod* mIEnumGetEnumerator{};
        const Il2CppMethod* mIEnumMoveNext{};
        const Il2CppMethod* mIEnumGetCurrent{};
        const Il2CppMethod* mDecimalParse{};
        const Il2CppMethod* mAttrIsDefined{};
        const Il2CppMethod* mTypeGetMethods{};
        const Il2CppMethod* mTypeGetCtors{};
        const Il2CppMethod* mMethodGetParams{};
        const Il2CppMethod* mMethodGetIsStatic{};
        const Il2CppMethod* mMethodIsGenericDef{};
        const Il2CppMethod* mMethodGetGenericArgs{};
        const Il2CppMethod* mMethodMakeGeneric{};
        const Il2CppMethod* mParamGetName{};
        const Il2CppMethod* mParamGetType{};
        const Il2CppMethod* mParamGetIsOptional{};
        const Il2CppMethod* mParamGetHasDefault{};
        const Il2CppMethod* mParamGetDefaultValue{};
        const Il2CppMethod* mParamGetIsOut{};
        const Il2CppMethod* mTypeGetFullName{};
        const Il2CppMethod* mTypeGetIsAbstract{};

        // Unity methods
        const Il2CppMethod* mUnityObjOpImplicit{};
        const Il2CppMethod* mUnityObjGetName{};
        const Il2CppMethod* mResourcesFindAll{};
        const Il2CppMethod* mGoGetTransform{};
        const Il2CppMethod* mGoGetActiveSelf{};
        const Il2CppMethod* mGoGetActiveInHierarchy{};
        const Il2CppMethod* mGoSetActive{};
        const Il2CppMethod* mGoGetTag{};
        const Il2CppMethod* mGoGetLayer{};
        const Il2CppMethod* mGoGetScene{};
        const Il2CppMethod* mGoGetComponents{};
        const Il2CppMethod* mCompGetGameObject{};
        const Il2CppMethod* mCompGetTransform{};
        const Il2CppMethod* mBehaviourGetEnabled{};
        const Il2CppMethod* mBehaviourSetEnabled{};
        const Il2CppMethod* mTfGetPos{};
        const Il2CppMethod* mTfSetPos{};
        const Il2CppMethod* mTfGetRot{};
        const Il2CppMethod* mTfSetRot{};
        const Il2CppMethod* mTfGetLocalPos{};
        const Il2CppMethod* mTfGetLocalEuler{};
        const Il2CppMethod* mTfGetLocalScale{};
        const Il2CppMethod* mTfSetLocalScale{};
        const Il2CppMethod* mTfGetWorldToLocal{};
        const Il2CppMethod* mTfGetLocalToWorld{};
        const Il2CppMethod* mTfGetParent{};
        const Il2CppMethod* mTfGetChildCount{};
        const Il2CppMethod* mTfGetChild{};
        const Il2CppMethod* mCamGetMain{};
        const Il2CppMethod* mCamGetAllCameras{};
        const Il2CppMethod* mCamGetW2C{};
        const Il2CppMethod* mCamGetProj{};
        const Il2CppMethod* mCamGetPixelW{};
        const Il2CppMethod* mCamGetPixelH{};
        const Il2CppMethod* mCamGetFov{};
        const Il2CppMethod* mCamGetEnabled{};
        const Il2CppMethod* mCamGetDepth{};
        const Il2CppMethod* mCamGetRect{};
        const Il2CppMethod* mRendererGetEnabled{};
        const Il2CppMethod* mRendererSetEnabled{};
        const Il2CppMethod* mRendererGetIsVisible{};
        const Il2CppMethod* mRendererGetForceRenderingOff{};
        const Il2CppMethod* mRendererGetShadowCastingMode{};
        const Il2CppMethod* mRendererGetBounds{};
        const Il2CppMethod* mRendererGetLocalBounds{};
        const Il2CppMethod* mColliderGetEnabled{};
        const Il2CppMethod* mColliderSetEnabled{};
        const Il2CppMethod* mColliderGetBounds{};
        const Il2CppMethod* mColliderGetIsTrigger{};
        const Il2CppMethod* mMeshColliderGetSharedMesh{};
        const Il2CppMethod* mPhysicsRaycastAll{};
        const Il2CppMethod* mRaycastHitGetCollider{};
        const Il2CppMethod* mRaycastHitGetDistance{};
        const Il2CppMethod* mSceneMgrGetCount{};
        const Il2CppMethod* mSceneMgrGetSceneAt{};
        const Il2CppMethod* mSceneMgrGetActiveScene{};
        const Il2CppMethod* mSceneGetName{};
        const Il2CppMethod* mSceneGetRootGos{};
        const Il2CppMethod* mRectTfGetWorldCorners{};
        const Il2CppMethod* mRectTfGetRect{};
        const Il2CppMethod* mCanvasGetRenderMode{};
        const Il2CppMethod* mCanvasGetSortingOrder{};
        const Il2CppMethod* mCanvasGetOverrideSorting{};
        const Il2CppMethod* mCanvasGetRootCanvas{};
        const Il2CppMethod* mCanvasGetWorldCamera{};
        const Il2CppMethod* mCanvasGetRenderingDisplaySize{};
        const Il2CppMethod* mCanvasGetPixelRect{};
        const Il2CppMethod* mCanvasRendererGetCull{};
        const Il2CppMethod* mCanvasRendererGetInheritedAlpha{};
        const Il2CppMethod* mGraphicGetCanvas{};
        const Il2CppMethod* mGraphicGetRectTf{};
        const Il2CppMethod* mGraphicGetDepth{};
        const Il2CppMethod* mGraphicGetCanvasRenderer{};
        Il2CppField* fGraphicRegistryInstance{};
        Il2CppField* fGraphicRegistryGraphics{};
        const Il2CppMethod* mGraphicRegistryGetGraphics{};
        const Il2CppMethod* mEventSystemGetCurrent{};
        const Il2CppMethod* mScreenGetWidth{};
        const Il2CppMethod* mScreenGetHeight{};
    };

    static constexpr int32_t kMaxValueTypeSize = 512;

    struct TrackedHandle {
        Il2CppGCHandle handle{};
        bool pinned{}; // Open tabs or gizmo target
        uint32_t backupPinCount{}; // Referenced by originalMembers / originalTransforms / originalActiveStates
        uint32_t snapshotPinCount{}; // Referenced by active UI/MCP snapshots (hierarchy, search, pick)
    };

    struct TransformBackup {
        TransformPose worldPose{};
        Vec3 localScale{1.0, 1.0, 1.0};
    };

    struct ActiveBackup {
        bool isGameObject{};
        bool originalValue{};
    };

    struct LosslessValue {
        bool valid{};
        bool isRef{};
        bool isNullRef{};
        bool isBoxedValueType{};       // B3: Non-blittable value type kept GC-rooted as boxed object
        uint64_t refObjId{};           // GC-handle-tracked object (ref type, string, or boxed non-blittable struct)
        std::vector<uint8_t> rawBytes; // Exact raw bytes for blittable value types & enums only
        Il2CppClass* valueCls{};       // Exact value type class
    };

    struct MemberBackup {
        LosslessValue original{};
        std::string displayText;
        ValueKind kind{ValueKind::Unknown};
        uint64_t refObjId{};
        MemberEntry member{};
        uintptr_t staticClassPtr{};
    };

    enum class CollectionKind : uint8_t {
        Array = 0,
        List = 1,
        Dictionary = 2
    };

    enum class CollectionRestoreOutcome : uint8_t {
        Restored = 0,
        TargetDestroyed = 1,
        OwnershipTransferred = 2,
        Unverified = 3,
        WriteFailed = 4
    };

    enum class ValueCompareResult : uint8_t {
        Match = 0,
        Different = 1,
        Unverified = 2
    };

    struct ListAnchor {
        int32_t index{-1};
        LosslessValue value{};
    };

    mutable InspectorErrorCode lastErrorCode{InspectorErrorCode::None};

    void ClearError() const noexcept {
        lastErrorCode = InspectorErrorCode::None;
    }

    void RecordError(std::string& outError, InspectorErrorCode code, std::string msg) const {
        lastErrorCode = code;
        outError = std::move(msg);
    }

    struct CollectionEditBackup {
        CollectionKind kind{CollectionKind::Array};
        int32_t index{-1};
        uint64_t keyObjId{};     // GC-pinned key object for Dictionary
        LosslessValue original{};
        LosslessValue lastWritten{}; // H1/H2: verify element wasn't shifted/overwritten before restore
        int32_t expectedListCount{-1}; // H1: structural count snapshot for IList conflict detection
        std::vector<ListAnchor> listAnchors; // H1: structural neighbor/head/tail anchors for duplicate-value IList detection
    };

    struct CollectionPageCache {
        uint64_t tabId{};
        uint64_t objId{};
        std::string kind;
        size_t page{};
        size_t cursorIndex{};
        int32_t observedCount{-1};
        bool pageComplete{};
        bool reachedEnd{};
        bool enumeratorAtCurrent{};
        uint64_t enumeratorObjId{};
        std::vector<ArrayElemEntry> entries;
        std::vector<ListAnchor> listVerifyAnchors;
        std::vector<ListAnchor> listVerifiedAnchors;
        bool listVerifySpannedFrames{};
    };

    struct StructParentBinding {
        uint64_t parentObjId{};
        uintptr_t parentStaticClassPtr{};
        MemberEntry parentMember{};
        std::string label;
    };

    struct ReflectedMethodMeta {
        std::vector<MethodParamDesc> params;
        bool isGenericDef{};
        std::vector<std::string> genericParamNames;
    };

    struct SearchCache {
        bool initialized{};
        std::string typeQuery;
        std::string nameQuery;
        bool activeOnly{};
        std::chrono::steady_clock::time_point builtAt{};
        uint64_t arrObjId{};
        uint32_t rawTotal{};
        uint32_t scanCursor{};
        bool scanComplete{true};
        bool hitScanCap{};
        std::vector<uint64_t> matchedIds;
        size_t liveFilterCursor{};
        std::vector<uint64_t> liveVerifiedIds;
        bool liveFilterComplete{true};
        bool truncated{};
    };

    struct TypeCatalogCache {
        bool complete{};
        size_t asmCursor{};
        size_t classCursor{};
        std::vector<TypeItem> items;
    };

    struct TypeFilterCache {
        std::string asmQuery;
        std::string classQuery;
        size_t scannedCatalogCount{};
        std::vector<size_t> matchedIndices;
        bool complete{};
    };

    CachedMeta meta{};
    uint64_t nextObjId{1};
    std::unordered_map<uint64_t, TrackedHandle> handles;
    std::unordered_map<uintptr_t, uint64_t> ptrToObjId;
    std::vector<uint64_t> transientOrder;
    static constexpr size_t kMaxTransientHandles = 3072;

    // H1: Separate snapshot handle pin slots for UI vs MCP so independent MCP queries
    // never unpin or evict handles owned by live UI snapshots.
    std::vector<uint64_t> activeUiHierarchyIds;
    std::vector<uint64_t> activeMcpHierarchyIds;
    std::vector<uint64_t> activeUiSearchIds;
    std::vector<uint64_t> activeMcpSearchIds;
    std::vector<uint64_t> activeUiPickIds;
    std::vector<uint64_t> activeMcpPickIds;
    std::vector<uint64_t> activeHoverPickIds;
    SearchCache uiSearchCache{};
    SearchCache mcpSearchCache{};
    TypeCatalogCache typeCatalog{};
    TypeFilterCache uiTypeFilterCache{};

    std::unordered_map<uint64_t, TransformBackup> originalTransforms;
    std::unordered_map<uint64_t, ActiveBackup> originalActiveStates;
    // objId -> (memberId -> backup)
    std::unordered_map<uint64_t, std::unordered_map<std::string, MemberBackup>> originalMembers;
    // H8: collection objId -> (entryKey -> backup)
    std::unordered_map<uint64_t, std::unordered_map<std::string, CollectionEditBackup>> originalCollectionItems;
    // boxed struct objId -> parent member binding for automatic write-back
    std::unordered_map<uint64_t, StructParentBinding> structParents;
    struct EnumCacheEntry {
        EnumInfo info{};
        uint32_t fieldCursor{};
        bool complete{};
        bool hitCap{};
        bool failed{};
    };

    struct MethodMetaCacheEntry {
        std::unordered_map<std::string, ReflectedMethodMeta> map;
        uint32_t methodCursor{};
        uint32_t ctorCursor{};
        bool methodsDone{};
        bool ctorsDone{};
        bool complete{};
        bool hitCap{};
        bool failed{};
    };

    // Per-class caches (metadata lifetime matches process; cleared on stop)
    std::unordered_map<Il2CppClass*, EnumCacheEntry> enumCache;
    std::unordered_map<Il2CppClass*, MethodMetaCacheEntry> methodMetaCache;
    mutable std::unordered_map<Il2CppClass*, bool> blittableCache;
    std::unordered_map<std::string, Il2CppClass*> classByNameCache;
    std::vector<CollectionPageCache> collectionPageCaches;
    const EnumInfo emptyEnumInfo{};
    const std::unordered_map<std::string, ReflectedMethodMeta> emptyMethodMeta{};

    // Last ray pick cache for cycling overlapping hits at the same click spot
    Vec2 lastPickClick{-9999.f, -9999.f};
    bool lastPickUi{};
    int lastPickCycleIdx{0};
    UnityScene cachedDdolScene{};
    size_t restoreRoundRobinOffset{0};

    // N-H3 / M2 / M3: Value-only UI pick resume cursor (no raw Il2CppObject* retained across ticks)
    struct UiPickResumeState {
        bool active{};
        bool allVisible{};
        float mouseX{};
        float mouseY{};
        std::string filter;
        uint8_t tier{0}; // 1=GraphicRegistry, 2=Canvas, 3=Graphic
        uint32_t canvasOffset{0};
        uint32_t graphicOffset{0};
        int32_t activeSceneHandle{0};
        int32_t sceneCount{-1};
        int32_t collectionCount{-1};
        uintptr_t headAnchorPtr{0};
        uintptr_t resumeAnchorPtr{0};
        uintptr_t graphicAnchorPtr{0};
        int32_t resumeGraphicCount{-1};
        std::chrono::steady_clock::time_point updatedAt{};
    };
    UiPickResumeState uiPickResume{};
    UiPickResumeState hoverPickResume{};
    UiPickResumeState mcpPickResume{};
    std::chrono::steady_clock::time_point slowUiFallbackCooldownUntil{};
    std::chrono::steady_clock::time_point slowTier3ZeroProgressUntil{};

    // Release every GC handle owned by this runtime (safe in on_stop or Game cleanup).
    // Checks release_handles status per batch and retains ownership of any unreleased handles.
    bool ReleaseAllHandles(const CabbirdIl2CppServiceV2* il2cpp) noexcept {
        bool allReleased = true;
        try {
            if (!handles.empty()) {
                if (!il2cpp || !il2cpp->release_handles) {
                    allReleased = false;
                } else {
                    std::vector<uint64_t> allIds;
                    allIds.reserve(handles.size());
                    for (const auto& [id, entry] : handles) {
                        allIds.push_back(id);
                    }
                    Il2CppGCHandle batch[256]{};
                    uint64_t batchIds[256]{};
                    size_t count = 0;
                    auto flushBatch = [&]() {
                        if (count == 0) return;
                        const auto st = il2cpp->release_handles(il2cpp->user, batch, count);
                        if (st.code == CABBIRD_STATUS_V1_OK) {
                            for (size_t i = 0; i < count; ++i) {
                                handles.erase(batchIds[i]);
                            }
                        } else {
                            allReleased = false;
                        }
                        count = 0;
                    };
                    for (uint64_t id : allIds) {
                        auto it = handles.find(id);
                        if (it == handles.end()) continue;
                        if (!it->second.handle) {
                            handles.erase(it);
                            continue;
                        }
                        batch[count] = it->second.handle;
                        batchIds[count] = id;
                        ++count;
                        if (count == std::size(batch)) flushBatch();
                    }
                    flushBatch();
                }
            }
            if (handles.empty()) {
                ptrToObjId.clear();
                transientOrder.clear();
            } else {
                for (auto pit = ptrToObjId.begin(); pit != ptrToObjId.end(); ) {
                    if (handles.find(pit->second) == handles.end()) pit = ptrToObjId.erase(pit);
                    else ++pit;
                }
                std::vector<uint64_t> remaining;
                for (uint64_t id : transientOrder) {
                    if (handles.find(id) != handles.end()) remaining.push_back(id);
                }
                transientOrder = std::move(remaining);
            }
            activeUiHierarchyIds.clear();
            activeMcpHierarchyIds.clear();
            activeUiSearchIds.clear();
            activeMcpSearchIds.clear();
            activeUiPickIds.clear();
            activeMcpPickIds.clear();
            activeHoverPickIds.clear();
            uiSearchCache = {};
            mcpSearchCache = {};
            typeCatalog = {};
            uiTypeFilterCache = {};
            originalTransforms.clear();
            originalActiveStates.clear();
            originalMembers.clear();
            originalCollectionItems.clear();
            structParents.clear();
            enumCache.clear();
            methodMetaCache.clear();
            blittableCache.clear();
            classByNameCache.clear();
            collectionPageCaches.clear();
            lastPickClick = {-9999.f, -9999.f};
            lastPickUi = false;
            lastPickCycleIdx = 0;
            cachedDdolScene = {};
            restoreRoundRobinOffset = 0;
            uiPickResume = {};
            hoverPickResume = {};
            mcpPickResume = {};
            slowUiFallbackCooldownUntil = {};
            slowTier3ZeroProgressUntil = {};
        } catch (...) {
            allReleased = false;
        }
        return allReleased;
    }

    // ---------- Basic IL2CPP Helpers ----------

    static std::string TypeName(const CabbirdIl2CppApiV2& api, const Il2CppType* t) {
        if (!t) return {};
        const char* raw = api.v1.il2cpp_type_get_name(t);
        if (!raw) return {};
        std::string out(raw);
        api.v1.il2cpp_free(const_cast<char*>(raw));
        return out;
    }

    static std::string ClassFullName(const CabbirdIl2CppApiV2& api, Il2CppClass* cls) {
        if (!cls) return {};
        const char* ns = api.il2cpp_class_get_namespace(cls);
        const char* name = api.il2cpp_class_get_name(cls);
        std::string out;
        if (ns && ns[0]) {
            out += ns;
            out += '.';
        }
        if (name) out += name;
        return out;
    }

    static std::string ReadString(const CabbirdIl2CppApiV2& api, Il2CppObject* strObj, size_t maxUnits = 2048) {
        if (!strObj || maxUnits == 0) return {};
        int32_t fullLen = 0;
        if (!seh::ReadIl2CppStringLength(api, strObj, fullLen) || fullLen <= 0) return {};
        const size_t cap = std::min<size_t>(maxUnits, 4096);
        const int32_t copyUnits = static_cast<int32_t>(std::min<size_t>(static_cast<size_t>(fullLen), cap));
        std::vector<wchar_t> wide(static_cast<size_t>(copyUnits));
        if (!seh::CopyIl2CppStringSlice(api, strObj, 0, copyUnits, wide.data())) return {};
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide.data(), copyUnits, nullptr, 0, nullptr, nullptr);
        if (bytes <= 0) return {};
        std::string out(static_cast<size_t>(bytes), '\0');
        WideCharToMultiByte(CP_UTF8, 0, wide.data(), copyUnits, out.data(), bytes, nullptr, nullptr);
        return out;
    }

    static bool Utf8ToUtf16Exact(std::string_view utf8, std::wstring& out) {
        out.clear();
        if (utf8.empty()) return true;
        if (utf8.size() > static_cast<size_t>(INT_MAX)) return false;
        const int needed = MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
        if (needed <= 0) return false;
        out.resize(static_cast<size_t>(needed));
        const int written = MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
        if (written != needed) {
            out.clear();
            return false;
        }
        return true;
    }

    // H4: Exact length + chunked UTF-16 comparison preserving embedded NULs and strings > 2048 chars.
    static ValueCompareResult CompareIl2CppStringsExact(const CabbirdIl2CppApiV2& api,
                                                        Il2CppObject* a,
                                                        Il2CppObject* b) noexcept {
        if (a == b) return ValueCompareResult::Match;
        if (!a || !b) return ValueCompareResult::Different;
        int32_t lenA = 0, lenB = 0;
        if (!seh::ReadIl2CppStringLength(api, a, lenA) || !seh::ReadIl2CppStringLength(api, b, lenB)) {
            return ValueCompareResult::Unverified;
        }
        if (lenA != lenB) return ValueCompareResult::Different;
        if (lenA == 0) return ValueCompareResult::Match;
        constexpr int32_t kChunk = 1024;
        wchar_t bufA[kChunk]{};
        wchar_t bufB[kChunk]{};
        for (int32_t off = 0; off < lenA; off += kChunk) {
            const int32_t n = std::min<int32_t>(kChunk, lenA - off);
            if (!seh::CopyIl2CppStringSlice(api, a, off, n, bufA) ||
                !seh::CopyIl2CppStringSlice(api, b, off, n, bufB)) {
                return ValueCompareResult::Unverified;
            }
            if (std::memcmp(bufA, bufB, static_cast<size_t>(n) * sizeof(wchar_t)) != 0) {
                return ValueCompareResult::Different;
            }
        }
        return ValueCompareResult::Match;
    }

    static ValueCompareResult CompareIl2CppStringToUtf8Exact(const CabbirdIl2CppApiV2& api,
                                                             Il2CppObject* strObj,
                                                             std::string_view utf8) {
        if (!strObj) return ValueCompareResult::Unverified;
        int32_t len = 0;
        if (!seh::ReadIl2CppStringLength(api, strObj, len)) return ValueCompareResult::Unverified;
        std::wstring target;
        if (!Utf8ToUtf16Exact(utf8, target)) return ValueCompareResult::Different;
        if (static_cast<size_t>(len) != target.size()) return ValueCompareResult::Different;
        if (len == 0) return ValueCompareResult::Match;
        constexpr int32_t kChunk = 1024;
        wchar_t buf[kChunk]{};
        for (int32_t off = 0; off < len; off += kChunk) {
            const int32_t n = std::min<int32_t>(kChunk, len - off);
            if (!seh::CopyIl2CppStringSlice(api, strObj, off, n, buf)) {
                return ValueCompareResult::Unverified;
            }
            if (std::memcmp(buf, target.data() + off, static_cast<size_t>(n) * sizeof(wchar_t)) != 0) {
                return ValueCompareResult::Different;
            }
        }
        return ValueCompareResult::Match;
    }

    static Il2CppClass* FindClassAny(const CabbirdIl2CppApiV2& api, const char* ns, const char* name) {
        auto* domain = api.v1.il2cpp_domain_get();
        if (!domain) return nullptr;
        size_t count = 0;
        const auto** asms = api.v1.il2cpp_domain_get_assemblies(domain, &count);
        if (!asms || count > 4096) return nullptr;
        for (size_t i = 0; i < count; ++i) {
            auto* img = api.v1.il2cpp_assembly_get_image(asms[i]);
            if (!img) continue;
            if (auto* cls = api.v1.il2cpp_class_from_name(img, ns ? ns : "", name)) return cls;
        }
        return nullptr;
    }

    static Il2CppClass* FindClassByFullName(const CabbirdIl2CppApiV2& api, std::string_view fullName,
                                            std::chrono::steady_clock::time_point deadline = {}) {
        if (fullName.empty()) return nullptr;
        std::string ns;
        std::string name(fullName);
        const size_t dot = fullName.rfind('.');
        if (dot != std::string_view::npos) {
            ns = std::string(fullName.substr(0, dot));
            name = std::string(fullName.substr(dot + 1));
        }
        if (auto* direct = FindClassAny(api, ns.c_str(), name.c_str())) return direct;
        // Fallback: bounded scan for nested/non-standard names under frame deadline
        auto* domain = api.v1.il2cpp_domain_get();
        if (!domain) return nullptr;
        size_t count = 0;
        const auto** asms = api.v1.il2cpp_domain_get_assemblies(domain, &count);
        if (!asms || count > 4096) return nullptr;
        const auto effectiveDeadline = (deadline == std::chrono::steady_clock::time_point{})
            ? (std::chrono::steady_clock::now() + std::chrono::milliseconds(4))
            : deadline;
        size_t scanned = 0;
        for (size_t i = 0; i < count; ++i) {
            auto* img = api.v1.il2cpp_assembly_get_image(asms[i]);
            if (!img) continue;
            const size_t cc = api.il2cpp_image_get_class_count(img);
            for (size_t c = 0; c < cc; ++c) {
                if ((scanned++ & 127u) == 0u && std::chrono::steady_clock::now() >= effectiveDeadline) {
                    return nullptr;
                }
                auto* cls = api.il2cpp_image_get_class(img, c);
                if (!cls) continue;
                if (ClassFullName(api, cls) == fullName) return cls;
            }
        }
        return nullptr;
    }

    Il2CppClass* ResolveClassByFullName(const CabbirdIl2CppApiV2& api, std::string_view fullName,
                                        std::chrono::steady_clock::time_point callerDeadline = {}) {
        if (fullName.empty()) return nullptr;
        const std::string key(fullName);
        if (auto it = classByNameCache.find(key); it != classByNameCache.end()) {
            return it->second;
        }
        std::string ns;
        std::string name(fullName);
        const size_t dot = fullName.rfind('.');
        if (dot != std::string_view::npos) {
            ns = std::string(fullName.substr(0, dot));
            name = std::string(fullName.substr(dot + 1));
        }
        if (auto* direct = FindClassAny(api, ns.c_str(), name.c_str())) {
            classByNameCache.emplace(key, direct);
            return direct;
        }
        const auto scanDeadline = ComputeBoundedDeadline(callerDeadline, std::chrono::milliseconds(4));
        if (!typeCatalog.complete) {
            AdvanceTypeCatalogUntil(api, scanDeadline);
        }
        for (const auto& item : typeCatalog.items) {
            if (item.fullName == fullName && item.classPtr != 0) {
                auto* cls = reinterpret_cast<Il2CppClass*>(item.classPtr);
                classByNameCache.emplace(key, cls);
                return cls;
            }
        }
        if (!typeCatalog.complete && std::chrono::steady_clock::now() < scanDeadline) {
            if (auto* found = FindClassByFullName(api, fullName, scanDeadline)) {
                classByNameCache.emplace(key, found);
                return found;
            }
        }
        return nullptr;
    }

    static const Il2CppMethod* FindMethod(const CabbirdIl2CppApiV2& api, Il2CppClass* cls, const char* name, int argc) {
        for (; cls; cls = api.v1.il2cpp_class_get_parent(cls)) {
            if (const auto* m = api.v1.il2cpp_class_get_method_from_name(cls, name, argc)) return m;
        }
        return nullptr;
    }

    // Strict signature lookup: matches name, parameter count, exact parameter types, optional
    // static/instance filter (-1 = any, 0 = instance, 1 = static), and rejects ambiguous matches.
    static const Il2CppMethod* FindMethodBySig(const CabbirdIl2CppApiV2& api, Il2CppClass* cls,
                                               const char* name, std::initializer_list<const char*> paramTypes,
                                               int staticFilter = -1, const char* returnType = nullptr) {
        for (; cls; cls = api.v1.il2cpp_class_get_parent(cls)) {
            void* iter = nullptr;
            const Il2CppMethod* matched = nullptr;
            int matchCount = 0;
            while (const auto* m = api.v1.il2cpp_class_get_methods(cls, &iter)) {
                const char* mn = api.v1.il2cpp_method_get_name(m);
                if (!mn || std::strcmp(mn, name) != 0) continue;
                if (staticFilter >= 0) {
                    const bool isStatic = (api.v1.il2cpp_method_get_flags(m, nullptr) & kMethodStatic) != 0;
                    if (isStatic != (staticFilter != 0)) continue;
                }
                if (api.v1.il2cpp_method_get_param_count(m) != paramTypes.size()) continue;
                if (returnType && TypeName(api, api.v1.il2cpp_method_get_return_type(m)) != returnType) continue;
                uint32_t idx = 0;
                bool ok = true;
                for (const char* expected : paramTypes) {
                    if (TypeName(api, api.v1.il2cpp_method_get_param(m, idx++)) != expected) {
                        ok = false;
                        break;
                    }
                }
                if (ok) {
                    matched = m;
                    ++matchCount;
                }
            }
            if (matchCount == 1) return matched;
            if (matchCount > 1) return nullptr;
        }
        return nullptr;
    }

    static size_t ArrayElemBase(const CabbirdIl2CppApiV2& api) noexcept {
        const int32_t h = api.v1.il2cpp_array_object_header_size();
        return (h >= 16 && h <= 128) ? static_cast<size_t>(h) : 0;
    }

    static bool ArrayReadRef(const CabbirdIl2CppApiV2& api, Il2CppObject* arr, uint32_t index, Il2CppObject** out) noexcept {
        if (!out) return false;
        *out = nullptr;
        const size_t base = ArrayElemBase(api);
        if (!arr || !base || index >= api.v1.il2cpp_array_length(arr)) return false;
        return seh::ReadRaw(reinterpret_cast<uintptr_t>(arr) + base + static_cast<size_t>(index) * sizeof(void*), out, sizeof(*out));
    }

    // Managed reference array write with runtime type verification and GC write barrier.
    bool SetArrayRefElement(const CabbirdIl2CppApiV2& api, Il2CppObject* arr, uint32_t index, Il2CppObject* val) const noexcept {
        if (!arr || index >= api.v1.il2cpp_array_length(arr)) return false;
        int32_t idx = static_cast<int32_t>(index);
        if (meta.mArraySetValue) {
            void* args[]{val, &idx};
            Il2CppObject* dummy = nullptr;
            return seh::InvokeVirtual(api, meta.mArraySetValue, arr, args, &dummy);
        }
        if (meta.clsIList && meta.mIListSetItem) {
            void* args[]{&idx, val};
            Il2CppObject* dummy = nullptr;
            return seh::InvokeVirtual(api, meta.mIListSetItem, arr, args, &dummy);
        }
        return false;
    }

    template <typename T>
    static bool InvokeVal(const CabbirdIl2CppApiV2& api, const Il2CppMethod* method,
                          void* instance, void** args, T& outVal) noexcept {
        Il2CppObject* res = nullptr;
        if (!seh::Invoke(api, method, instance, args, &res) || !res) return false;
        return seh::UnboxCopy(api, res, &outVal, sizeof(T));
    }

    // N-H2: Strict IL2CPP field/array contract validation before reading private Unity/BCL fields.
    static bool ValidateFieldContract(const CabbirdIl2CppApiV2& api,
                                      Il2CppField* field,
                                      bool expectStatic,
                                      bool expectValueType,
                                      Il2CppClass* expectedBaseCls = nullptr,
                                      int32_t expectedValueSize = 0) noexcept {
        if (!field) return false;
        if (api.v1.il2cpp_field_get_flags) {
            const int flags = api.v1.il2cpp_field_get_flags(field);
            if ((flags & kFieldLiteral) != 0) return false;
            const bool isStatic = (flags & kFieldStatic) != 0;
            if (isStatic != expectStatic) return false;
        }
        if (api.v1.il2cpp_field_get_type && api.il2cpp_class_from_type) {
            const Il2CppType* ft = api.v1.il2cpp_field_get_type(field);
            if (!ft) return false;
            Il2CppClass* fCls = api.il2cpp_class_from_type(ft);
            if (!fCls) return false;
            const bool isVal = api.il2cpp_class_is_valuetype ? api.il2cpp_class_is_valuetype(fCls) : false;
            if (isVal != expectValueType) return false;
            if (expectedBaseCls && api.v1.il2cpp_class_is_assignable_from &&
                !api.v1.il2cpp_class_is_assignable_from(expectedBaseCls, fCls)) {
                return false;
            }
            if (expectValueType && expectedValueSize > 0 && api.il2cpp_class_value_size) {
                uint32_t al = 0;
                if (api.il2cpp_class_value_size(fCls, &al) != expectedValueSize) return false;
            }
        }
        return true;
    }

    static bool ValidateRefArrayField(const CabbirdIl2CppApiV2& api, Il2CppField* field,
                                      Il2CppClass* expectedElemBase = nullptr) noexcept {
        if (!ValidateFieldContract(api, field, false, false)) return false;
        if (api.v1.il2cpp_field_get_type && api.il2cpp_class_from_type) {
            const Il2CppType* ft = api.v1.il2cpp_field_get_type(field);
            Il2CppClass* fCls = ft ? api.il2cpp_class_from_type(ft) : nullptr;
            if (!fCls) return false;
            if (api.il2cpp_class_get_element_class) {
                Il2CppClass* elemCls = api.il2cpp_class_get_element_class(fCls);
                if (!elemCls) return false;
                if (api.il2cpp_class_is_valuetype && api.il2cpp_class_is_valuetype(elemCls)) return false;
                if (expectedElemBase) {
                    if (!api.v1.il2cpp_class_is_assignable_from ||
                        !api.v1.il2cpp_class_is_assignable_from(expectedElemBase, elemCls)) {
                        return false;
                    }
                }
            }
        }
        return true;
    }

    static bool ValidateRefArrayObject(const CabbirdIl2CppApiV2& api, Il2CppObject* arrObj,
                                       Il2CppClass* expectedElemBase = nullptr) noexcept {
        if (!arrObj) return false;
        if (!api.il2cpp_class_get_element_class) return true;
        auto* arrCls = seh::ObjectGetClass(api, arrObj);
        if (!arrCls) return false;
        if (api.il2cpp_class_is_valuetype && api.il2cpp_class_is_valuetype(arrCls)) return false;
        Il2CppClass* elemCls = api.il2cpp_class_get_element_class(arrCls);
        if (!elemCls) return false;
        if (api.il2cpp_class_is_valuetype && api.il2cpp_class_is_valuetype(elemCls)) return false;
        if (expectedElemBase) {
            if (!api.v1.il2cpp_class_is_assignable_from ||
                !api.v1.il2cpp_class_is_assignable_from(expectedElemBase, elemCls)) {
                return false;
            }
        }
        return true;
    }

    void ReleaseSearchArrayPin(const CabbirdIl2CppApiV2& api, SearchCache& cache, std::vector<uint64_t>& pinSlot) {
        if (cache.arrObjId == 0) return;
        const uint64_t arrId = cache.arrObjId;
        cache.arrObjId = 0;
        auto it = std::find(pinSlot.begin(), pinSlot.end(), arrId);
        if (it != pinSlot.end()) {
            pinSlot.erase(it);
            UnpinSnapshotRef(arrId);
            PruneTransientHandles(api);
        }
    }

    // N-M3: Periodically reclaim expired MCP search caches & stale UI pick cursors on the Game thread.
    void MaintainRuntimeCaches(const CabbirdIl2CppApiV2& api) {
        const auto now = std::chrono::steady_clock::now();
        if (mcpSearchCache.initialized &&
            (now - mcpSearchCache.builtAt) >= std::chrono::seconds(60)) {
            CommitSnapshotPins(api, activeMcpSearchIds, {});
            mcpSearchCache = {};
        }
        auto expirePick = [&](UiPickResumeState& st) {
            if (st.active && (now - st.updatedAt) >= std::chrono::seconds(5)) {
                st = {};
            }
        };
        expirePick(uiPickResume);
        expirePick(hoverPickResume);
        expirePick(mcpPickResume);
    }

    bool EnsureMeta(const CabbirdIl2CppApiV2& api) {
        if (meta.resolved) return true;

        meta.clsObject = FindClassAny(api, "System", "Object");
        meta.clsArray = FindClassAny(api, "System", "Array");
        meta.clsType = FindClassAny(api, "System", "Type");
        meta.clsFieldInfo = FindClassAny(api, "System.Reflection", "FieldInfo");
        meta.clsMethodBase = FindClassAny(api, "System.Reflection", "MethodBase");
        meta.clsEnum = FindClassAny(api, "System", "Enum");
        meta.clsString = FindClassAny(api, "System", "String");
        meta.clsBool = FindClassAny(api, "System", "Boolean");
        meta.clsSByte = FindClassAny(api, "System", "SByte");
        meta.clsByte = FindClassAny(api, "System", "Byte");
        meta.clsInt16 = FindClassAny(api, "System", "Int16");
        meta.clsUInt16 = FindClassAny(api, "System", "UInt16");
        meta.clsInt32 = FindClassAny(api, "System", "Int32");
        meta.clsUInt32 = FindClassAny(api, "System", "UInt32");
        meta.clsInt64 = FindClassAny(api, "System", "Int64");
        meta.clsUInt64 = FindClassAny(api, "System", "UInt64");
        meta.clsSingle = FindClassAny(api, "System", "Single");
        meta.clsDouble = FindClassAny(api, "System", "Double");
        meta.clsChar = FindClassAny(api, "System", "Char");
        meta.clsDecimal = FindClassAny(api, "System", "Decimal");
        meta.clsIntPtr = FindClassAny(api, "System", "IntPtr");
        meta.clsUIntPtr = FindClassAny(api, "System", "UIntPtr");
        meta.clsICollection = FindClassAny(api, "System.Collections", "ICollection");
        meta.clsIList = FindClassAny(api, "System.Collections", "IList");
        meta.clsIDictionary = FindClassAny(api, "System.Collections", "IDictionary");
        meta.clsIDictEnum = FindClassAny(api, "System.Collections", "IDictionaryEnumerator");
        meta.clsIEnumerable = FindClassAny(api, "System.Collections", "IEnumerable");
        meta.clsIEnumerator = FindClassAny(api, "System.Collections", "IEnumerator");
        meta.clsAttribute = FindClassAny(api, "System", "Attribute");
        meta.clsFlagsAttribute = FindClassAny(api, "System", "FlagsAttribute");
        meta.clsMethodInfo = FindClassAny(api, "System.Reflection", "MethodInfo");
        meta.clsParameterInfo = FindClassAny(api, "System.Reflection", "ParameterInfo");

        meta.clsUnityObject = FindClassAny(api, "UnityEngine", "Object");
        meta.clsGameObject = FindClassAny(api, "UnityEngine", "GameObject");
        meta.clsComponent = FindClassAny(api, "UnityEngine", "Component");
        meta.clsBehaviour = FindClassAny(api, "UnityEngine", "Behaviour");
        meta.clsTransform = FindClassAny(api, "UnityEngine", "Transform");
        meta.clsRectTransform = FindClassAny(api, "UnityEngine", "RectTransform");
        meta.clsCamera = FindClassAny(api, "UnityEngine", "Camera");
        meta.clsRenderer = FindClassAny(api, "UnityEngine", "Renderer");
        meta.clsSkinnedMeshRenderer = FindClassAny(api, "UnityEngine", "SkinnedMeshRenderer");
        meta.clsCollider = FindClassAny(api, "UnityEngine", "Collider");
        meta.clsMeshCollider = FindClassAny(api, "UnityEngine", "MeshCollider");
        meta.clsPhysics = FindClassAny(api, "UnityEngine", "Physics");
        meta.clsRaycastHit = FindClassAny(api, "UnityEngine", "RaycastHit");
        meta.clsResources = FindClassAny(api, "UnityEngine", "Resources");
        meta.clsSceneManager = FindClassAny(api, "UnityEngine.SceneManagement", "SceneManager");
        meta.clsScene = FindClassAny(api, "UnityEngine.SceneManagement", "Scene");
        meta.clsCanvas = FindClassAny(api, "UnityEngine", "Canvas");
        meta.clsCanvasRenderer = FindClassAny(api, "UnityEngine", "CanvasRenderer");
        meta.clsGraphic = FindClassAny(api, "UnityEngine.UI", "Graphic");
        meta.clsGraphicRegistry = FindClassAny(api, "UnityEngine.UI", "GraphicRegistry");
        meta.clsEventSystem = FindClassAny(api, "UnityEngine.EventSystems", "EventSystem");
        meta.clsScreen = FindClassAny(api, "UnityEngine", "Screen");

        meta.clsVec2 = FindClassAny(api, "UnityEngine", "Vector2");
        meta.clsVec3 = FindClassAny(api, "UnityEngine", "Vector3");
        meta.clsVec4 = FindClassAny(api, "UnityEngine", "Vector4");
        meta.clsQuat = FindClassAny(api, "UnityEngine", "Quaternion");
        meta.clsColor = FindClassAny(api, "UnityEngine", "Color");
        meta.clsColor32 = FindClassAny(api, "UnityEngine", "Color32");
        meta.clsRect = FindClassAny(api, "UnityEngine", "Rect");
        meta.clsBounds = FindClassAny(api, "UnityEngine", "Bounds");
        meta.clsLayerMask = FindClassAny(api, "UnityEngine", "LayerMask");
        meta.clsVec2Int = FindClassAny(api, "UnityEngine", "Vector2Int");
        meta.clsVec3Int = FindClassAny(api, "UnityEngine", "Vector3Int");
        meta.clsRectInt = FindClassAny(api, "UnityEngine", "RectInt");
        meta.clsMat4 = FindClassAny(api, "UnityEngine", "Matrix4x4");

        if (!meta.clsUnityObject || !meta.clsGameObject || !meta.clsTransform) {
            return false;
        }

        // System methods (strict signature + return type verification, no ambiguous name+argc fallbacks)
        meta.mObjToString = FindMethodBySig(api, meta.clsObject, "ToString", {}, 0, "System.String");
        meta.mObjEquals = FindMethodBySig(api, meta.clsObject, "Equals", {"System.Object"}, 0, "System.Boolean");
        meta.mArrayGetValue = FindMethodBySig(api, meta.clsArray, "GetValue", {"System.Int32"}, 0, "System.Object");
        meta.mArraySetValue = FindMethodBySig(api, meta.clsArray, "SetValue", {"System.Object", "System.Int32"}, 0, "System.Void");
        meta.mTypeGetFields = FindMethodBySig(api, meta.clsType, "GetFields", {"System.Reflection.BindingFlags"}, 0, "System.Reflection.FieldInfo[]");
        auto* clsMemberInfo = FindClassAny(api, "System.Reflection", "MemberInfo");
        meta.mMemberGetName = FindMethodBySig(api, clsMemberInfo, "get_Name", {}, 0, "System.String");
        meta.mFieldGetValue = FindMethodBySig(api, meta.clsFieldInfo, "GetValue", {"System.Object"}, 0, "System.Object");
        meta.mFieldSetValue = FindMethodBySig(api, meta.clsFieldInfo, "SetValue", {"System.Object", "System.Object"}, 0, "System.Void");
        meta.mMethodInvoke = FindMethodBySig(api, meta.clsMethodBase, "Invoke", {"System.Object", "System.Object[]"}, 0, "System.Object");
        meta.mEnumParse = FindMethodBySig(api, meta.clsEnum, "Parse", {"System.Type", "System.String", "System.Boolean"}, 1, "System.Object");
        if (!meta.mEnumParse) meta.mEnumParse = FindMethodBySig(api, meta.clsEnum, "Parse", {"System.Type", "System.String"}, 1, "System.Object");
        meta.mICollectionGetCount = FindMethodBySig(api, meta.clsICollection, "get_Count", {}, 0, "System.Int32");
        meta.mIListGetItem = FindMethodBySig(api, meta.clsIList, "get_Item", {"System.Int32"}, 0, "System.Object");
        meta.mIListSetItem = FindMethodBySig(api, meta.clsIList, "set_Item", {"System.Int32", "System.Object"}, 0, "System.Void");
        meta.mIDictGetEnumerator = FindMethodBySig(api, meta.clsIDictionary, "GetEnumerator", {}, 0, "System.Collections.IDictionaryEnumerator");
        meta.mIDictContains = FindMethodBySig(api, meta.clsIDictionary, "Contains", {"System.Object"}, 0, "System.Boolean");
        meta.mIDictGetItem = FindMethodBySig(api, meta.clsIDictionary, "get_Item", {"System.Object"}, 0, "System.Object");
        meta.mIDictSetItem = FindMethodBySig(api, meta.clsIDictionary, "set_Item", {"System.Object", "System.Object"}, 0, "System.Void");
        meta.mIDictGetIsReadOnly = FindMethodBySig(api, meta.clsIDictionary, "get_IsReadOnly", {}, 0, "System.Boolean");
        meta.mIDictEnumGetKey = FindMethodBySig(api, meta.clsIDictEnum, "get_Key", {}, 0, "System.Object");
        meta.mIDictEnumGetValue = FindMethodBySig(api, meta.clsIDictEnum, "get_Value", {}, 0, "System.Object");
        meta.mIEnumGetEnumerator = FindMethodBySig(api, meta.clsIEnumerable, "GetEnumerator", {}, 0, "System.Collections.IEnumerator");
        meta.mIEnumMoveNext = FindMethodBySig(api, meta.clsIEnumerator, "MoveNext", {}, 0, "System.Boolean");
        meta.mIEnumGetCurrent = FindMethodBySig(api, meta.clsIEnumerator, "get_Current", {}, 0, "System.Object");
        meta.mDecimalParse = FindMethodBySig(api, meta.clsDecimal, "Parse", {"System.String"}, 1, "System.Decimal");
        meta.mAttrIsDefined = FindMethodBySig(api, meta.clsAttribute, "IsDefined", {"System.Reflection.MemberInfo", "System.Type"}, 1, "System.Boolean");
        meta.mTypeGetMethods = FindMethodBySig(api, meta.clsType, "GetMethods", {"System.Reflection.BindingFlags"}, 0, "System.Reflection.MethodInfo[]");
        meta.mTypeGetCtors = FindMethodBySig(api, meta.clsType, "GetConstructors", {"System.Reflection.BindingFlags"}, 0, "System.Reflection.ConstructorInfo[]");
        meta.mMethodGetParams = FindMethodBySig(api, meta.clsMethodBase, "GetParameters", {}, 0, "System.Reflection.ParameterInfo[]");
        meta.mMethodGetIsStatic = FindMethodBySig(api, meta.clsMethodBase, "get_IsStatic", {}, 0, "System.Boolean");
        meta.mMethodIsGenericDef = FindMethodBySig(api, meta.clsMethodBase, "get_IsGenericMethodDefinition", {}, 0, "System.Boolean");
        meta.mMethodGetGenericArgs = FindMethodBySig(api, meta.clsMethodBase, "GetGenericArguments", {}, 0, "System.Type[]");
        meta.mMethodMakeGeneric = FindMethodBySig(api, meta.clsMethodInfo, "MakeGenericMethod", {"System.Type[]"}, 0, "System.Reflection.MethodInfo");
        meta.mParamGetName = FindMethodBySig(api, meta.clsParameterInfo, "get_Name", {}, 0, "System.String");
        meta.mParamGetType = FindMethodBySig(api, meta.clsParameterInfo, "get_ParameterType", {}, 0, "System.Type");
        meta.mParamGetIsOptional = FindMethodBySig(api, meta.clsParameterInfo, "get_IsOptional", {}, 0, "System.Boolean");
        meta.mParamGetHasDefault = FindMethodBySig(api, meta.clsParameterInfo, "get_HasDefaultValue", {}, 0, "System.Boolean");
        meta.mParamGetDefaultValue = FindMethodBySig(api, meta.clsParameterInfo, "get_DefaultValue", {}, 0, "System.Object");
        meta.mParamGetIsOut = FindMethodBySig(api, meta.clsParameterInfo, "get_IsOut", {}, 0, "System.Boolean");
        meta.mTypeGetFullName = FindMethodBySig(api, meta.clsType, "get_FullName", {}, 0, "System.String");
        meta.mTypeGetIsAbstract = FindMethodBySig(api, meta.clsType, "get_IsAbstract", {}, 0, "System.Boolean");

        // Unity methods (H5: full signature + static + return-type verification)
        meta.mUnityObjOpImplicit = FindMethodBySig(api, meta.clsUnityObject, "op_Implicit", {"UnityEngine.Object"}, 1, "System.Boolean");
        meta.mUnityObjGetName = FindMethodBySig(api, meta.clsUnityObject, "get_name", {}, 0, "System.String");
        meta.mResourcesFindAll = FindMethodBySig(api, meta.clsResources, "FindObjectsOfTypeAll", {"System.Type"}, 1, "UnityEngine.Object[]");

        meta.mGoGetTransform = FindMethodBySig(api, meta.clsGameObject, "get_transform", {}, 0, "UnityEngine.Transform");
        meta.mGoGetActiveSelf = FindMethodBySig(api, meta.clsGameObject, "get_activeSelf", {}, 0, "System.Boolean");
        meta.mGoGetActiveInHierarchy = FindMethodBySig(api, meta.clsGameObject, "get_activeInHierarchy", {}, 0, "System.Boolean");
        meta.mGoSetActive = FindMethodBySig(api, meta.clsGameObject, "SetActive", {"System.Boolean"}, 0, "System.Void");
        meta.mGoGetTag = FindMethodBySig(api, meta.clsGameObject, "get_tag", {}, 0, "System.String");
        meta.mGoGetLayer = FindMethodBySig(api, meta.clsGameObject, "get_layer", {}, 0, "System.Int32");
        meta.mGoGetScene = FindMethodBySig(api, meta.clsGameObject, "get_scene", {}, 0, "UnityEngine.SceneManagement.Scene");
        meta.mGoGetComponents = FindMethodBySig(api, meta.clsGameObject, "GetComponents", {"System.Type"}, 0, "UnityEngine.Component[]");

        meta.mCompGetGameObject = FindMethodBySig(api, meta.clsComponent, "get_gameObject", {}, 0, "UnityEngine.GameObject");
        meta.mCompGetTransform = FindMethodBySig(api, meta.clsComponent, "get_transform", {}, 0, "UnityEngine.Transform");
        meta.mBehaviourGetEnabled = FindMethodBySig(api, meta.clsBehaviour, "get_enabled", {}, 0, "System.Boolean");
        meta.mBehaviourSetEnabled = FindMethodBySig(api, meta.clsBehaviour, "set_enabled", {"System.Boolean"}, 0, "System.Void");

        meta.mTfGetPos = FindMethodBySig(api, meta.clsTransform, "get_position", {}, 0, "UnityEngine.Vector3");
        meta.mTfSetPos = FindMethodBySig(api, meta.clsTransform, "set_position", {"UnityEngine.Vector3"}, 0, "System.Void");
        meta.mTfGetRot = FindMethodBySig(api, meta.clsTransform, "get_rotation", {}, 0, "UnityEngine.Quaternion");
        meta.mTfSetRot = FindMethodBySig(api, meta.clsTransform, "set_rotation", {"UnityEngine.Quaternion"}, 0, "System.Void");
        meta.mTfGetLocalPos = FindMethodBySig(api, meta.clsTransform, "get_localPosition", {}, 0, "UnityEngine.Vector3");
        meta.mTfGetLocalEuler = FindMethodBySig(api, meta.clsTransform, "get_localEulerAngles", {}, 0, "UnityEngine.Vector3");
        meta.mTfGetLocalScale = FindMethodBySig(api, meta.clsTransform, "get_localScale", {}, 0, "UnityEngine.Vector3");
        meta.mTfSetLocalScale = FindMethodBySig(api, meta.clsTransform, "set_localScale", {"UnityEngine.Vector3"}, 0, "System.Void");
        meta.mTfGetWorldToLocal = FindMethodBySig(api, meta.clsTransform, "get_worldToLocalMatrix", {}, 0, "UnityEngine.Matrix4x4");
        meta.mTfGetLocalToWorld = FindMethodBySig(api, meta.clsTransform, "get_localToWorldMatrix", {}, 0, "UnityEngine.Matrix4x4");
        meta.mTfGetParent = FindMethodBySig(api, meta.clsTransform, "get_parent", {}, 0, "UnityEngine.Transform");
        meta.mTfGetChildCount = FindMethodBySig(api, meta.clsTransform, "get_childCount", {}, 0, "System.Int32");
        meta.mTfGetChild = FindMethodBySig(api, meta.clsTransform, "GetChild", {"System.Int32"}, 0, "UnityEngine.Transform");

        meta.mCamGetMain = FindMethodBySig(api, meta.clsCamera, "get_main", {}, 1, "UnityEngine.Camera");
        meta.mCamGetAllCameras = FindMethodBySig(api, meta.clsCamera, "get_allCameras", {}, 1, "UnityEngine.Camera[]");
        meta.mCamGetW2C = FindMethodBySig(api, meta.clsCamera, "get_worldToCameraMatrix", {}, 0, "UnityEngine.Matrix4x4");
        meta.mCamGetProj = FindMethodBySig(api, meta.clsCamera, "get_projectionMatrix", {}, 0, "UnityEngine.Matrix4x4");
        meta.mCamGetPixelW = FindMethodBySig(api, meta.clsCamera, "get_pixelWidth", {}, 0, "System.Int32");
        meta.mCamGetPixelH = FindMethodBySig(api, meta.clsCamera, "get_pixelHeight", {}, 0, "System.Int32");
        meta.mCamGetFov = FindMethodBySig(api, meta.clsCamera, "get_fieldOfView", {}, 0, "System.Single");
        meta.mCamGetEnabled = FindMethodBySig(api, meta.clsCamera, "get_enabled", {}, 0, "System.Boolean");
        meta.mCamGetDepth = FindMethodBySig(api, meta.clsCamera, "get_depth", {}, 0, "System.Single");
        meta.mCamGetRect = FindMethodBySig(api, meta.clsCamera, "get_rect", {}, 0, "UnityEngine.Rect");

        meta.mRendererGetEnabled = FindMethodBySig(api, meta.clsRenderer, "get_enabled", {}, 0, "System.Boolean");
        meta.mRendererSetEnabled = FindMethodBySig(api, meta.clsRenderer, "set_enabled", {"System.Boolean"}, 0, "System.Void");
        meta.mRendererGetIsVisible = FindMethodBySig(api, meta.clsRenderer, "get_isVisible", {}, 0, "System.Boolean");
        meta.mRendererGetForceRenderingOff = FindMethodBySig(api, meta.clsRenderer, "get_forceRenderingOff", {}, 0, "System.Boolean");
        meta.mRendererGetShadowCastingMode = FindMethodBySig(api, meta.clsRenderer, "get_shadowCastingMode", {}, 0, "UnityEngine.Rendering.ShadowCastingMode");
        meta.mRendererGetBounds = FindMethodBySig(api, meta.clsRenderer, "get_bounds", {}, 0, "UnityEngine.Bounds");
        meta.mRendererGetLocalBounds = FindMethodBySig(api, meta.clsRenderer, "get_localBounds", {}, 0, "UnityEngine.Bounds");
        meta.mColliderGetEnabled = FindMethodBySig(api, meta.clsCollider, "get_enabled", {}, 0, "System.Boolean");
        meta.mColliderSetEnabled = FindMethodBySig(api, meta.clsCollider, "set_enabled", {"System.Boolean"}, 0, "System.Void");
        meta.mColliderGetBounds = FindMethodBySig(api, meta.clsCollider, "get_bounds", {}, 0, "UnityEngine.Bounds");
        meta.mColliderGetIsTrigger = FindMethodBySig(api, meta.clsCollider, "get_isTrigger", {}, 0, "System.Boolean");
        meta.mMeshColliderGetSharedMesh = FindMethodBySig(api, meta.clsMeshCollider, "get_sharedMesh", {}, 0, "UnityEngine.Mesh");
        meta.mPhysicsRaycastAll = FindMethodBySig(api, meta.clsPhysics, "RaycastAll", {"UnityEngine.Ray", "System.Single"}, 1, "UnityEngine.RaycastHit[]");
        meta.mRaycastHitGetCollider = FindMethodBySig(api, meta.clsRaycastHit, "get_collider", {}, 0, "UnityEngine.Collider");
        meta.mRaycastHitGetDistance = FindMethodBySig(api, meta.clsRaycastHit, "get_distance", {}, 0, "System.Single");

        meta.mSceneMgrGetCount = FindMethodBySig(api, meta.clsSceneManager, "get_sceneCount", {}, 1, "System.Int32");
        meta.mSceneMgrGetSceneAt = FindMethodBySig(api, meta.clsSceneManager, "GetSceneAt", {"System.Int32"}, 1, "UnityEngine.SceneManagement.Scene");
        meta.mSceneMgrGetActiveScene = FindMethodBySig(api, meta.clsSceneManager, "GetActiveScene", {}, 1, "UnityEngine.SceneManagement.Scene");
        meta.mSceneGetName = FindMethodBySig(api, meta.clsScene, "get_name", {}, 0, "System.String");
        meta.mSceneGetRootGos = FindMethodBySig(api, meta.clsScene, "GetRootGameObjects", {}, 0, "UnityEngine.GameObject[]");

        meta.mRectTfGetWorldCorners = FindMethodBySig(api, meta.clsRectTransform, "GetWorldCorners", {"UnityEngine.Vector3[]"}, 0, "System.Void");
        meta.mRectTfGetRect = FindMethodBySig(api, meta.clsRectTransform, "get_rect", {}, 0, "UnityEngine.Rect");
        meta.mCanvasGetRenderMode = FindMethodBySig(api, meta.clsCanvas, "get_renderMode", {}, 0, "UnityEngine.RenderMode");
        meta.mCanvasGetSortingOrder = FindMethodBySig(api, meta.clsCanvas, "get_sortingOrder", {}, 0, "System.Int32");
        meta.mCanvasGetOverrideSorting = FindMethodBySig(api, meta.clsCanvas, "get_overrideSorting", {}, 0, "System.Boolean");
        meta.mCanvasGetRootCanvas = FindMethodBySig(api, meta.clsCanvas, "get_rootCanvas", {}, 0, "UnityEngine.Canvas");
        meta.mCanvasGetWorldCamera = FindMethodBySig(api, meta.clsCanvas, "get_worldCamera", {}, 0, "UnityEngine.Camera");
        meta.mCanvasGetRenderingDisplaySize = FindMethodBySig(api, meta.clsCanvas, "get_renderingDisplaySize", {}, 0, "UnityEngine.Vector2");
        meta.mCanvasGetPixelRect = FindMethodBySig(api, meta.clsCanvas, "get_pixelRect", {}, 0, "UnityEngine.Rect");
        meta.mCanvasRendererGetCull = FindMethodBySig(api, meta.clsCanvasRenderer, "get_cull", {}, 0, "System.Boolean");
        meta.mCanvasRendererGetInheritedAlpha = FindMethodBySig(api, meta.clsCanvasRenderer, "GetInheritedAlpha", {}, 0, "System.Single");
        meta.mGraphicGetCanvas = FindMethodBySig(api, meta.clsGraphic, "get_canvas", {}, 0, "UnityEngine.Canvas");
        meta.mGraphicGetRectTf = FindMethodBySig(api, meta.clsGraphic, "get_rectTransform", {}, 0, "UnityEngine.RectTransform");
        meta.mGraphicGetDepth = FindMethodBySig(api, meta.clsGraphic, "get_depth", {}, 0, "System.Int32");
        meta.mGraphicGetCanvasRenderer = FindMethodBySig(api, meta.clsGraphic, "get_canvasRenderer", {}, 0, "UnityEngine.CanvasRenderer");
        if (meta.clsGraphicRegistry) {
            Il2CppField* fInst = api.v1.il2cpp_class_get_field_from_name(meta.clsGraphicRegistry, "s_Instance");
            if (ValidateFieldContract(api, fInst, /*expectStatic=*/true, /*expectValueType=*/false, meta.clsGraphicRegistry)) {
                meta.fGraphicRegistryInstance = fInst;
            }
            Il2CppField* fGfx = api.v1.il2cpp_class_get_field_from_name(meta.clsGraphicRegistry, "m_Graphics");
            if (ValidateFieldContract(api, fGfx, /*expectStatic=*/false, /*expectValueType=*/false, meta.clsIDictionary)) {
                meta.fGraphicRegistryGraphics = fGfx;
            }
            if (const Il2CppMethod* mGetGfx = FindMethodBySig(
                    api, meta.clsGraphicRegistry, "GetGraphicsForCanvas", {"UnityEngine.Canvas"}, 1, nullptr)) {
                bool retOk = true;
                if (api.v1.il2cpp_method_get_return_type) {
                    const Il2CppType* rt = api.v1.il2cpp_method_get_return_type(mGetGfx);
                    if (!rt) {
                        retOk = false;
                    } else {
                        if (api.v1.il2cpp_type_get_name && api.v1.il2cpp_free) {
                            const std::string rn = TypeName(api, rt);
                            if (rn.empty() || rn == "System.Void") retOk = false;
                        }
                        if (retOk && api.il2cpp_class_from_type) {
                            Il2CppClass* rCls = api.il2cpp_class_from_type(rt);
                            if (!rCls || (api.il2cpp_class_is_valuetype && api.il2cpp_class_is_valuetype(rCls))) {
                                retOk = false;
                            } else if (meta.clsIEnumerable && api.v1.il2cpp_class_is_assignable_from) {
                                const bool isCol =
                                    api.v1.il2cpp_class_is_assignable_from(meta.clsIEnumerable, rCls) ||
                                    (meta.clsIList && api.v1.il2cpp_class_is_assignable_from(meta.clsIList, rCls));
                                bool hasValidListFields = false;
                                if (api.v1.il2cpp_class_get_field_from_name) {
                                    Il2CppField* fMList = api.v1.il2cpp_class_get_field_from_name(rCls, "m_List");
                                    Il2CppField* fItems = api.v1.il2cpp_class_get_field_from_name(rCls, "_items");
                                    hasValidListFields =
                                        (fMList && ValidateFieldContract(api, fMList, false, false)) ||
                                        (fItems && ValidateRefArrayField(api, fItems, meta.clsGraphic));
                                }
                                if (api.il2cpp_class_get_element_class) {
                                    if (Il2CppClass* rElem = api.il2cpp_class_get_element_class(rCls)) {
                                        if (meta.clsGraphic &&
                                            !api.v1.il2cpp_class_is_assignable_from(meta.clsGraphic, rElem)) {
                                            retOk = false;
                                        }
                                    }
                                }
                                if (!isCol && !hasValidListFields) retOk = false;
                            }
                        }
                    }
                }
                if (retOk) meta.mGraphicRegistryGetGraphics = mGetGfx;
            }
        }
        meta.mEventSystemGetCurrent = FindMethodBySig(api, meta.clsEventSystem, "get_current", {}, 1, "UnityEngine.EventSystems.EventSystem");
        meta.mScreenGetWidth = FindMethodBySig(api, meta.clsScreen, "get_width", {}, 1, "System.Int32");
        meta.mScreenGetHeight = FindMethodBySig(api, meta.clsScreen, "get_height", {}, 1, "System.Int32");

        meta.resolved = true;
        return true;
    }

    // ---------- Handle Tracking & Liveness ----------

    bool IsUnityObject(const CabbirdIl2CppApiV2& api, Il2CppObject* obj) const {
        if (!obj || !meta.clsUnityObject) return false;
        auto* cls = seh::ObjectGetClass(api, obj);
        return cls && api.v1.il2cpp_class_is_assignable_from(meta.clsUnityObject, cls);
    }

    bool IsAlive(const CabbirdIl2CppApiV2& api, Il2CppObject* obj) const {
        if (!obj) return false;
        if (!IsUnityObject(api, obj)) return true;
        if (!meta.mUnityObjOpImplicit) return true;
        void* args[]{obj};
        uint8_t alive = 0;
        return InvokeVal(api, meta.mUnityObjOpImplicit, nullptr, args, alive) && alive != 0;
    }

    uint64_t TrackObject(const CabbirdIl2CppApiV2& api, Il2CppObject* obj, bool pin = false) {
        if (!obj) return 0;
        const uintptr_t raw = reinterpret_cast<uintptr_t>(obj);
        // O(1) reuse lookup, verified against live GC handle target
        if (auto pit = ptrToObjId.find(raw); pit != ptrToObjId.end()) {
            auto hit = handles.find(pit->second);
            if (hit != handles.end() && hit->second.handle &&
                api.v1.il2cpp_gchandle_get_target(hit->second.handle) == obj) {
                if (pin) hit->second.pinned = true;
                return pit->second;
            }
            ptrToObjId.erase(pit);
        }
        if (!pin && transientOrder.size() >= kMaxTransientHandles) {
            PruneTransientHandles(api);
        }
        auto h = api.v1.il2cpp_gchandle_new(obj, false);
        if (!h) return 0;
        const uint64_t id = nextObjId++;
        handles.emplace(id, TrackedHandle{h, pin});
        ptrToObjId[raw] = id;
        if (!pin) {
            transientOrder.push_back(id);
        }
        return id;
    }

    void PinObject(uint64_t objId) {
        auto it = handles.find(objId);
        if (it != handles.end()) it->second.pinned = true;
    }

    void UnpinObject(uint64_t objId) {
        auto it = handles.find(objId);
        if (it != handles.end()) {
            it->second.pinned = false;
            if (it->second.backupPinCount == 0 && it->second.snapshotPinCount == 0) {
                transientOrder.push_back(objId);
            }
        }
    }

    void PinBackupRef(uint64_t objId) {
        if (!objId) return;
        auto it = handles.find(objId);
        if (it != handles.end()) {
            ++it->second.backupPinCount;
        }
    }

    void UnpinBackupRef(uint64_t objId) {
        if (!objId) return;
        auto it = handles.find(objId);
        if (it != handles.end() && it->second.backupPinCount > 0) {
            --it->second.backupPinCount;
            if (!it->second.pinned && it->second.backupPinCount == 0 && it->second.snapshotPinCount == 0) {
                transientOrder.push_back(objId);
            }
        }
    }

    void PinSnapshotRef(uint64_t objId) {
        if (!objId) return;
        auto it = handles.find(objId);
        if (it != handles.end()) {
            ++it->second.snapshotPinCount;
        }
    }

    void UnpinSnapshotRef(uint64_t objId) {
        if (!objId) return;
        auto it = handles.find(objId);
        if (it != handles.end() && it->second.snapshotPinCount > 0) {
            --it->second.snapshotPinCount;
            if (!it->second.pinned && it->second.backupPinCount == 0 && it->second.snapshotPinCount == 0) {
                transientOrder.push_back(objId);
            }
        }
    }

    void CommitSnapshotPins(const CabbirdIl2CppApiV2& api,
                            std::vector<uint64_t>& slot,
                            std::vector<uint64_t>&& alreadyPinnedNewIds) {
        for (uint64_t oldId : slot) {
            UnpinSnapshotRef(oldId);
        }
        slot = std::move(alreadyPinnedNewIds);
        PruneTransientHandles(api);
    }

    Il2CppObject* ResolveObject(const CabbirdIl2CppApiV2& api, uint64_t objId) const {
        if (!objId) return nullptr;
        auto it = handles.find(objId);
        if (it == handles.end() || !it->second.handle) return nullptr;
        auto* obj = api.v1.il2cpp_gchandle_get_target(it->second.handle);
        return IsAlive(api, obj) ? obj : nullptr;
    }

    void PruneTransientHandles(const CabbirdIl2CppApiV2& api) {
        if (transientOrder.size() < kMaxTransientHandles) return;
        const size_t targetDrop = transientOrder.size() - (kMaxTransientHandles * 3 / 4);
        size_t dropped = 0;
        std::vector<uint64_t> remaining;
        remaining.reserve(transientOrder.size());
        for (uint64_t id : transientOrder) {
            auto it = handles.find(id);
            if (it == handles.end()) continue;
            if (it->second.pinned || it->second.backupPinCount > 0 || it->second.snapshotPinCount > 0) continue;
            if (dropped < targetDrop) {
                if (it->second.handle) {
                    if (auto* target = api.v1.il2cpp_gchandle_get_target(it->second.handle)) {
                        const uintptr_t raw = reinterpret_cast<uintptr_t>(target);
                        if (auto pit = ptrToObjId.find(raw); pit != ptrToObjId.end() && pit->second == id) {
                            ptrToObjId.erase(pit);
                        }
                    }
                    api.v1.il2cpp_gchandle_free(it->second.handle);
                }
                handles.erase(it);
                structParents.erase(id);
                ++dropped;
            } else {
                remaining.push_back(id);
            }
        }
        transientOrder = std::move(remaining);
    }

    std::string UnityObjectName(const CabbirdIl2CppApiV2& api, Il2CppObject* obj) const {
        if (!obj || !IsUnityObject(api, obj) || !meta.mUnityObjGetName) return {};
        Il2CppObject* str = nullptr;
        if (seh::Invoke(api, meta.mUnityObjGetName, obj, nullptr, &str) && str) {
            return ReadString(api, str);
        }
        return {};
    }

    std::string ObjectShortLabel(const CabbirdIl2CppApiV2& api, Il2CppObject* obj) const {
        if (!obj) return "null";
        auto* cls = seh::ObjectGetClass(api, obj);
        std::string clsName = cls ? api.il2cpp_class_get_name(cls) : "Object";
        if (IsUnityObject(api, obj)) {
            if (!IsAlive(api, obj)) return "<Destroyed " + clsName + ">";
            const std::string n = UnityObjectName(api, obj);
            if (!n.empty()) return n + " (" + clsName + ")";
        }
        return clsName + " @ " + FormatHexPtr(reinterpret_cast<uintptr_t>(obj));
    }

    Il2CppObject* GetGameObjectOf(const CabbirdIl2CppApiV2& api, Il2CppObject* obj) const {
        if (!obj) return nullptr;
        auto* cls = seh::ObjectGetClass(api, obj);
        if (!cls) return nullptr;
        if (meta.clsGameObject && api.v1.il2cpp_class_is_assignable_from(meta.clsGameObject, cls)) {
            return IsAlive(api, obj) ? obj : nullptr;
        }
        if (meta.clsComponent && api.v1.il2cpp_class_is_assignable_from(meta.clsComponent, cls) && meta.mCompGetGameObject) {
            Il2CppObject* go = nullptr;
            if (seh::Invoke(api, meta.mCompGetGameObject, obj, nullptr, &go) && go && IsAlive(api, go)) return go;
        }
        return nullptr;
    }

    Il2CppObject* GetTransformOf(const CabbirdIl2CppApiV2& api, Il2CppObject* obj) const {
        if (!obj) return nullptr;
        auto* cls = seh::ObjectGetClass(api, obj);
        if (!cls) return nullptr;
        if (meta.clsTransform && api.v1.il2cpp_class_is_assignable_from(meta.clsTransform, cls)) {
            return IsAlive(api, obj) ? obj : nullptr;
        }
        if (meta.clsGameObject && api.v1.il2cpp_class_is_assignable_from(meta.clsGameObject, cls) && meta.mGoGetTransform) {
            Il2CppObject* tf = nullptr;
            if (seh::Invoke(api, meta.mGoGetTransform, obj, nullptr, &tf) && tf && IsAlive(api, tf)) return tf;
        }
        if (meta.clsComponent && api.v1.il2cpp_class_is_assignable_from(meta.clsComponent, cls) && meta.mCompGetTransform) {
            Il2CppObject* tf = nullptr;
            if (seh::Invoke(api, meta.mCompGetTransform, obj, nullptr, &tf) && tf && IsAlive(api, tf)) return tf;
        }
        return nullptr;
    }

    std::string BuildHierarchyPath(const CabbirdIl2CppApiV2& api, Il2CppObject* go) const {
        if (!go) return {};
        Il2CppObject* tf = GetTransformOf(api, go);
        if (!tf) return UnityObjectName(api, go);
        std::vector<std::string> parts;
        for (int depth = 0; depth < 64 && tf && IsAlive(api, tf); ++depth) {
            Il2CppObject* curGo = GetGameObjectOf(api, tf);
            parts.push_back(curGo ? UnityObjectName(api, curGo) : "?");
            Il2CppObject* parent = nullptr;
            if (!meta.mTfGetParent || !seh::Invoke(api, meta.mTfGetParent, tf, nullptr, &parent)) break;
            tf = parent;
        }
        std::string path;
        for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
            if (!path.empty()) path += '/';
            path += *it;
        }
        return path;
    }

    // ---------- Camera Projection ----------

    Il2CppObject* GetActiveCamera(const CabbirdIl2CppApiV2& api) const {
        if (meta.mCamGetMain) {
            Il2CppObject* cam = nullptr;
            if (seh::Invoke(api, meta.mCamGetMain, nullptr, nullptr, &cam) && cam && IsAlive(api, cam)) {
                return cam;
            }
        }
        if (meta.mCamGetAllCameras) {
            Il2CppObject* arr = nullptr;
            if (seh::Invoke(api, meta.mCamGetAllCameras, nullptr, nullptr, &arr) && arr) {
                const uint32_t len = api.v1.il2cpp_array_length(arr);
                Il2CppObject* best = nullptr;
                float bestDepth = -1e9f;
                for (uint32_t i = 0; i < len && i < 64; ++i) {
                    Il2CppObject* c = nullptr;
                    if (!ArrayReadRef(api, arr, i, &c) || !c || !IsAlive(api, c)) continue;
                    uint8_t en = 1;
                    if (meta.mCamGetEnabled) InvokeVal(api, meta.mCamGetEnabled, c, nullptr, en);
                    if (!en) continue;
                    float depth = 0.f;
                    if (meta.mCamGetDepth) InvokeVal(api, meta.mCamGetDepth, c, nullptr, depth);
                    if (!best || depth >= bestDepth) {
                        best = c;
                        bestDepth = depth;
                    }
                }
                if (best) return best;
            }
        }
        return nullptr;
    }

    bool ReadCameraProjectionFrom(const CabbirdIl2CppApiV2& api, Il2CppObject* cam, CameraProjection& out,
                                  UnityRect* outNormRect = nullptr, float* outDepth = nullptr) const {
        out = {};
        if (!cam || !IsAlive(api, cam)) return false;
        UnityMat4 w2cRaw{}, projRaw{};
        int32_t pw = 0, ph = 0;
        if (!InvokeVal(api, meta.mCamGetW2C, cam, nullptr, w2cRaw) ||
            !InvokeVal(api, meta.mCamGetProj, cam, nullptr, projRaw) ||
            !InvokeVal(api, meta.mCamGetPixelW, cam, nullptr, pw) ||
            !InvokeVal(api, meta.mCamGetPixelH, cam, nullptr, ph) ||
            pw <= 1 || ph <= 1) {
            return false;
        }
        const Mat4 w2c = Mat4::FromUnityColumnMajor(w2cRaw.m);
        const Mat4 proj = Mat4::FromUnityColumnMajor(projRaw.m);
        if (!w2c.IsFinite() || !proj.IsFinite()) return false;
        out.viewProjection = Mat4::Multiply(proj, w2c);
        if (!out.viewProjection.IsFinite()) return false;
        out.viewportW = static_cast<float>(pw);
        out.viewportH = static_cast<float>(ph);
        float fov = 50.f;
        if (meta.mCamGetFov && InvokeVal(api, meta.mCamGetFov, cam, nullptr, fov) && std::isfinite(fov)) {
            out.verticalFovDeg = fov;
        }
        if (outNormRect) {
            UnityRect r{0.f, 0.f, 1.f, 1.f};
            if (meta.mCamGetRect && InvokeVal(api, meta.mCamGetRect, cam, nullptr, r) &&
                std::isfinite(r.x) && std::isfinite(r.y) && r.w > 1e-4f && r.h > 1e-4f) {
                *outNormRect = r;
            } else {
                *outNormRect = {0.f, 0.f, 1.f, 1.f};
            }
        }
        if (outDepth) {
            float d = 0.f;
            if (meta.mCamGetDepth && InvokeVal(api, meta.mCamGetDepth, cam, nullptr, d) && std::isfinite(d)) {
                *outDepth = d;
            } else {
                *outDepth = 0.f;
            }
        }
        if (Il2CppObject* tf = GetTransformOf(api, cam)) {
            UnityVec3 pos{};
            UnityQuat rot{};
            if (InvokeVal(api, meta.mTfGetPos, tf, nullptr, pos)) out.cameraPos = FromUnity(pos);
            if (InvokeVal(api, meta.mTfGetRot, tf, nullptr, rot)) out.cameraRot = FromUnity(rot);
        }
        out.valid = true;
        return true;
    }

    bool ReadCameraProjection(const CabbirdIl2CppApiV2& api, CameraProjection& out) const {
        return ReadCameraProjectionFrom(api, GetActiveCamera(api), out);
    }

    // ---------- Bounds & Transform Computation ----------

    bool ReadTransformPose(const CabbirdIl2CppApiV2& api, Il2CppObject* tf,
                           TransformPose& outWorld, Vec3* outLocalPos = nullptr,
                           Vec3* outLocalEuler = nullptr) const {
        if (!tf || !IsAlive(api, tf)) return false;
        UnityVec3 pos{}, scale{1.f, 1.f, 1.f};
        UnityQuat rot{0.f, 0.f, 0.f, 1.f};
        // H2: Require all three world pose getters to succeed so backups are never half-captured.
        if (!meta.mTfGetPos || !InvokeVal(api, meta.mTfGetPos, tf, nullptr, pos)) return false;
        if (!meta.mTfGetRot || !InvokeVal(api, meta.mTfGetRot, tf, nullptr, rot)) return false;
        if (!meta.mTfGetLocalScale || !InvokeVal(api, meta.mTfGetLocalScale, tf, nullptr, scale)) return false;
        outWorld.position = FromUnity(pos);
        outWorld.rotation = FromUnity(rot);
        outWorld.scale = FromUnity(scale);
        if (outLocalPos && meta.mTfGetLocalPos) {
            UnityVec3 lp{};
            if (InvokeVal(api, meta.mTfGetLocalPos, tf, nullptr, lp)) *outLocalPos = FromUnity(lp);
        }
        if (outLocalEuler && meta.mTfGetLocalEuler) {
            UnityVec3 le{};
            if (InvokeVal(api, meta.mTfGetLocalEuler, tf, nullptr, le)) *outLocalEuler = FromUnity(le);
        }
        return true;
    }

    bool WriteTransformWorldPose(const CabbirdIl2CppApiV2& api, uint64_t objId,
                                 const TransformPose& pose, bool writePos, bool writeRot, bool writeScale,
                                 bool recordBackup = true) {
        ClearError();
        Il2CppObject* obj = ResolveObject(api, objId);
        Il2CppObject* tf = GetTransformOf(api, obj);
        if (!tf) {
            lastErrorCode = InspectorErrorCode::ObjectDead;
            return false;
        }
        const bool needBackup = recordBackup && (originalTransforms.find(objId) == originalTransforms.end());
        TransformPose orig{};
        const bool hasOrig = needBackup && ReadTransformPose(api, tf, orig);
        // H2/H3: Never apply an irreversible Transform mutation if the original pose cannot be captured.
        if (needBackup && !hasOrig) {
            lastErrorCode = InspectorErrorCode::BackupCaptureFailed;
            return false;
        }

        const bool anyRequested = writePos || writeRot || writeScale;
        bool ok = true;
        bool wroteAny = false;
        if (writePos) {
            if (!meta.mTfSetPos || !pose.position.IsFinite()) {
                ok = false;
            } else {
                UnityVec3 p = ToUnity(pose.position);
                void* args[]{&p};
                Il2CppObject* res = nullptr;
                if (seh::Invoke(api, meta.mTfSetPos, tf, args, &res)) {
                    wroteAny = true;
                } else {
                    ok = false;
                }
            }
        }
        if (writeRot) {
            if (!meta.mTfSetRot || !pose.rotation.IsFinite()) {
                ok = false;
            } else {
                UnityQuat q = ToUnity(pose.rotation);
                void* args[]{&q};
                Il2CppObject* res = nullptr;
                if (seh::Invoke(api, meta.mTfSetRot, tf, args, &res)) {
                    wroteAny = true;
                } else {
                    ok = false;
                }
            }
        }
        if (writeScale) {
            if (!meta.mTfSetLocalScale || !pose.scale.IsFinite()) {
                ok = false;
            } else {
                UnityVec3 s = ToUnity(pose.scale);
                void* args[]{&s};
                Il2CppObject* res = nullptr;
                if (seh::Invoke(api, meta.mTfSetLocalScale, tf, args, &res)) {
                    wroteAny = true;
                } else {
                    ok = false;
                }
            }
        }
        // H2: If ANY setter mutated live game state (even if a later setter failed),
        // ALWAYS commit the backup so RestoreAllEdits can revert the partial mutation.
        if (wroteAny && needBackup && hasOrig) {
            originalTransforms[objId] = {orig, orig.scale};
            PinBackupRef(objId);
        }
        return anyRequested ? (ok && wroteAny) : true;
    }

    bool RestoreTransformBackup(const CabbirdIl2CppApiV2& api, uint64_t objId) {
        ClearError();
        auto it = originalTransforms.find(objId);
        if (it == originalTransforms.end()) return false;
        const TransformBackup tb = it->second;
        if (!WriteTransformWorldPose(api, objId, tb.worldPose, true, true, true, false)) {
            return false;
        }
        originalTransforms.erase(it);
        UnpinBackupRef(objId);
        return true;
    }

    // Set GameObject.SetActive or Behaviour/Renderer/Collider.enabled with reversible backup tracking.
    bool SetActiveOrEnabled(const CabbirdIl2CppApiV2& api, uint64_t objId, bool active,
                            std::string& outError, bool recordBackup = true) {
        ClearError();
        outError.clear();
        Il2CppObject* obj = ResolveObject(api, objId);
        if (!obj) {
            RecordError(outError, InspectorErrorCode::ObjectDead, "Target object is no longer alive");
            return false;
        }
        auto* cls = seh::ObjectGetClass(api, obj);
        uint8_t val = active ? 1 : 0;
        void* iargs[]{&val};
        Il2CppObject* res = nullptr;

        if (cls && meta.clsGameObject && meta.mGoSetActive &&
            api.v1.il2cpp_class_is_assignable_from(meta.clsGameObject, cls)) {
            uint8_t origVal = 1;
            const bool needBackup = recordBackup && originalActiveStates.find(objId) == originalActiveStates.end();
            const bool hasOrig = needBackup && meta.mGoGetActiveSelf && InvokeVal(api, meta.mGoGetActiveSelf, obj, nullptr, origVal);
            if (needBackup && !hasOrig) {
                RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                            "Cannot capture original active state for backup");
                return false;
            }
            if (!seh::Invoke(api, meta.mGoSetActive, obj, iargs, &res)) {
                RecordError(outError, InspectorErrorCode::WriteFailed, "GameObject.SetActive failed");
                return false;
            }
            if (needBackup && hasOrig) {
                originalActiveStates[objId] = {true, origVal != 0};
                PinBackupRef(objId);
            }
            return true;
        }

        const Il2CppMethod* getter = nullptr;
        const Il2CppMethod* setter = nullptr;
        if (cls && meta.clsBehaviour && meta.mBehaviourSetEnabled &&
            api.v1.il2cpp_class_is_assignable_from(meta.clsBehaviour, cls)) {
            getter = meta.mBehaviourGetEnabled;
            setter = meta.mBehaviourSetEnabled;
        } else if (cls && meta.clsRenderer && meta.mRendererSetEnabled &&
                   api.v1.il2cpp_class_is_assignable_from(meta.clsRenderer, cls)) {
            getter = meta.mRendererGetEnabled;
            setter = meta.mRendererSetEnabled;
        } else if (cls && meta.clsCollider && meta.mColliderSetEnabled &&
                   api.v1.il2cpp_class_is_assignable_from(meta.clsCollider, cls)) {
            getter = meta.mColliderGetEnabled;
            setter = meta.mColliderSetEnabled;
        }
        if (setter) {
            uint8_t origVal = 1;
            const bool needBackup = recordBackup && originalActiveStates.find(objId) == originalActiveStates.end();
            const bool hasOrig = needBackup && getter && InvokeVal(api, getter, obj, nullptr, origVal);
            if (needBackup && !hasOrig) {
                RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                            "Cannot capture original enabled state for backup");
                return false;
            }
            if (!seh::Invoke(api, setter, obj, iargs, &res)) {
                RecordError(outError, InspectorErrorCode::WriteFailed, "Component.set_enabled failed");
                return false;
            }
            if (needBackup && hasOrig) {
                originalActiveStates[objId] = {false, origVal != 0};
                PinBackupRef(objId);
            }
            return true;
        }

        if (Il2CppObject* go = GetGameObjectOf(api, obj); go && meta.mGoSetActive) {
            const uint64_t goId = TrackObject(api, go, false);
            uint8_t origVal = 1;
            const bool needBackup = recordBackup && goId && originalActiveStates.find(goId) == originalActiveStates.end();
            const bool hasOrig = needBackup && meta.mGoGetActiveSelf && InvokeVal(api, meta.mGoGetActiveSelf, go, nullptr, origVal);
            if (needBackup && !hasOrig) {
                RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                            "Cannot capture original active state for backup");
                return false;
            }
            if (!seh::Invoke(api, meta.mGoSetActive, go, iargs, &res)) {
                RecordError(outError, InspectorErrorCode::WriteFailed, "GameObject.SetActive failed");
                return false;
            }
            if (needBackup && hasOrig) {
                originalActiveStates[goId] = {true, origVal != 0};
                PinBackupRef(goId);
            }
            return true;
        }

        RecordError(outError, InspectorErrorCode::WriteFailed, "Object does not support active or enabled toggling");
        return false;
    }

    bool ComputeObjectBounds(const CabbirdIl2CppApiV2& api, Il2CppObject* go,
                             std::array<Vec3, 8>& outCorners, Vec3& outCenter) const {
        if (!go || !meta.clsRenderer || !meta.mGoGetComponents || !meta.mRendererGetBounds) return false;
        Il2CppObject* rendererType = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(meta.clsRenderer));
        if (!rendererType) return false;

        // First try renderers on this GameObject directly; if none, try child transforms (depth <= 2)
        auto collectFromGo = [&](Il2CppObject* g, Vec3& minPt, Vec3& maxPt, bool& any,
                                 bool& singleObb, std::array<Vec3, 8>& obbCorners) {
            void* args[]{rendererType};
            Il2CppObject* arr = nullptr;
            if (!seh::Invoke(api, meta.mGoGetComponents, g, args, &arr) || !arr) return;
            const uint32_t len = api.v1.il2cpp_array_length(arr);
            for (uint32_t i = 0; i < len && i < 32; ++i) {
                Il2CppObject* r = nullptr;
                if (!ArrayReadRef(api, arr, i, &r) || !r || !IsAlive(api, r)) continue;
                UnityBounds b{};
                if (!InvokeVal(api, meta.mRendererGetBounds, r, nullptr, b)) continue;
                Aabb ab{FromUnity(b.center), FromUnity(b.extents)};
                if (!ab.IsValid()) continue;
                const Vec3 lo = ab.center - ab.extents;
                const Vec3 hi = ab.center + ab.extents;
                if (!any) {
                    minPt = lo; maxPt = hi; any = true;
                    // Try exact OBB for single non-skinned renderer (SkinnedMeshRenderer localBounds is in rootBone space)
                    auto* rCls = seh::ObjectGetClass(api, r);
                    const bool isSkinned = rCls && meta.clsSkinnedMeshRenderer &&
                                           api.v1.il2cpp_class_is_assignable_from(meta.clsSkinnedMeshRenderer, rCls);
                    UnityBounds lb{};
                    UnityMat4 l2wRaw{};
                    Il2CppObject* rtf = GetTransformOf(api, r);
                    if (!isSkinned && rtf && meta.mRendererGetLocalBounds && meta.mTfGetLocalToWorld &&
                        InvokeVal(api, meta.mRendererGetLocalBounds, r, nullptr, lb) &&
                        InvokeVal(api, meta.mTfGetLocalToWorld, rtf, nullptr, l2wRaw)) {
                        Aabb lab{FromUnity(lb.center), FromUnity(lb.extents)};
                        Mat4 l2w = Mat4::FromUnityColumnMajor(l2wRaw.m);
                        if (lab.IsValid() && l2w.IsFinite()) {
                            auto lc = lab.Corners();
                            for (size_t k = 0; k < 8; ++k) obbCorners[k] = l2w.TransformPoint(lc[k]);
                            singleObb = true;
                        }
                    }
                } else {
                    singleObb = false;
                    minPt = {std::min(minPt.x, lo.x), std::min(minPt.y, lo.y), std::min(minPt.z, lo.z)};
                    maxPt = {std::max(maxPt.x, hi.x), std::max(maxPt.y, hi.y), std::max(maxPt.z, hi.z)};
                }
            }
        };

        Vec3 minPt{}, maxPt{};
        bool any = false, singleObb = false;
        std::array<Vec3, 8> obbCorners{};
        collectFromGo(go, minPt, maxPt, any, singleObb, obbCorners);

        if (!any) {
            // Walk immediate children (up to 48) so parent container GameObjects get their mesh bounds too
            Il2CppObject* tf = GetTransformOf(api, go);
            int32_t cc = 0;
            if (tf && meta.mTfGetChildCount && InvokeVal(api, meta.mTfGetChildCount, tf, nullptr, cc)) {
                const int32_t lim = std::min(cc, 48);
                for (int32_t i = 0; i < lim; ++i) {
                    void* cargs[]{&i};
                    Il2CppObject* childTf = nullptr;
                    if (!seh::Invoke(api, meta.mTfGetChild, tf, cargs, &childTf) || !childTf) continue;
                    if (Il2CppObject* childGo = GetGameObjectOf(api, childTf)) {
                        collectFromGo(childGo, minPt, maxPt, any, singleObb, obbCorners);
                    }
                }
            }
        }
        if (!any) return false;
        if (singleObb) {
            outCorners = obbCorners;
            outCenter = {};
            for (const auto& c : obbCorners) outCenter = outCenter + c;
            outCenter = outCenter / 8.0;
        } else {
            Aabb ab{(minPt + maxPt) * 0.5, (maxPt - minPt) * 0.5};
            outCorners = ab.Corners();
            outCenter = ab.center;
        }
        return true;
    }

    // ---------- CreativeMode-style 3D Model Picking (ZERO script/method filtering!) ----------

    std::shared_ptr<PickSnapshot> PerformPick3D(const CabbirdIl2CppApiV2& api,
                                                const CameraProjection& cam,
                                                float mouseX, float mouseY,
                                                uint64_t revision,
                                                bool includeColliders = true,
                                                bool filterJunk = false,
                                                bool isHover = false,
                                                SnapshotConsumer consumer = SnapshotConsumer::Ui,
                                                std::chrono::steady_clock::time_point callerDeadline = {}) {
        auto snap = std::make_shared<PickSnapshot>();
        snap->revision = revision;
        snap->isUiMode = false;
        snap->clickX = mouseX;
        snap->clickY = mouseY;

        Vec3 rayOrigin{}, rayDir{};
        if (!cam.ScreenToWorldRay(mouseX, mouseY, rayOrigin, rayDir)) {
            snap->status = "No active camera";
            snap->statusCode = InspectorErrorCode::NoActiveCamera;
            return snap;
        }

        struct RawHit {
            Il2CppObject* go{};
            std::string detail;
            double distance{1e9};
            double volume{1e9};
            bool startedInside{};
            bool hasBounds{};
            std::array<Vec3, 8> corners{};
        };
        std::unordered_map<uintptr_t, RawHit> byGo;

        auto recordHit = [&](Il2CppObject* go, const std::string& detail, double dist, double vol,
                             bool inside, bool hasB, const std::array<Vec3, 8>& corners) {
            if (!go || !IsAlive(api, go)) return;
            const uintptr_t key = reinterpret_cast<uintptr_t>(go);
            auto it = byGo.find(key);
            if (it == byGo.end()) {
                byGo.emplace(key, RawHit{go, detail, dist, vol, inside, hasB, corners});
            } else {
                auto& prev = it->second;
                const bool better = (!inside && prev.startedInside) ||
                                    (inside == prev.startedInside && dist + 0.05 < prev.distance);
                if (better) {
                    prev.detail = detail;
                    prev.distance = dist;
                    prev.volume = std::min(prev.volume, vol);
                    prev.startedInside = inside;
                    if (hasB) { prev.hasBounds = true; prev.corners = corners; }
                }
            }
        };

        // Pass 1: ALL active Renderers (MeshRenderer, SkinnedMeshRenderer, SpriteRenderer, etc.)
        // Intentionally ZERO filtering on scripts/methods/MonoBehaviours!
        // M1: Unified single-frame deadline established BEFORE expensive Unity queries and never reset.
        const auto pickDeadline = ComputeBoundedDeadline(
            callerDeadline, std::chrono::milliseconds(isHover ? 5 : 12));
        if (meta.clsRenderer && meta.mResourcesFindAll && meta.mRendererGetBounds) {
            if (std::chrono::steady_clock::now() >= pickDeadline) {
                snap->truncated = true;
            } else {
                Il2CppObject* rType = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(meta.clsRenderer));
                void* args[]{rType};
                Il2CppObject* arr = nullptr;
                if (rType && seh::Invoke(api, meta.mResourcesFindAll, nullptr, args, &arr) && arr) {
                    const uint32_t len = api.v1.il2cpp_array_length(arr);
                    for (uint32_t i = 0; i < len && i < 65536; ++i) {
                        if ((i & 31u) == 0u && std::chrono::steady_clock::now() >= pickDeadline) {
                            snap->truncated = true;
                            break;
                        }
                        Il2CppObject* r = nullptr;
                        if (!ArrayReadRef(api, arr, i, &r) || !r || !IsAlive(api, r)) continue;
                    uint8_t renEnabled = 1;
                    if (meta.mRendererGetEnabled) InvokeVal(api, meta.mRendererGetEnabled, r, nullptr, renEnabled);
                    if (!renEnabled) continue;

                    // Skip LODGroup-culled / frustum-culled renderers, forceRenderingOff, and ShadowsOnly proxies
                    if (meta.mRendererGetIsVisible) {
                        uint8_t isVis = 1;
                        if (InvokeVal(api, meta.mRendererGetIsVisible, r, nullptr, isVis) && !isVis) continue;
                    }
                    if (meta.mRendererGetForceRenderingOff) {
                        uint8_t forceOff = 0;
                        if (InvokeVal(api, meta.mRendererGetForceRenderingOff, r, nullptr, forceOff) && forceOff) continue;
                    }
                    if (meta.mRendererGetShadowCastingMode) {
                        int32_t shadowMode = 0; // 3 == ShadowCastingMode.ShadowsOnly
                        if (InvokeVal(api, meta.mRendererGetShadowCastingMode, r, nullptr, shadowMode) && shadowMode == 3) continue;
                    }

                    Il2CppObject* go = GetGameObjectOf(api, r);
                    if (!go) continue;
                    uint8_t active = 1;
                    if (meta.mGoGetActiveInHierarchy) InvokeVal(api, meta.mGoGetActiveInHierarchy, go, nullptr, active);
                    if (!active) continue;

                    UnityBounds wb{};
                    if (!InvokeVal(api, meta.mRendererGetBounds, r, nullptr, wb)) continue;
                    Aabb worldAabb{FromUnity(wb.center), FromUnity(wb.extents)};
                    if (!worldAabb.IsValid()) continue;

                    RayHit hit = IntersectRayAabb(rayOrigin, rayDir, worldAabb.center, worldAabb.extents, 2000.0);
                    if (!hit.hit) continue;

                    // Refine with local OBB for non-skinned renderers (SkinnedMeshRenderer.localBounds is rootBone-relative)
                    auto* rCls = seh::ObjectGetClass(api, r);
                    const char* rawRName = rCls ? api.il2cpp_class_get_name(rCls) : nullptr;
                    if (filterJunk && rawRName &&
                        (std::strcmp(rawRName, "ParticleSystemRenderer") == 0 ||
                         std::strcmp(rawRName, "TrailRenderer") == 0 ||
                         std::strcmp(rawRName, "LineRenderer") == 0 ||
                         std::strcmp(rawRName, "VFXRenderer") == 0)) {
                        continue;
                    }
                    const bool isSkinned = rCls && meta.clsSkinnedMeshRenderer &&
                                           api.v1.il2cpp_class_is_assignable_from(meta.clsSkinnedMeshRenderer, rCls);
                    std::array<Vec3, 8> boxCorners = worldAabb.Corners();
                    double boxVol = worldAabb.Volume();
                    Il2CppObject* tf = GetTransformOf(api, r);
                    if (!isSkinned && tf && meta.mRendererGetLocalBounds && meta.mTfGetWorldToLocal) {
                        UnityBounds lb{};
                        UnityMat4 w2lRaw{};
                        if (InvokeVal(api, meta.mRendererGetLocalBounds, r, nullptr, lb) &&
                            InvokeVal(api, meta.mTfGetWorldToLocal, tf, nullptr, w2lRaw)) {
                            Aabb localAabb{FromUnity(lb.center), FromUnity(lb.extents)};
                            Mat4 w2l = Mat4::FromUnityColumnMajor(w2lRaw.m);
                            if (localAabb.IsValid() && w2l.IsFinite()) {
                                RayHit obbHit = IntersectRayObb(rayOrigin, rayDir, w2l, localAabb.center, localAabb.extents, 2000.0);
                                if (!obbHit.hit) continue;
                                hit = obbHit;
                                UnityMat4 l2wRaw{};
                                if (meta.mTfGetLocalToWorld && InvokeVal(api, meta.mTfGetLocalToWorld, tf, nullptr, l2wRaw)) {
                                    Mat4 l2w = Mat4::FromUnityColumnMajor(l2wRaw.m);
                                    if (l2w.IsFinite()) {
                                        auto lc = localAabb.Corners();
                                        for (size_t k = 0; k < 8; ++k) boxCorners[k] = l2w.TransformPoint(lc[k]);
                                    }
                                }
                            }
                        }
                    }

                    std::string rTypeName = rCls ? api.il2cpp_class_get_name(rCls) : "Renderer";
                    recordHit(go, rTypeName, hit.tEnter, boxVol, hit.startedInside, true, boxCorners);
                }
                if (len > 65536u) snap->truncated = true;
            }
            }
        }

        // Pass 2: Physics.RaycastAll for exact collider hits (merges with renderer hits)
        if (includeColliders && meta.mPhysicsRaycastAll && meta.mRaycastHitGetCollider && meta.mRaycastHitGetDistance) {
            if (std::chrono::steady_clock::now() >= pickDeadline) {
                snap->truncated = true;
            } else {
            UnityRay ur{ToUnity(rayOrigin), ToUnity(rayDir)};
            float maxDist = 500.f;
            void* args[]{&ur, &maxDist};
            Il2CppObject* hitsArr = nullptr;
            if (seh::Invoke(api, meta.mPhysicsRaycastAll, nullptr, args, &hitsArr) && hitsArr && meta.clsRaycastHit) {
                const uint32_t len = api.v1.il2cpp_array_length(hitsArr);
                const size_t base = ArrayElemBase(api);
                uint32_t align = 0;
                const int32_t elemSize = api.il2cpp_class_value_size(meta.clsRaycastHit, &align);
                if (base > 0 && elemSize >= 24 && elemSize <= 256) {
                    std::vector<uint8_t> hitBuf(static_cast<size_t>(elemSize));
                    for (uint32_t i = 0; i < len && i < 128; ++i) {
                        if ((i & 15u) == 0u && std::chrono::steady_clock::now() >= pickDeadline) {
                            snap->truncated = true;
                            break;
                        }
                        const uintptr_t elemAddr = reinterpret_cast<uintptr_t>(hitsArr) + base +
                                                   static_cast<size_t>(i) * static_cast<size_t>(elemSize);
                        if (!seh::ReadRaw(elemAddr, hitBuf.data(), hitBuf.size())) continue;
                        Il2CppObject* col = nullptr;
                        float dist = 0.f;
                        if (!seh::Invoke(api, meta.mRaycastHitGetCollider, hitBuf.data(), nullptr, &col) || !col || !IsAlive(api, col))
                            continue;
                        if (filterJunk && meta.mColliderGetIsTrigger) {
                            uint8_t isTrig = 0;
                            if (InvokeVal(api, meta.mColliderGetIsTrigger, col, nullptr, isTrig) && isTrig) continue;
                        }
                        InvokeVal(api, meta.mRaycastHitGetDistance, hitBuf.data(), nullptr, dist);
                        Il2CppObject* go = GetGameObjectOf(api, col);
                        if (!go) continue;
                        std::array<Vec3, 8> corners{};
                        bool hasB = false;
                        double vol = 1.0;
                        if (meta.mColliderGetBounds) {
                            UnityBounds cb{};
                            if (InvokeVal(api, meta.mColliderGetBounds, col, nullptr, cb)) {
                                Aabb ab{FromUnity(cb.center), FromUnity(cb.extents)};
                                if (ab.IsValid()) { corners = ab.Corners(); hasB = true; vol = ab.Volume(); }
                            }
                        }
                        auto* cCls = seh::ObjectGetClass(api, col);
                        std::string cName = cCls ? api.il2cpp_class_get_name(cCls) : "Collider";
                        if (cCls && meta.clsMeshCollider && meta.mMeshColliderGetSharedMesh &&
                            api.v1.il2cpp_class_is_assignable_from(meta.clsMeshCollider, cCls)) {
                            Il2CppObject* mesh = nullptr;
                            if (seh::Invoke(api, meta.mMeshColliderGetSharedMesh, col, nullptr, &mesh) &&
                                mesh && IsAlive(api, mesh)) {
                                std::string meshName = UnityObjectName(api, mesh);
                                if (!meshName.empty()) {
                                    cName += " (" + meshName + ")";
                                }
                            }
                        }
                        recordHit(go, cName, static_cast<double>(dist), vol, false, hasB, corners);
                    }
                }
            }
            }
        }

        std::vector<RawHit> sorted;
        sorted.reserve(byGo.size());
        for (auto& [k, h] : byGo) sorted.push_back(std::move(h));
        auto distBucket = [](double d) -> int64_t {
            return std::isfinite(d)
                ? static_cast<int64_t>(std::floor(d * 4.0))
                : (std::numeric_limits<int64_t>::max)();
        };
        std::sort(sorted.begin(), sorted.end(), [&](const RawHit& a, const RawHit& b) {
            if (a.startedInside != b.startedInside) return !a.startedInside;
            if (!a.startedInside) {
                // Quantized 0.25m distance bucket guarantees strict weak ordering while preferring tighter bounds
                const int64_t ba = distBucket(a.distance);
                const int64_t bb = distBucket(b.distance);
                if (ba != bb) return ba < bb;
            }
            if (a.volume != b.volume) return a.volume < b.volume;
            if (a.distance != b.distance) return a.distance < b.distance;
            return reinterpret_cast<uintptr_t>(a.go) < reinterpret_cast<uintptr_t>(b.go);
        });

        const size_t cap = std::min<size_t>(sorted.size(), 32);
        snap->hits.reserve(cap);
        std::vector<uint64_t> newPickIds;
        newPickIds.reserve(cap);
        for (size_t i = 0; i < cap; ++i) {
            const auto& h = sorted[i];
            PickCandidate cand{};
            cand.objId = TrackObject(api, h.go, false);
            if (cand.objId) {
                PinSnapshotRef(cand.objId);
                newPickIds.push_back(cand.objId);
            }
            cand.name = UnityObjectName(api, h.go);
            if (cand.name.empty()) cand.name = "<Unnamed>";
            cand.detail = h.detail;
            cand.distance = h.distance;
            cand.active = true;
            cand.isUi = false;
            cand.hasBounds = h.hasBounds;
            cand.boundsCorners = h.corners;
            snap->hits.push_back(std::move(cand));
        }
        CommitSnapshotPins(
            api,
            isHover ? activeHoverPickIds : (consumer == SnapshotConsumer::Mcp ? activeMcpPickIds : activeUiPickIds),
            std::move(newPickIds));

        if (!snap->hits.empty()) {
            if (isHover || consumer == SnapshotConsumer::Mcp) {
                snap->selectedIndex = 0;
            } else {
                const float dx = mouseX - lastPickClick.x;
                const float dy = mouseY - lastPickClick.y;
                if (!lastPickUi && (dx * dx + dy * dy) <= 25.f) {
                    lastPickCycleIdx = (lastPickCycleIdx + 1) % static_cast<int>(snap->hits.size());
                } else {
                    lastPickCycleIdx = 0;
                }
                lastPickClick = {mouseX, mouseY};
                lastPickUi = false;
                snap->selectedIndex = lastPickCycleIdx;
            }
        }
        return snap;
    }

    // ---------- UGUI Picking ----------

    std::shared_ptr<PickSnapshot> PerformPickUI(const CabbirdIl2CppApiV2& api,
                                                const CameraProjection& cam,
                                                float mouseX, float mouseY,
                                                float vpW, float vpH,
                                                uint64_t revision,
                                                bool allVisible = false,
                                                std::string_view filter = {},
                                                size_t limit = 32,
                                                bool isHover = false,
                                                SnapshotConsumer consumer = SnapshotConsumer::Ui,
                                                std::chrono::steady_clock::time_point callerDeadline = {}) {
        auto snap = std::make_shared<PickSnapshot>();
        snap->revision = revision;
        snap->isUiMode = true;
        snap->clickX = mouseX;
        snap->clickY = mouseY;

        const bool canGetCorners = (meta.mRectTfGetWorldCorners && meta.clsVec3) ||
                                   (meta.mRectTfGetRect && meta.mTfGetLocalToWorld);
        const bool canUseRegistry = meta.clsGraphicRegistry && meta.fGraphicRegistryInstance &&
                                    meta.fGraphicRegistryGraphics && meta.clsIDictionary &&
                                    meta.mIDictGetEnumerator && meta.mIEnumMoveNext &&
                                    meta.mIDictEnumGetKey && meta.mIDictEnumGetValue;
        const bool canUseCanvasRegistry = meta.clsCanvas && meta.mResourcesFindAll && meta.mGraphicRegistryGetGraphics;
        const bool canUseFindAll = meta.clsGraphic && meta.mResourcesFindAll;
        if ((!canUseRegistry && !canUseCanvasRegistry && !canUseFindAll) || !canGetCorners) {
            snap->status = "UGUI metadata unavailable";
            snap->statusCode = InspectorErrorCode::UguiUnavailable;
            return snap;
        }

        // M1: Establish unified deadline BEFORE UGUI queries and never reset it.
        const auto uiDeadline = ComputeBoundedDeadline(
            callerDeadline, std::chrono::milliseconds(isHover ? 5 : 12));
        if (std::chrono::steady_clock::now() >= uiDeadline) {
            snap->truncated = true;
            return snap;
        }

        Il2CppObject* cornersArr = (meta.mRectTfGetWorldCorners && meta.clsVec3)
            ? api.il2cpp_array_new(meta.clsVec3, 4) : nullptr;
        const size_t arrBase = ArrayElemBase(api);

        const float refW = (vpW > 1.f) ? vpW : cam.viewportW;
        const float refH = (vpH > 1.f) ? vpH : cam.viewportH;
        float screenW = refW;
        float screenH = refH;
        if (meta.mScreenGetWidth && meta.mScreenGetHeight) {
            int32_t sw = 0, sh = 0;
            if (InvokeVal(api, meta.mScreenGetWidth, nullptr, nullptr, sw) &&
                InvokeVal(api, meta.mScreenGetHeight, nullptr, nullptr, sh) && sw > 1 && sh > 1) {
                screenW = static_cast<float>(sw);
                screenH = static_cast<float>(sh);
            }
        }

        struct CachedCam {
            CameraProjection proj{};
            UnityRect normRect{0.f, 0.f, 1.f, 1.f};
            float depth{0.f};
            bool valid{false};
        };
        std::unordered_map<uintptr_t, CachedCam> camCache;
        auto getCamInfo = [&](Il2CppObject* camObj) -> const CachedCam* {
            if (!camObj || !IsAlive(api, camObj)) return nullptr;
            const uintptr_t key = reinterpret_cast<uintptr_t>(camObj);
            if (auto it = camCache.find(key); it != camCache.end()) {
                return it->second.valid ? &it->second : nullptr;
            }
            CachedCam cc{};
            if (ReadCameraProjectionFrom(api, camObj, cc.proj, &cc.normRect, &cc.depth)) {
                cc.proj.viewportW = (refW > 1.f) ? refW : cc.proj.viewportW;
                cc.proj.viewportH = (refH > 1.f) ? refH : cc.proj.viewportH;
                cc.valid = true;
            }
            auto [it, _] = camCache.emplace(key, cc);
            return it->second.valid ? &it->second : nullptr;
        };

        struct CanvasInfo {
            bool visible{false};
            int32_t renderMode{0}; // 0=Overlay, 1=ScreenSpaceCamera, 2=WorldSpace
            int32_t sortOrder{0};
            float camDepth{0.f};
            bool useCamera{false};
            CameraProjection camProj{};
            UnityRect camRect{0.f, 0.f, 1.f, 1.f};
            float dispW{0.f};
            float dispH{0.f};
        };
        std::unordered_map<uintptr_t, CanvasInfo> canvasCache;
        auto getCanvasInfo = [&](Il2CppObject* canvas) -> const CanvasInfo* {
            if (!canvas || !IsAlive(api, canvas)) return nullptr;
            const uintptr_t key = reinterpret_cast<uintptr_t>(canvas);
            if (auto it = canvasCache.find(key); it != canvasCache.end()) return &it->second;

            CanvasInfo info{};
            uint8_t cEn = 1;
            if (meta.mBehaviourGetEnabled) InvokeVal(api, meta.mBehaviourGetEnabled, canvas, nullptr, cEn);
            Il2CppObject* cGo = GetGameObjectOf(api, canvas);
            uint8_t cAct = 1;
            if (cGo && meta.mGoGetActiveInHierarchy) InvokeVal(api, meta.mGoGetActiveInHierarchy, cGo, nullptr, cAct);

            Il2CppObject* rootCanvas = canvas;
            if (meta.mCanvasGetRootCanvas) {
                Il2CppObject* rc = nullptr;
                if (seh::Invoke(api, meta.mCanvasGetRootCanvas, canvas, nullptr, &rc) && rc && IsAlive(api, rc)) {
                    rootCanvas = rc;
                }
            }
            if (rootCanvas != canvas) {
                uint8_t rEn = 1;
                if (meta.mBehaviourGetEnabled) InvokeVal(api, meta.mBehaviourGetEnabled, rootCanvas, nullptr, rEn);
                Il2CppObject* rGo = GetGameObjectOf(api, rootCanvas);
                uint8_t rAct = 1;
                if (rGo && meta.mGoGetActiveInHierarchy) InvokeVal(api, meta.mGoGetActiveInHierarchy, rGo, nullptr, rAct);
                if (!rEn || !rAct) cEn = 0;
            }
            if (!cEn || !cAct) {
                auto [it, _] = canvasCache.emplace(key, info);
                return &it->second;
            }

            if (meta.mCanvasGetRenderMode) {
                InvokeVal(api, meta.mCanvasGetRenderMode, rootCanvas, nullptr, info.renderMode);
            }
            int32_t rootOrder = 0, selfOrder = 0;
            if (meta.mCanvasGetSortingOrder) {
                InvokeVal(api, meta.mCanvasGetSortingOrder, rootCanvas, nullptr, rootOrder);
                if (rootCanvas != canvas) InvokeVal(api, meta.mCanvasGetSortingOrder, canvas, nullptr, selfOrder);
                else selfOrder = rootOrder;
            }
            uint8_t overrideSort = 0;
            if (rootCanvas != canvas && meta.mCanvasGetOverrideSorting) {
                InvokeVal(api, meta.mCanvasGetOverrideSorting, canvas, nullptr, overrideSort);
            }
            info.sortOrder = (rootCanvas != canvas && !overrideSort) ? rootOrder : selfOrder;

            Il2CppObject* worldCam = nullptr;
            if (meta.mCanvasGetWorldCamera) {
                seh::Invoke(api, meta.mCanvasGetWorldCamera, canvas, nullptr, &worldCam);
                if ((!worldCam || !IsAlive(api, worldCam)) && rootCanvas != canvas) {
                    worldCam = nullptr;
                    seh::Invoke(api, meta.mCanvasGetWorldCamera, rootCanvas, nullptr, &worldCam);
                }
                if (worldCam && !IsAlive(api, worldCam)) worldCam = nullptr;
            }

            if (info.renderMode == 0 || (info.renderMode == 1 && !worldCam)) {
                // ScreenSpaceOverlay (or ScreenSpaceCamera with null worldCamera, which Unity renders as Overlay)
                info.useCamera = false;
                info.camDepth = 1e6f; // Overlays render above all cameras
                info.dispW = screenW;
                info.dispH = screenH;
                if (meta.mCanvasGetRenderingDisplaySize) {
                    UnityVec2 ds{};
                    if (InvokeVal(api, meta.mCanvasGetRenderingDisplaySize, rootCanvas, nullptr, ds) &&
                        ds.x > 1.f && ds.y > 1.f && std::isfinite(ds.x) && std::isfinite(ds.y)) {
                        info.dispW = ds.x;
                        info.dispH = ds.y;
                    }
                } else if (meta.mCanvasGetPixelRect) {
                    UnityRect pr{};
                    if (InvokeVal(api, meta.mCanvasGetPixelRect, rootCanvas, nullptr, pr) &&
                        pr.w > 1.f && pr.h > 1.f && std::isfinite(pr.w) && std::isfinite(pr.h)) {
                        info.dispW = pr.w;
                        info.dispH = pr.h;
                    }
                }
                info.visible = (info.dispW > 1.f && info.dispH > 1.f);
            } else if (info.renderMode == 1) {
                // ScreenSpaceCamera: project using the Canvas's dedicated UI Camera!
                if (const CachedCam* cc = getCamInfo(worldCam)) {
                    info.useCamera = true;
                    info.camProj = cc->proj;
                    info.camRect = cc->normRect;
                    info.camDepth = cc->depth;
                    info.visible = true;
                } else if (cam.valid) {
                    info.useCamera = true;
                    info.camProj = cam;
                    info.camProj.viewportW = (refW > 1.f) ? refW : cam.viewportW;
                    info.camProj.viewportH = (refH > 1.f) ? refH : cam.viewportH;
                    info.visible = true;
                }
            } else {
                // WorldSpace: project using worldCamera if set, otherwise main 3D camera
                if (const CachedCam* cc = getCamInfo(worldCam)) {
                    info.useCamera = true;
                    info.camProj = cc->proj;
                    info.camRect = cc->normRect;
                    info.camDepth = cc->depth;
                    info.visible = true;
                } else if (cam.valid) {
                    info.useCamera = true;
                    info.camProj = cam;
                    info.camProj.viewportW = (refW > 1.f) ? refW : cam.viewportW;
                    info.camProj.viewportH = (refH > 1.f) ? refH : cam.viewportH;
                    info.camDepth = -1e5f;
                    info.visible = true;
                }
            }

            auto [it, _] = canvasCache.emplace(key, info);
            return &it->second;
        };

        auto projectWithCamRect = [&](const CameraProjection& proj, const UnityRect& camRect,
                                      const Vec3& world, Vec2& outScreen) -> bool {
            if (!proj.valid || !(proj.viewportW > 1.f) || !(proj.viewportH > 1.f)) return false;
            const auto& vp = proj.viewProjection.m;
            const double x = static_cast<double>(vp[0]) * world.x + static_cast<double>(vp[1]) * world.y +
                             static_cast<double>(vp[2]) * world.z + static_cast<double>(vp[3]);
            const double y = static_cast<double>(vp[4]) * world.x + static_cast<double>(vp[5]) * world.y +
                             static_cast<double>(vp[6]) * world.z + static_cast<double>(vp[7]);
            const double w = static_cast<double>(vp[12]) * world.x + static_cast<double>(vp[13]) * world.y +
                             static_cast<double>(vp[14]) * world.z + static_cast<double>(vp[15]);
            if (!(w > 1e-6)) return false;
            const double u = (x / w) * 0.5 + 0.5;
            const double v = (y / w) * 0.5 + 0.5;
            const double fx = static_cast<double>(camRect.x) + u * static_cast<double>(camRect.w);
            const double fy = static_cast<double>(camRect.y) + v * static_cast<double>(camRect.h);
            const double sx = fx * static_cast<double>(proj.viewportW);
            const double sy = (1.0 - fy) * static_cast<double>(proj.viewportH);
            if (!std::isfinite(sx) || !std::isfinite(sy)) return false;
            outScreen = {static_cast<float>(sx), static_cast<float>(sy)};
            return true;
        };

        struct UiHit {
            Il2CppObject* go{};
            std::string detail;
            float camDepth{};
            int32_t sortOrder{};
            int32_t graphicDepth{};
            double area{1e12};
            std::array<Vec2, 4> corners{};
        };
        std::vector<UiHit> hits;
        std::unordered_set<uintptr_t> seen;

        uint32_t scannedTotal = 0;
        uint32_t activeGraphics = 0;
        uint32_t projectedOk = 0;

        auto processGraphic = [&](Il2CppObject* g, const CanvasInfo* knownCanvas) {
            if (!g || !IsAlive(api, g)) return;
            // H4: Always verify element has UnityEngine.UI.Graphic semantics before invoking Graphic/Behaviour methods.
            auto* gCls = seh::ObjectGetClass(api, g);
            if (!gCls) return;
            if (meta.clsGraphic && api.v1.il2cpp_class_is_assignable_from &&
                !api.v1.il2cpp_class_is_assignable_from(meta.clsGraphic, gCls)) {
                return;
            }
            uint8_t en = 1;
            if (meta.mBehaviourGetEnabled) InvokeVal(api, meta.mBehaviourGetEnabled, g, nullptr, en);
            if (!en) return;

            Il2CppObject* go = GetGameObjectOf(api, g);
            if (!go) return;
            if (!seen.insert(reinterpret_cast<uintptr_t>(go)).second) return;

            uint8_t active = 1;
            if (meta.mGoGetActiveInHierarchy) InvokeVal(api, meta.mGoGetActiveInHierarchy, go, nullptr, active);
            if (!active) return;

            // Skip UI elements hidden by CanvasGroup (alpha == 0) or clipped by RectMask2D
            if (meta.mGraphicGetCanvasRenderer) {
                Il2CppObject* cr = nullptr;
                if (seh::Invoke(api, meta.mGraphicGetCanvasRenderer, g, nullptr, &cr) && cr && IsAlive(api, cr)) {
                    if (meta.mCanvasRendererGetCull) {
                        uint8_t culled = 0;
                        if (InvokeVal(api, meta.mCanvasRendererGetCull, cr, nullptr, culled) && culled) return;
                    }
                    if (meta.mCanvasRendererGetInheritedAlpha) {
                        float inhAlpha = 1.f;
                        if (InvokeVal(api, meta.mCanvasRendererGetInheritedAlpha, cr, nullptr, inhAlpha) &&
                            std::isfinite(inhAlpha) && inhAlpha <= 0.001f) {
                            return;
                        }
                    }
                }
            }

            const CanvasInfo* cInfo = knownCanvas;
            if (!cInfo && meta.mGraphicGetCanvas) {
                Il2CppObject* canvas = nullptr;
                if (seh::Invoke(api, meta.mGraphicGetCanvas, g, nullptr, &canvas) && canvas && IsAlive(api, canvas)) {
                    cInfo = getCanvasInfo(canvas);
                }
            }
            if (!cInfo || !cInfo->visible) return;
            ++activeGraphics;

            Il2CppObject* rt = nullptr;
            if (meta.mGraphicGetRectTf) {
                seh::Invoke(api, meta.mGraphicGetRectTf, g, nullptr, &rt);
            }
            if (!rt || !IsAlive(api, rt)) rt = GetTransformOf(api, go);
            if (!rt || !IsAlive(api, rt)) return;

            UnityVec3 wc[4]{};
            bool gotCorners = false;
            if (cornersArr && arrBase && meta.mRectTfGetWorldCorners) {
                void* cArgs[]{cornersArr};
                Il2CppObject* dummy = nullptr;
                if (seh::Invoke(api, meta.mRectTfGetWorldCorners, rt, cArgs, &dummy) &&
                    seh::ReadRaw(reinterpret_cast<uintptr_t>(cornersArr) + arrBase, wc, sizeof(wc))) {
                    gotCorners = true;
                }
            }
            if (!gotCorners && meta.mRectTfGetRect && meta.mTfGetLocalToWorld) {
                UnityRect r{};
                UnityMat4 l2wRaw{};
                if (InvokeVal(api, meta.mRectTfGetRect, rt, nullptr, r) &&
                    InvokeVal(api, meta.mTfGetLocalToWorld, rt, nullptr, l2wRaw)) {
                    const Mat4 l2w = Mat4::FromUnityColumnMajor(l2wRaw.m);
                    if (l2w.IsFinite()) {
                        const Vec3 lc[4]{
                            {r.x, r.y, 0.0},
                            {r.x, r.y + r.h, 0.0},
                            {r.x + r.w, r.y + r.h, 0.0},
                            {r.x + r.w, r.y, 0.0}
                        };
                        for (int k = 0; k < 4; ++k) wc[k] = ToUnity(l2w.TransformPoint(lc[k]));
                        gotCorners = true;
                    }
                }
            }
            if (!gotCorners) return;

            std::array<Vec2, 4> sc{};
            bool ok = true;
            if (!cInfo->useCamera) {
                const float dstW = (refW > 1.f) ? refW : cInfo->dispW;
                const float dstH = (refH > 1.f) ? refH : cInfo->dispH;
                const float sxScale = (cInfo->dispW > 1.f) ? (dstW / cInfo->dispW) : 1.f;
                const float syScale = (cInfo->dispH > 1.f) ? (dstH / cInfo->dispH) : 1.f;
                for (int k = 0; k < 4; ++k) {
                    sc[static_cast<size_t>(k)] = {
                        wc[k].x * sxScale,
                        (cInfo->dispH - wc[k].y) * syScale
                    };
                }
            } else {
                for (int k = 0; k < 4; ++k) {
                    if (!projectWithCamRect(cInfo->camProj, cInfo->camRect, FromUnity(wc[k]), sc[static_cast<size_t>(k)])) {
                        ok = false;
                        break;
                    }
                }
            }
            if (!ok) return;
            ++projectedOk;

            float minX = sc[0].x, maxX = sc[0].x, minY = sc[0].y, maxY = sc[0].y;
            for (int k = 1; k < 4; ++k) {
                minX = std::min(minX, sc[static_cast<size_t>(k)].x);
                maxX = std::max(maxX, sc[static_cast<size_t>(k)].x);
                minY = std::min(minY, sc[static_cast<size_t>(k)].y);
                maxY = std::max(maxY, sc[static_cast<size_t>(k)].y);
            }
            const float w = maxX - minX, h = maxY - minY;
            if (w < 1.f || h < 1.f) return;
            if (allVisible) {
                if (refW > 1.f && refH > 1.f && (maxX < 0.f || maxY < 0.f || minX > refW || minY > refH)) return;
            } else {
                if (mouseX < minX || mouseX > maxX || mouseY < minY || mouseY > maxY) return;
            }

            int32_t gDepth = 0;
            if (meta.mGraphicGetDepth) InvokeVal(api, meta.mGraphicGetDepth, g, nullptr, gDepth);

            const std::string gTypeName = gCls ? api.il2cpp_class_get_name(gCls) : "Graphic";
            if (!filter.empty()) {
                const std::string goName = UnityObjectName(api, go);
                if (!ContainsCaseInsensitive(goName, filter) && !ContainsCaseInsensitive(gTypeName, filter)) return;
            }
            hits.push_back({go, gTypeName, cInfo->camDepth, cInfo->sortOrder, gDepth,
                            static_cast<double>(w) * static_cast<double>(h), sc});
        };

        enum class UiEnumStatus : uint8_t {
            Ok = 0,
            ReadFailed = 1,
            BudgetExceeded = 2,
            LimitReached = 3
        };

        auto iterateGraphicCollection = [&](Il2CppObject* colObj, const CanvasInfo* knownCanvas,
                                            uint32_t skipCount, uint32_t& outNextOffset,
                                            int32_t expectedGraphicCount, uintptr_t expectedGraphicAnchor,
                                            int32_t& outGraphicCount, uintptr_t& outGraphicAnchor) -> UiEnumStatus {
            outNextOffset = 0;
            outGraphicCount = -1;
            outGraphicAnchor = 0;
            if (!colObj) return UiEnumStatus::ReadFailed;
            if (snap->truncated) return UiEnumStatus::BudgetExceeded;
            auto* colCls = seh::ObjectGetClass(api, colObj);
            if (!colCls) return UiEnumStatus::ReadFailed;
            // Unwrap UnityEngine.UI.Collections.IndexedSet<Graphic>.m_List -> List<Graphic> (N-H2 validated)
            if (api.v1.il2cpp_class_get_field_from_name) {
                if (Il2CppField* fList = api.v1.il2cpp_class_get_field_from_name(colCls, "m_List")) {
                    if (ValidateFieldContract(api, fList, /*expectStatic=*/false, /*expectValueType=*/false)) {
                        Il2CppObject* innerList = nullptr;
                        if (!seh::FieldGetValue(api, colObj, fList, &innerList)) {
                            return UiEnumStatus::ReadFailed;
                        }
                        if (!innerList) {
                            return UiEnumStatus::Ok;
                        }
                        colObj = innerList;
                        colCls = seh::ObjectGetClass(api, colObj);
                        if (!colCls) return UiEnumStatus::ReadFailed;
                    }
                }
            }
            // Fast path: List<T> backing array (_items + _size) with strict N-H2/H4 Graphic element validation
            if (api.v1.il2cpp_class_get_field_from_name) {
                Il2CppField* fItems = api.v1.il2cpp_class_get_field_from_name(colCls, "_items");
                Il2CppField* fSize = api.v1.il2cpp_class_get_field_from_name(colCls, "_size");
                if (ValidateRefArrayField(api, fItems, meta.clsGraphic) &&
                    ValidateFieldContract(api, fSize, /*expectStatic=*/false, /*expectValueType=*/true,
                                          meta.clsInt32, static_cast<int32_t>(sizeof(int32_t)))) {
                    Il2CppObject* itemsArr = nullptr;
                    int32_t listSize = 0;
                    if (!seh::FieldGetValue(api, colObj, fItems, &itemsArr) ||
                        !seh::FieldGetValue(api, colObj, fSize, &listSize)) {
                        return UiEnumStatus::ReadFailed;
                    }
                    if (listSize == 0) return UiEnumStatus::Ok;
                    if (itemsArr && listSize > 0 && ValidateRefArrayObject(api, itemsArr, meta.clsGraphic)) {
                        const uint32_t capLen = api.v1.il2cpp_array_length(itemsArr);
                        const uint32_t count = std::min<uint32_t>(static_cast<uint32_t>(listSize), capLen);
                        outGraphicCount = static_cast<int32_t>(std::min<uint32_t>(count, 0x7fffffffu));
                        uint32_t effSkip = skipCount;
                        if (effSkip > 0) {
                            if (effSkip > count || (expectedGraphicCount >= 0 && outGraphicCount != expectedGraphicCount)) {
                                effSkip = 0;
                            } else if (expectedGraphicAnchor != 0) {
                                Il2CppObject* prevG = nullptr;
                                if (!ArrayReadRef(api, itemsArr, effSkip - 1u, &prevG) ||
                                    reinterpret_cast<uintptr_t>(prevG) != expectedGraphicAnchor) {
                                    effSkip = 0;
                                }
                            }
                        }
                        uintptr_t lastSeenPtr = 0;
                        uint32_t i = effSkip;
                        for (; i < count; ++i) {
                            if (scannedTotal >= 16384u) {
                                snap->truncated = true;
                                outNextOffset = i;
                                outGraphicAnchor = lastSeenPtr;
                                return UiEnumStatus::LimitReached;
                            }
                            if ((scannedTotal & 31u) == 0u && std::chrono::steady_clock::now() >= uiDeadline) {
                                snap->truncated = true;
                                outNextOffset = i;
                                outGraphicAnchor = lastSeenPtr;
                                return UiEnumStatus::BudgetExceeded;
                            }
                            ++scannedTotal;
                            Il2CppObject* g = nullptr;
                            if (ArrayReadRef(api, itemsArr, i, &g) && g) {
                                lastSeenPtr = reinterpret_cast<uintptr_t>(g);
                                processGraphic(g, knownCanvas);
                            }
                        }
                        return UiEnumStatus::Ok;
                    }
                }
            }
            // Fallback 1: non-generic IList
            if (meta.clsIList && meta.mICollectionGetCount && meta.mIListGetItem &&
                api.v1.il2cpp_class_is_assignable_from(meta.clsIList, colCls)) {
                int32_t count = 0;
                Il2CppObject* cb = nullptr;
                if (!seh::InvokeVirtual(api, meta.mICollectionGetCount, colObj, nullptr, &cb) ||
                    !cb || !seh::UnboxCopy(api, cb, &count, sizeof(count)) || count < 0) {
                    return UiEnumStatus::ReadFailed;
                }
                const uint32_t uCount = static_cast<uint32_t>(count);
                outGraphicCount = count;
                uint32_t effSkip = skipCount;
                if (effSkip > 0) {
                    if (effSkip > uCount || (expectedGraphicCount >= 0 && count != expectedGraphicCount)) {
                        effSkip = 0;
                    } else if (expectedGraphicAnchor != 0) {
                        int32_t prevIdx = static_cast<int32_t>(effSkip - 1u);
                        void* pArgs[]{&prevIdx};
                        Il2CppObject* prevG = nullptr;
                        if (!seh::InvokeVirtual(api, meta.mIListGetItem, colObj, pArgs, &prevG) ||
                            reinterpret_cast<uintptr_t>(prevG) != expectedGraphicAnchor) {
                            effSkip = 0;
                        }
                    }
                }
                uintptr_t lastSeenPtr = 0;
                uint32_t i = effSkip;
                for (; i < uCount; ++i) {
                    if (scannedTotal >= 16384u) {
                        snap->truncated = true;
                        outNextOffset = i;
                        outGraphicAnchor = lastSeenPtr;
                        return UiEnumStatus::LimitReached;
                    }
                    if ((scannedTotal & 31u) == 0u && std::chrono::steady_clock::now() >= uiDeadline) {
                        snap->truncated = true;
                        outNextOffset = i;
                        outGraphicAnchor = lastSeenPtr;
                        return UiEnumStatus::BudgetExceeded;
                    }
                    ++scannedTotal;
                    int32_t idx = static_cast<int32_t>(i);
                    void* iArgs[]{&idx};
                    Il2CppObject* g = nullptr;
                    if (!seh::InvokeVirtual(api, meta.mIListGetItem, colObj, iArgs, &g)) {
                        return UiEnumStatus::ReadFailed;
                    }
                    if (g) {
                        lastSeenPtr = reinterpret_cast<uintptr_t>(g);
                        processGraphic(g, knownCanvas);
                    }
                }
                return UiEnumStatus::Ok;
            }
            // Fallback 2: IEnumerable
            if (meta.clsIEnumerable && meta.mIEnumGetEnumerator && meta.mIEnumMoveNext && meta.mIEnumGetCurrent &&
                api.v1.il2cpp_class_is_assignable_from(meta.clsIEnumerable, colCls)) {
                Il2CppObject* en = nullptr;
                if (!seh::InvokeVirtual(api, meta.mIEnumGetEnumerator, colObj, nullptr, &en) || !en) {
                    return UiEnumStatus::ReadFailed;
                }
                uint32_t elemIdx = 0;
                uintptr_t lastSeenPtr = 0;
                for (;;) {
                    if (scannedTotal >= 16384u) {
                        snap->truncated = true;
                        outNextOffset = elemIdx;
                        outGraphicAnchor = lastSeenPtr;
                        return UiEnumStatus::LimitReached;
                    }
                    if ((elemIdx & 31u) == 0u && std::chrono::steady_clock::now() >= uiDeadline) {
                        snap->truncated = true;
                        outNextOffset = elemIdx;
                        outGraphicAnchor = lastSeenPtr;
                        return UiEnumStatus::BudgetExceeded;
                    }
                    uint8_t hasNext = 0;
                    Il2CppObject* mb = nullptr;
                    if (!seh::InvokeVirtual(api, meta.mIEnumMoveNext, en, nullptr, &mb) ||
                        !mb || !seh::UnboxCopy(api, mb, &hasNext, 1)) {
                        return UiEnumStatus::ReadFailed;
                    }
                    if (!hasNext) return UiEnumStatus::Ok;
                    if (elemIdx < skipCount) {
                        ++elemIdx;
                        continue;
                    }
                    ++elemIdx;
                    ++scannedTotal;
                    Il2CppObject* g = nullptr;
                    if (!seh::InvokeVirtual(api, meta.mIEnumGetCurrent, en, nullptr, &g)) {
                        return UiEnumStatus::ReadFailed;
                    }
                    if (g) {
                        lastSeenPtr = reinterpret_cast<uintptr_t>(g);
                        processGraphic(g, knownCanvas);
                    }
                }
            }
            return UiEnumStatus::ReadFailed;
        };

        // N-H3 / M2 / M3: Match consumer-scoped value-only resume cursor for repeated picks at the same spot,
        // invalidating when active scene or loaded scene count changes.
        int32_t curActiveSceneHandle = 0;
        int32_t curSceneCount = -1;
        if (meta.mSceneMgrGetActiveScene) {
            UnityScene sc{};
            if (InvokeVal(api, meta.mSceneMgrGetActiveScene, nullptr, nullptr, sc)) {
                curActiveSceneHandle = sc.handle;
            }
        }
        if (meta.mSceneMgrGetCount) {
            int32_t scCnt = -1;
            if (InvokeVal(api, meta.mSceneMgrGetCount, nullptr, nullptr, scCnt) && scCnt >= 0) {
                curSceneCount = scCnt;
            }
        }
        constexpr uint32_t kMaxUiCanvasesPerCall = 2048u;
        constexpr uint32_t kHardMaxUiCanvases = 8192u;
        bool hardLimitReached = false;

        auto& resume = isHover ? hoverPickResume : (consumer == SnapshotConsumer::Mcp ? mcpPickResume : uiPickResume);
        const auto pickNow = std::chrono::steady_clock::now();
        bool useResume = false;
        if (resume.active && (pickNow - resume.updatedAt) < std::chrono::seconds(5) &&
            resume.allVisible == allVisible && resume.filter == filter &&
            resume.activeSceneHandle == curActiveSceneHandle &&
            resume.sceneCount == curSceneCount) {
            if (allVisible) {
                useResume = true;
            } else {
                const float rdx = mouseX - resume.mouseX;
                const float rdy = mouseY - resume.mouseY;
                useResume = (rdx * rdx + rdy * rdy) <= 25.f;
            }
        }
        if (useResume) {
            if ((resume.tier == 1 && !canUseRegistry) ||
                (resume.tier == 2 && !canUseCanvasRegistry) ||
                (resume.tier == 3 && !canUseFindAll) ||
                resume.tier < 1 || resume.tier > 3) {
                resume = {};
                useResume = false;
            }
        } else {
            resume = {};
        }

        auto saveResume = [&](uint8_t tier, uint32_t canvasOff, uint32_t graphicOff, int32_t colCount,
                              uintptr_t headPtr = 0, uintptr_t resumePtr = 0,
                              uintptr_t graphicPtr = 0, int32_t graphicCount = -1) {
            resume.active = true;
            resume.allVisible = allVisible;
            resume.mouseX = mouseX;
            resume.mouseY = mouseY;
            resume.filter = std::string(filter);
            resume.tier = tier;
            resume.canvasOffset = canvasOff;
            resume.graphicOffset = graphicOff;
            resume.activeSceneHandle = curActiveSceneHandle;
            resume.sceneCount = curSceneCount;
            resume.collectionCount = colCount;
            resume.headAnchorPtr = headPtr;
            resume.resumeAnchorPtr = resumePtr;
            resume.graphicAnchorPtr = graphicPtr;
            resume.resumeGraphicCount = graphicCount;
            resume.updatedAt = std::chrono::steady_clock::now();
        };

        // Tier 1: Zero-FindObjectsOfTypeAll live UGUI registry (GraphicRegistry.s_Instance.m_Graphics)
        bool enumeratedOk = false;
        if (canUseRegistry && (!useResume || resume.tier == 1)) {
            if (ValidateFieldContract(api, meta.fGraphicRegistryInstance, /*expectStatic=*/true, /*expectValueType=*/false, meta.clsGraphicRegistry) &&
                ValidateFieldContract(api, meta.fGraphicRegistryGraphics, /*expectStatic=*/false, /*expectValueType=*/false, meta.clsIDictionary)) {
                Il2CppObject* regInst = nullptr;
                if (seh::FieldStaticGetValue(api, meta.fGraphicRegistryInstance, &regInst) && regInst) {
                    auto* regCls = seh::ObjectGetClass(api, regInst);
                    const bool regClsOk = !regCls || !api.v1.il2cpp_class_is_assignable_from ||
                                          api.v1.il2cpp_class_is_assignable_from(meta.clsGraphicRegistry, regCls);
                    Il2CppObject* dict = nullptr;
                    if (regClsOk && seh::FieldGetValue(api, regInst, meta.fGraphicRegistryGraphics, &dict) && dict) {
                        auto* dCls = seh::ObjectGetClass(api, dict);
                        if (dCls && api.v1.il2cpp_class_is_assignable_from(meta.clsIDictionary, dCls)) {
                            int32_t dictCount = -1;
                            if (meta.clsICollection && meta.mICollectionGetCount &&
                                api.v1.il2cpp_class_is_assignable_from(meta.clsICollection, dCls)) {
                                Il2CppObject* cntBox = nullptr;
                                if (seh::InvokeVirtual(api, meta.mICollectionGetCount, dict, nullptr, &cntBox) && cntBox) {
                                    int32_t dc = -1;
                                    if (seh::UnboxCopy(api, cntBox, &dc, sizeof(dc)) && dc >= 0) dictCount = dc;
                                }
                            }
                            if (useResume && resume.tier == 1 &&
                                resume.collectionCount >= 0 && dictCount >= 0 && dictCount != resume.collectionCount) {
                                resume = {};
                                useResume = false;
                            }
                            Il2CppObject* den = nullptr;
                            if (seh::InvokeVirtual(api, meta.mIDictGetEnumerator, dict, nullptr, &den) && den) {
                                bool tierFailed = false;
                                bool reachedEnd = false;
                                uint32_t startCanvas = (useResume && resume.tier == 1) ? resume.canvasOffset : 0u;
                                uint32_t curGraphicSkip = (useResume && resume.tier == 1) ? resume.graphicOffset : 0u;
                                int32_t expGCount = (useResume && resume.tier == 1) ? resume.resumeGraphicCount : -1;
                                uintptr_t expGAnchor = (useResume && resume.tier == 1) ? resume.graphicAnchorPtr : 0u;
                                const uintptr_t expHeadPtr = (useResume && resume.tier == 1) ? resume.headAnchorPtr : 0u;
                                const uintptr_t expResumePtr = (useResume && resume.tier == 1) ? resume.resumeAnchorPtr : 0u;
                                uintptr_t headPtr = 0;
                                uintptr_t lastCanvasPtr = 0;
                                uint32_t ci = 0;
                                uint32_t processedCanvases = 0;
                                for (; ci < kHardMaxUiCanvases && processedCanvases < kMaxUiCanvasesPerCall; ++ci) {
                                    if ((ci & 15u) == 0u && std::chrono::steady_clock::now() >= uiDeadline) {
                                        snap->truncated = true;
                                        saveResume(1, ci, curGraphicSkip, dictCount, headPtr, lastCanvasPtr);
                                        break;
                                    }
                                    uint8_t hasNext = 0;
                                    Il2CppObject* mb = nullptr;
                                    if (!seh::InvokeVirtual(api, meta.mIEnumMoveNext, den, nullptr, &mb) ||
                                        !mb || !seh::UnboxCopy(api, mb, &hasNext, 1)) {
                                        tierFailed = true;
                                        break;
                                    }
                                    if (!hasNext) {
                                        reachedEnd = true;
                                        break;
                                    }
                                    if (ci < startCanvas) {
                                        // M3: Verify head and pre-resume canvas identity to detect same-count UI panel replacement.
                                        if (ci == 0 && expHeadPtr != 0) {
                                            Il2CppObject* c0 = nullptr;
                                            if (seh::InvokeVirtual(api, meta.mIDictEnumGetKey, den, nullptr, &c0)) {
                                                headPtr = reinterpret_cast<uintptr_t>(c0);
                                                if (headPtr != expHeadPtr) {
                                                    startCanvas = 0;
                                                    curGraphicSkip = 0;
                                                    expGCount = -1;
                                                    expGAnchor = 0;
                                                    resume = {};
                                                    useResume = false;
                                                    // Fall through to process ci == 0 immediately.
                                                } else {
                                                    continue;
                                                }
                                            } else {
                                                tierFailed = true;
                                                break;
                                            }
                                        } else if (curGraphicSkip == 0 && ci + 1u == startCanvas && expResumePtr != 0) {
                                            Il2CppObject* cp = nullptr;
                                            if (seh::InvokeVirtual(api, meta.mIDictEnumGetKey, den, nullptr, &cp)) {
                                                lastCanvasPtr = reinterpret_cast<uintptr_t>(cp);
                                                if (lastCanvasPtr != expResumePtr) {
                                                    // Previous canvas identity changed — invalidate resume and restart cleanly.
                                                    resume = {};
                                                    useResume = false;
                                                    tierFailed = false;
                                                    if (!seh::InvokeVirtual(api, meta.mIDictGetEnumerator, dict, nullptr, &den) || !den) {
                                                        tierFailed = true;
                                                        break;
                                                    }
                                                    startCanvas = 0;
                                                    curGraphicSkip = 0;
                                                    expGCount = -1;
                                                    expGAnchor = 0;
                                                    headPtr = 0;
                                                    lastCanvasPtr = 0;
                                                    processedCanvases = 0;
                                                    ci = UINT32_MAX; // becomes 0 on ++ci
                                                    continue;
                                                }
                                            }
                                            continue;
                                        } else {
                                            continue;
                                        }
                                    }
                                    ++processedCanvases;
                                    Il2CppObject* canvas = nullptr;
                                    Il2CppObject* gSet = nullptr;
                                    if (!seh::InvokeVirtual(api, meta.mIDictEnumGetKey, den, nullptr, &canvas)) {
                                        tierFailed = true;
                                        break;
                                    }
                                    if (ci == 0) headPtr = reinterpret_cast<uintptr_t>(canvas);
                                    if (ci == startCanvas && curGraphicSkip > 0 && expResumePtr != 0 &&
                                        reinterpret_cast<uintptr_t>(canvas) != expResumePtr) {
                                        curGraphicSkip = 0;
                                        expGCount = -1;
                                        expGAnchor = 0;
                                    }
                                    if (!canvas) {
                                        curGraphicSkip = 0;
                                        expGCount = -1;
                                        expGAnchor = 0;
                                        continue;
                                    }
                                    // H4: Validate dictionary key actually has Canvas semantics before reading Canvas methods.
                                    auto* cCls = seh::ObjectGetClass(api, canvas);
                                    if (!cCls || (meta.clsCanvas && api.v1.il2cpp_class_is_assignable_from &&
                                                  !api.v1.il2cpp_class_is_assignable_from(meta.clsCanvas, cCls))) {
                                        tierFailed = true;
                                        break;
                                    }
                                    const uintptr_t curCanvasPtr = reinterpret_cast<uintptr_t>(canvas);
                                    lastCanvasPtr = curCanvasPtr;
                                    const CanvasInfo* cInfo = getCanvasInfo(canvas);
                                    if (!cInfo || !cInfo->visible) {
                                        curGraphicSkip = 0;
                                        expGCount = -1;
                                        expGAnchor = 0;
                                        continue;
                                    }
                                    if (!seh::InvokeVirtual(api, meta.mIDictEnumGetValue, den, nullptr, &gSet)) {
                                        tierFailed = true;
                                        break;
                                    }
                                    if (!gSet) {
                                        curGraphicSkip = 0;
                                        expGCount = -1;
                                        expGAnchor = 0;
                                        continue;
                                    }
                                    uint32_t nextOff = 0;
                                    int32_t outGCount = -1;
                                    uintptr_t outGAnchor = 0;
                                    const UiEnumStatus st = iterateGraphicCollection(
                                        gSet, cInfo, curGraphicSkip, nextOff, expGCount, expGAnchor, outGCount, outGAnchor);
                                    curGraphicSkip = 0;
                                    expGCount = -1;
                                    expGAnchor = 0;
                                    if (st == UiEnumStatus::ReadFailed) {
                                        tierFailed = true;
                                        break;
                                    }
                                    if (st == UiEnumStatus::BudgetExceeded || st == UiEnumStatus::LimitReached) {
                                        snap->truncated = true;
                                        saveResume(1, ci, nextOff, dictCount, headPtr, curCanvasPtr, outGAnchor, outGCount);
                                        break;
                                    }
                                }
                                if (!reachedEnd && !tierFailed && !snap->truncated) {
                                    snap->truncated = true;
                                    if (ci >= kHardMaxUiCanvases) {
                                        // M2: Hard ceiling reached — do not keep an unadvanceable resume cursor.
                                        hardLimitReached = true;
                                        resume = {};
                                    } else {
                                        saveResume(1, ci, 0u, dictCount, headPtr, lastCanvasPtr);
                                    }
                                }
                                if (!tierFailed) {
                                    enumeratedOk = true;
                                    if (!snap->truncated) resume = {};
                                } else {
                                    resume = {};
                                }
                            }
                        }
                    }
                }
            }
        }

        // N-H5: Re-check unified frame budget BEFORE escalating to Tier 2.
        if (!enumeratedOk && !snap->truncated && std::chrono::steady_clock::now() >= uiDeadline) {
            snap->truncated = true;
        }

        // Tier 2: Enumerate Canvases (~tens of objects) + GraphicRegistry.GetGraphicsForCanvas
        if (!enumeratedOk && canUseCanvasRegistry && !snap->truncated && (!useResume || resume.tier <= 2)) {
            Il2CppObject* cType = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(meta.clsCanvas));
            void* cArgs[]{cType};
            Il2CppObject* cArr = nullptr;
            if (cType && seh::Invoke(api, meta.mResourcesFindAll, nullptr, cArgs, &cArr) && cArr) {
                const uint32_t cLen = api.v1.il2cpp_array_length(cArr);
                const int32_t cLenSigned = static_cast<int32_t>(std::min<uint32_t>(cLen, 0x7fffffffu));
                uintptr_t headCanvasPtr = 0;
                if (cLen > 0) {
                    Il2CppObject* c0 = nullptr;
                    if (ArrayReadRef(api, cArr, 0, &c0)) headCanvasPtr = reinterpret_cast<uintptr_t>(c0);
                }
                if (useResume && resume.tier == 2) {
                    bool staleCursor = (resume.collectionCount >= 0 && cLenSigned != resume.collectionCount) ||
                                       (resume.headAnchorPtr != 0 && headCanvasPtr != resume.headAnchorPtr);
                    if (!staleCursor && resume.resumeAnchorPtr != 0) {
                        const uint32_t checkIdx = (resume.graphicOffset > 0)
                            ? resume.canvasOffset
                            : (resume.canvasOffset > 0 ? resume.canvasOffset - 1u : 0u);
                        Il2CppObject* cAnc = nullptr;
                        if (checkIdx >= cLen || !ArrayReadRef(api, cArr, checkIdx, &cAnc) ||
                            reinterpret_cast<uintptr_t>(cAnc) != resume.resumeAnchorPtr) {
                            staleCursor = true;
                        }
                    }
                    if (staleCursor) {
                        resume = {};
                        useResume = false;
                    }
                }
                const uint32_t startCanvas = (useResume && resume.tier == 2) ? resume.canvasOffset : 0u;
                uint32_t curGraphicSkip = (useResume && resume.tier == 2) ? resume.graphicOffset : 0u;
                int32_t expGCount = (useResume && resume.tier == 2) ? resume.resumeGraphicCount : -1;
                uintptr_t expGAnchor = (useResume && resume.tier == 2) ? resume.graphicAnchorPtr : 0u;
                uintptr_t lastCanvasPtr = 0;
                uint32_t visibleCanvases = 0;
                uint32_t canvasOk = 0;
                uint32_t canvasFailed = 0;
                uint32_t processedCanvases = 0;
                uint32_t i = std::min<uint32_t>(startCanvas, cLen);
                for (; i < cLen && i < kHardMaxUiCanvases && processedCanvases < kMaxUiCanvasesPerCall; ++i) {
                    if ((processedCanvases & 15u) == 0u && std::chrono::steady_clock::now() >= uiDeadline) {
                        snap->truncated = true;
                        saveResume(2, i, curGraphicSkip, cLenSigned, headCanvasPtr, lastCanvasPtr);
                        break;
                    }
                    ++processedCanvases;
                    Il2CppObject* canvas = nullptr;
                    if (!ArrayReadRef(api, cArr, i, &canvas) || !canvas || !IsAlive(api, canvas)) {
                        curGraphicSkip = 0;
                        expGCount = -1;
                        expGAnchor = 0;
                        continue;
                    }
                    auto* cCls = seh::ObjectGetClass(api, canvas);
                    if (!cCls || (meta.clsCanvas && api.v1.il2cpp_class_is_assignable_from &&
                                  !api.v1.il2cpp_class_is_assignable_from(meta.clsCanvas, cCls))) {
                        curGraphicSkip = 0;
                        expGCount = -1;
                        expGAnchor = 0;
                        continue;
                    }
                    const uintptr_t curCanvasPtr = reinterpret_cast<uintptr_t>(canvas);
                    lastCanvasPtr = curCanvasPtr;
                    const CanvasInfo* cInfo = getCanvasInfo(canvas);
                    if (!cInfo || !cInfo->visible) {
                        curGraphicSkip = 0;
                        expGCount = -1;
                        expGAnchor = 0;
                        continue;
                    }
                    ++visibleCanvases;
                    void* gArgs[]{canvas};
                    Il2CppObject* gList = nullptr;
                    if (!seh::Invoke(api, meta.mGraphicRegistryGetGraphics, nullptr, gArgs, &gList) || !gList) {
                        ++canvasFailed;
                        curGraphicSkip = 0;
                        expGCount = -1;
                        expGAnchor = 0;
                        continue;
                    }
                    uint32_t nextOff = 0;
                    int32_t outGCount = -1;
                    uintptr_t outGAnchor = 0;
                    const UiEnumStatus st = iterateGraphicCollection(
                        gList, cInfo, curGraphicSkip, nextOff, expGCount, expGAnchor, outGCount, outGAnchor);
                    curGraphicSkip = 0;
                    expGCount = -1;
                    expGAnchor = 0;
                    if (st == UiEnumStatus::ReadFailed) {
                        ++canvasFailed;
                        continue;
                    }
                    ++canvasOk;
                    if (st == UiEnumStatus::BudgetExceeded || st == UiEnumStatus::LimitReached) {
                        snap->truncated = true;
                        saveResume(2, i, nextOff, cLenSigned, headCanvasPtr, curCanvasPtr, outGAnchor, outGCount);
                        break;
                    }
                }
                if (i < cLen && !snap->truncated) {
                    snap->truncated = true;
                    if (i >= kHardMaxUiCanvases) {
                        hardLimitReached = true;
                        resume = {};
                    } else {
                        saveResume(2, i, 0u, cLenSigned, headCanvasPtr, lastCanvasPtr);
                    }
                }
                if (visibleCanvases == 0 || canvasOk > 0 || snap->truncated) {
                    enumeratedOk = true;
                    if (canvasFailed > 0) snap->truncated = true;
                    if (!snap->truncated) resume = {};
                } else {
                    // N-H1: All visible canvases failed GetGraphicsForCanvas -> fall back to Tier 3.
                    resume = {};
                }
            }
        }

        // N-H5: Re-check unified frame budget BEFORE escalating to Tier 3.
        if (!enumeratedOk && !snap->truncated && std::chrono::steady_clock::now() >= uiDeadline) {
            snap->truncated = true;
        }

        // Tier 3: Legacy fallback for builds or test harnesses without GraphicRegistry
        bool tier3ZeroProgress = false;
        if (!enumeratedOk && canUseFindAll && !snap->truncated) {
            const auto t3PreNow = std::chrono::steady_clock::now();
            if ((isHover && t3PreNow < slowUiFallbackCooldownUntil) ||
                t3PreNow < slowTier3ZeroProgressUntil) {
                snap->truncated = true;
                tier3ZeroProgress = true;
                resume = {};
            } else {
                const auto t3Start = t3PreNow;
                Il2CppObject* gType = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(meta.clsGraphic));
                void* fArgs[]{gType};
                Il2CppObject* arr = nullptr;
                const bool findOk = gType && seh::Invoke(api, meta.mResourcesFindAll, nullptr, fArgs, &arr) && arr;
                const auto t3Now = std::chrono::steady_clock::now();
                if (isHover && (t3Now - t3Start) >= std::chrono::milliseconds(12)) {
                    slowUiFallbackCooldownUntil = t3Now + std::chrono::milliseconds(1000);
                }
                if (!findOk) {
                    snap->status = "Failed to enumerate UGUI Graphic objects";
                    snap->statusCode = InspectorErrorCode::UguiEnumFailed;
                    return snap;
                }
                enumeratedOk = true;
                const uint32_t len = api.v1.il2cpp_array_length(arr);
                const int32_t lenSigned = static_cast<int32_t>(std::min<uint32_t>(len, 0x7fffffffu));
                uintptr_t headGPtr = 0;
                if (len > 0) {
                    Il2CppObject* g0 = nullptr;
                    if (ArrayReadRef(api, arr, 0, &g0)) headGPtr = reinterpret_cast<uintptr_t>(g0);
                }
                if (useResume && resume.tier == 3) {
                    bool staleCursor = (resume.collectionCount >= 0 && lenSigned != resume.collectionCount) ||
                                       (resume.headAnchorPtr != 0 && headGPtr != resume.headAnchorPtr);
                    if (!staleCursor && resume.graphicOffset > 0 && resume.resumeAnchorPtr != 0) {
                        Il2CppObject* gPrev = nullptr;
                        if (resume.graphicOffset > len || !ArrayReadRef(api, arr, resume.graphicOffset - 1u, &gPrev) ||
                            reinterpret_cast<uintptr_t>(gPrev) != resume.resumeAnchorPtr) {
                            staleCursor = true;
                        }
                    }
                    if (staleCursor) {
                        resume = {};
                        useResume = false;
                    }
                }
                const uint32_t startG = (useResume && resume.tier == 3) ? resume.graphicOffset : 0u;
                uintptr_t lastGPtr = 0;
                uint32_t i = std::min<uint32_t>(startG, len);
                for (; i < len && scannedTotal < 16384u; ++i) {
                    if (((i - startG) & 31u) == 0u && std::chrono::steady_clock::now() >= uiDeadline) {
                        snap->truncated = true;
                        if (i > startG) {
                            saveResume(3, 0u, i, lenSigned, headGPtr, lastGPtr);
                        } else {
                            // M4: FindObjectsOfTypeAll itself consumed the entire frame budget -> zero progress.
                            // Do not save an unadvanceable offset 0; arm brief degraded cooldown instead.
                            tier3ZeroProgress = true;
                            resume = {};
                            slowTier3ZeroProgressUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
                        }
                        break;
                    }
                    ++scannedTotal;
                    Il2CppObject* g = nullptr;
                    if (ArrayReadRef(api, arr, i, &g) && g) {
                        lastGPtr = reinterpret_cast<uintptr_t>(g);
                        processGraphic(g, nullptr);
                    }
                }
                if (i < len && !snap->truncated) {
                    snap->truncated = true;
                    if (i > startG) {
                        saveResume(3, 0u, i, lenSigned, headGPtr, lastGPtr);
                    } else {
                        resume = {};
                    }
                }
                if (!snap->truncated) resume = {};
            }
        }

        auto depthKey = [](float d) -> int64_t {
            return std::isfinite(d) ? static_cast<int64_t>(std::llround(static_cast<double>(d) * 1000.0)) : 0;
        };
        std::sort(hits.begin(), hits.end(), [&](const UiHit& a, const UiHit& b) {
            const int64_t da = depthKey(a.camDepth);
            const int64_t db = depthKey(b.camDepth);
            if (da != db) return da > db;
            if (a.sortOrder != b.sortOrder) return a.sortOrder > b.sortOrder;
            if (a.graphicDepth != b.graphicDepth) return a.graphicDepth > b.graphicDepth;
            if (a.area != b.area) return a.area < b.area;
            return reinterpret_cast<uintptr_t>(a.go) < reinterpret_cast<uintptr_t>(b.go);
        });

        const size_t maxCap = std::clamp<size_t>(limit, 1, 256);
        const size_t cap = std::min<size_t>(hits.size(), maxCap);
        snap->hits.reserve(cap);
        std::vector<uint64_t> newPickIds;
        newPickIds.reserve(cap);
        for (size_t i = 0; i < cap; ++i) {
            PickCandidate cand{};
            cand.objId = TrackObject(api, hits[i].go, false);
            if (cand.objId) {
                PinSnapshotRef(cand.objId);
                newPickIds.push_back(cand.objId);
            }
            cand.name = UnityObjectName(api, hits[i].go);
            if (cand.name.empty()) cand.name = "<Unnamed UI>";
            cand.detail = hits[i].detail;
            cand.distance = static_cast<double>(hits[i].sortOrder);
            cand.active = true;
            cand.isUi = true;
            cand.uiCorners = hits[i].corners;
            snap->hits.push_back(std::move(cand));
        }
        CommitSnapshotPins(
            api,
            isHover ? activeHoverPickIds : (consumer == SnapshotConsumer::Mcp ? activeMcpPickIds : activeUiPickIds),
            std::move(newPickIds));

        snap->canContinue = snap->truncated && resume.active && !hardLimitReached && !tier3ZeroProgress;
        if (!isHover) {
            if (snap->truncated) {
                if (tier3ZeroProgress) {
                    snap->status = "UGUI fallback scan exceeded frame budget without progress";
                    snap->statusCode = InspectorErrorCode::UguiSlowFallback;
                } else if (hardLimitReached) {
                    snap->status = "UI scan reached hard canvas limit";
                    snap->statusCode = InspectorErrorCode::PickHardLimit;
                } else {
                    snap->status = "Partial UI scan truncated by frame budget or cap (scanned=" +
                                   std::to_string(scannedTotal) + ")";
                    snap->statusCode = InspectorErrorCode::PickTruncated;
                }
            } else if (snap->hits.empty()) {
                if (!enumeratedOk) {
                    snap->status = "Failed to enumerate UGUI Graphic objects";
                    snap->statusCode = InspectorErrorCode::UguiEnumFailed;
                } else {
                    snap->status = "No UI hits (total=" + std::to_string(scannedTotal) +
                                   ", active=" + std::to_string(activeGraphics) +
                                   ", canvases=" + std::to_string(canvasCache.size()) +
                                   ", proj=" + std::to_string(projectedOk) + ")";
                    snap->statusCode = InspectorErrorCode::NoPickHits;
                }
            }
        }

        if (!snap->hits.empty()) {
            if (isHover || allVisible || consumer == SnapshotConsumer::Mcp) {
                snap->selectedIndex = 0;
            } else {
                const float dx = mouseX - lastPickClick.x;
                const float dy = mouseY - lastPickClick.y;
                if (lastPickUi && (dx * dx + dy * dy) <= 25.f) {
                    lastPickCycleIdx = (lastPickCycleIdx + 1) % static_cast<int>(snap->hits.size());
                } else {
                    lastPickCycleIdx = 0;
                }
                lastPickClick = {mouseX, mouseY};
                lastPickUi = true;
                snap->selectedIndex = lastPickCycleIdx;
            }
        }
        return snap;
    }

    // ---------- Scene Hierarchy Browser (UnityExplorer-style) ----------

    bool TryResolveDontDestroyOnLoadRoots(const CabbirdIl2CppApiV2& api,
                                          const std::unordered_set<int32_t>& knownSceneHandles,
                                          Il2CppObject* hintGo,
                                          std::chrono::steady_clock::time_point deadline,
                                          Il2CppObject*& outRoots) {
        outRoots = nullptr;
        // N-H4: Scene.get_name is strictly required to prove DontDestroyOnLoad identity;
        // never accept or cache an unverified scene handle without confirming its name.
        if (!meta.mSceneGetRootGos || !meta.mSceneGetName) {
            cachedDdolScene = {};
            return false;
        }

        auto tryScene = [&](UnityScene sc) -> bool {
            if (sc.handle == 0 || knownSceneHandles.count(sc.handle) > 0) return false;
            Il2CppObject* nameObj = nullptr;
            if (!seh::Invoke(api, meta.mSceneGetName, &sc, nullptr, &nameObj) || !nameObj) return false;
            if (ReadString(api, nameObj) != "DontDestroyOnLoad") return false;
            Il2CppObject* roots = nullptr;
            if (!seh::Invoke(api, meta.mSceneGetRootGos, &sc, nullptr, &roots) || !roots) return false;
            cachedDdolScene = sc;
            outRoots = roots;
            return true;
        };

        // 1. Validate previously discovered DontDestroyOnLoad Scene handle (~0.05ms)
        if (cachedDdolScene.handle != 0) {
            if (tryScene(cachedDdolScene)) return true;
            cachedDdolScene = {};
        }

        if (!meta.mGoGetScene) return false;

        auto tryObject = [&](Il2CppObject* obj) -> bool {
            if (!obj || !IsAlive(api, obj)) return false;
            Il2CppObject* go = GetGameObjectOf(api, obj);
            if (!go) return false;
            UnityScene sc{};
            if (!InvokeVal(api, meta.mGoGetScene, go, nullptr, sc)) return false;
            return tryScene(sc);
        };

        // 2. Caller hint (e.g. Reveal / Highlight target)
        if (tryObject(hintGo)) return true;

        // 3. EventSystem.current (frequently persistent in DontDestroyOnLoad)
        if (meta.mEventSystemGetCurrent && std::chrono::steady_clock::now() < deadline) {
            Il2CppObject* es = nullptr;
            if (seh::Invoke(api, meta.mEventSystemGetCurrent, nullptr, nullptr, &es) && tryObject(es)) return true;
        }

        // 4. Live UGUI Canvases from GraphicRegistry.s_Instance.m_Graphics (zero FindObjectsOfTypeAll)
        if (meta.clsGraphicRegistry && meta.fGraphicRegistryInstance && meta.fGraphicRegistryGraphics &&
            meta.clsIDictionary && meta.mIDictGetEnumerator && meta.mIEnumMoveNext && meta.mIDictEnumGetKey &&
            ValidateFieldContract(api, meta.fGraphicRegistryInstance, /*expectStatic=*/true, /*expectValueType=*/false, meta.clsGraphicRegistry) &&
            ValidateFieldContract(api, meta.fGraphicRegistryGraphics, /*expectStatic=*/false, /*expectValueType=*/false, meta.clsIDictionary) &&
            std::chrono::steady_clock::now() < deadline) {
            Il2CppObject* regInst = nullptr;
            if (seh::FieldStaticGetValue(api, meta.fGraphicRegistryInstance, &regInst) && regInst) {
                auto* regCls = seh::ObjectGetClass(api, regInst);
                const bool regClsOk = !regCls || !api.v1.il2cpp_class_is_assignable_from ||
                                      api.v1.il2cpp_class_is_assignable_from(meta.clsGraphicRegistry, regCls);
                Il2CppObject* dict = nullptr;
                if (regClsOk && seh::FieldGetValue(api, regInst, meta.fGraphicRegistryGraphics, &dict) && dict) {
                    auto* dCls = seh::ObjectGetClass(api, dict);
                    if (dCls && api.v1.il2cpp_class_is_assignable_from(meta.clsIDictionary, dCls)) {
                        Il2CppObject* den = nullptr;
                        if (seh::InvokeVirtual(api, meta.mIDictGetEnumerator, dict, nullptr, &den) && den) {
                            for (uint32_t i = 0; i < 256u; ++i) {
                                if ((i & 15u) == 0u && std::chrono::steady_clock::now() >= deadline) break;
                                uint8_t hasNext = 0;
                                Il2CppObject* mb = nullptr;
                                if (!seh::InvokeVirtual(api, meta.mIEnumMoveNext, den, nullptr, &mb) ||
                                    !mb || !seh::UnboxCopy(api, mb, &hasNext, 1) || !hasNext) break;
                                Il2CppObject* canvas = nullptr;
                                if (seh::InvokeVirtual(api, meta.mIDictEnumGetKey, den, nullptr, &canvas) && tryObject(canvas)) {
                                    return true;
                                }
                            }
                        }
                    }
                }
            }
        }

        // 5. Camera.allCameras (typically 1-10 cameras, often includes persistent UI camera)
        if (meta.mCamGetAllCameras && std::chrono::steady_clock::now() < deadline) {
            Il2CppObject* cams = nullptr;
            if (seh::Invoke(api, meta.mCamGetAllCameras, nullptr, nullptr, &cams) && cams) {
                const uint32_t len = std::min<uint32_t>(api.v1.il2cpp_array_length(cams), 64u);
                for (uint32_t i = 0; i < len; ++i) {
                    Il2CppObject* cam = nullptr;
                    if (ArrayReadRef(api, cams, i, &cam) && tryObject(cam)) return true;
                }
            }
        }

        // 6. Existing tracked handles (bounded probe)
        if (std::chrono::steady_clock::now() < deadline) {
            uint32_t checked = 0;
            for (const auto& [id, th] : handles) {
                if (checked >= 128u) break;
                if ((checked & 31u) == 0u && std::chrono::steady_clock::now() >= deadline) break;
                ++checked;
                if (!th.handle) continue;
                Il2CppObject* obj = api.v1.il2cpp_gchandle_get_target(th.handle);
                if (tryObject(obj)) return true;
            }
        }

        // 7. Lightweight FindObjectsOfTypeAll(Canvas) probe (~tens to ~hundreds of objects)
        if (meta.clsCanvas && meta.mResourcesFindAll && std::chrono::steady_clock::now() < deadline) {
            Il2CppObject* cType = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(meta.clsCanvas));
            void* cArgs[]{cType};
            Il2CppObject* cArr = nullptr;
            if (cType && seh::Invoke(api, meta.mResourcesFindAll, nullptr, cArgs, &cArr) && cArr) {
                const uint32_t len = std::min<uint32_t>(api.v1.il2cpp_array_length(cArr), 1024u);
                for (uint32_t i = 0; i < len; ++i) {
                    if ((i & 31u) == 0u && std::chrono::steady_clock::now() >= deadline) break;
                    Il2CppObject* canvas = nullptr;
                    if (ArrayReadRef(api, cArr, i, &canvas) && tryObject(canvas)) return true;
                }
            }
        }

        return false;
    }

    std::shared_ptr<HierarchySnapshot> BuildHierarchy(const CabbirdIl2CppApiV2& api,
                                                      int32_t selectedScene,
                                                      std::string_view filter,
                                                      bool activeOnly,
                                                      const std::unordered_set<uint64_t>& expandedIds,
                                                      uint64_t revision,
                                                      uint64_t highlightObjId = 0,
                                                      bool revealSelected = false,
                                                      SnapshotConsumer consumer = SnapshotConsumer::Ui,
                                                      std::chrono::steady_clock::time_point callerDeadline = {}) {
        auto snap = std::make_shared<HierarchySnapshot>();
        snap->revision = revision;
        // M1: Unified single-frame deadline started BEFORE scene/root queries and never reset.
        const auto hierDeadline = ComputeBoundedDeadline(callerDeadline, std::chrono::milliseconds(12));

        std::unordered_set<int32_t> knownSceneHandles;
        std::vector<UnityScene> scenes;

        int32_t sceneCount = 0;
        if (meta.mSceneMgrGetCount && meta.mSceneMgrGetSceneAt) {
            InvokeVal(api, meta.mSceneMgrGetCount, nullptr, nullptr, sceneCount);
            sceneCount = std::clamp(sceneCount, 0, 64);
            for (int32_t i = 0; i < sceneCount; ++i) {
                UnityScene sc{};
                void* args[]{&i};
                if (!InvokeVal(api, meta.mSceneMgrGetSceneAt, nullptr, args, sc)) continue;
                knownSceneHandles.insert(sc.handle);
                scenes.push_back(sc);
                std::string sName = "Scene " + std::to_string(i);
                if (meta.mSceneGetName) {
                    Il2CppObject* nameObj = nullptr;
                    if (seh::Invoke(api, meta.mSceneGetName, &sc, nullptr, &nameObj) && nameObj) {
                        std::string n = ReadString(api, nameObj);
                        if (!n.empty()) sName = std::move(n);
                    }
                }
                int32_t rootCnt = 0;
                if (meta.mSceneGetRootGos) {
                    Il2CppObject* roots = nullptr;
                    if (seh::Invoke(api, meta.mSceneGetRootGos, &sc, nullptr, &roots) && roots) {
                        rootCnt = static_cast<int32_t>(api.v1.il2cpp_array_length(roots));
                    }
                }
                snap->scenes.push_back({i, std::move(sName), rootCnt});
            }
        }
        // Always include virtual DontDestroyOnLoad scene entry (reuse cached handle only when Scene.get_name verifies it)
        int32_t ddolRootCnt = -1;
        Il2CppObject* preloadedDdolRoots = nullptr;
        if (cachedDdolScene.handle != 0) {
            if (!meta.mSceneGetName || !meta.mSceneGetRootGos || knownSceneHandles.count(cachedDdolScene.handle) > 0) {
                cachedDdolScene = {};
            } else if (std::chrono::steady_clock::now() < hierDeadline) {
                Il2CppObject* nameObj = nullptr;
                const bool valid = seh::Invoke(api, meta.mSceneGetName, &cachedDdolScene, nullptr, &nameObj) &&
                                   nameObj && ReadString(api, nameObj) == "DontDestroyOnLoad";
                if (valid && seh::Invoke(api, meta.mSceneGetRootGos, &cachedDdolScene, nullptr, &preloadedDdolRoots) &&
                    preloadedDdolRoots) {
                    ddolRootCnt = static_cast<int32_t>(api.v1.il2cpp_array_length(preloadedDdolRoots));
                } else {
                    preloadedDdolRoots = nullptr;
                    cachedDdolScene = {};
                }
            }
        }
        snap->scenes.push_back({-1, "DontDestroyOnLoad", ddolRootCnt});

        std::unordered_set<uint64_t> effectiveExpanded = expandedIds;
        Il2CppObject* highlightGo = nullptr;
        Il2CppObject* revealRootGo = nullptr;
        std::unordered_map<Il2CppObject*, Il2CppObject*> focusChildOfParent;
        if (highlightObjId) {
            if (Il2CppObject* ho = ResolveObject(api, highlightObjId)) {
                highlightGo = GetGameObjectOf(api, ho);
                if (highlightGo) {
                    snap->highlightedObjId = TrackObject(api, highlightGo, false);
                }
            }
        }
        if (revealSelected && highlightGo) {
            // Walk up Transform parents to collect all ancestors, branch map, root, and scene
            Il2CppObject* tf = GetTransformOf(api, highlightGo);
            Il2CppObject* curGo = highlightGo;
            Il2CppObject* rootGo = highlightGo;
            for (int hop = 0; hop < 64 && tf && IsAlive(api, tf); ++hop) {
                Il2CppObject* parentTf = nullptr;
                if (!meta.mTfGetParent || !seh::Invoke(api, meta.mTfGetParent, tf, nullptr, &parentTf) ||
                    !parentTf || !IsAlive(api, parentTf)) {
                    break;
                }
                Il2CppObject* parentGo = GetGameObjectOf(api, parentTf);
                if (parentGo) {
                    const uint64_t ancId = TrackObject(api, parentGo, false);
                    effectiveExpanded.insert(ancId);
                    snap->revealedExpandedIds.push_back(ancId);
                    focusChildOfParent[parentGo] = curGo;
                    curGo = parentGo;
                    rootGo = parentGo;
                }
                tf = parentTf;
            }
            revealRootGo = rootGo;

            // Switch to the scene containing rootGo (or DontDestroyOnLoad if not in SceneManager)
            selectedScene = -1;
            if (meta.mGoGetScene) {
                UnityScene rsc{};
                if (InvokeVal(api, meta.mGoGetScene, rootGo, nullptr, rsc)) {
                    for (size_t i = 0; i < scenes.size(); ++i) {
                        if (scenes[i].handle == rsc.handle) {
                            selectedScene = static_cast<int32_t>(i);
                            break;
                        }
                    }
                }
            }
        }

        if (selectedScene >= static_cast<int32_t>(scenes.size())) selectedScene = 0;
        if (scenes.empty()) selectedScene = -1;
        snap->activeSceneIndex = selectedScene;

        std::vector<Il2CppObject*> rootGos;
        bool budgetExceeded = false;
        if (selectedScene >= 0 && selectedScene < static_cast<int32_t>(scenes.size()) && meta.mSceneGetRootGos) {
            if (std::chrono::steady_clock::now() >= hierDeadline) {
                budgetExceeded = true;
            } else {
                UnityScene sc = scenes[static_cast<size_t>(selectedScene)];
                Il2CppObject* roots = nullptr;
                if (seh::Invoke(api, meta.mSceneGetRootGos, &sc, nullptr, &roots) && roots) {
                    const uint32_t len = api.v1.il2cpp_array_length(roots);
                    rootGos.reserve(std::min<uint32_t>(len, 4096));
                    for (uint32_t i = 0; i < len && i < 4096; ++i) {
                        if ((i & 63u) == 0u && std::chrono::steady_clock::now() >= hierDeadline) {
                            budgetExceeded = true;
                            break;
                        }
                        Il2CppObject* go = nullptr;
                        if (ArrayReadRef(api, roots, i, &go) && go && IsAlive(api, go)) rootGos.push_back(go);
                    }
                    if (len > 4096u) snap->truncated = true;
                }
            }
        } else if (selectedScene == -1) {
            if (!meta.mSceneGetName) {
                // N-H4: Without Scene.get_name we cannot distinguish DontDestroyOnLoad from ordinary/hidden scenes.
                snap->ddolUnverified = true;
            } else if (std::chrono::steady_clock::now() >= hierDeadline) {
                budgetExceeded = true;
            } else {
                Il2CppObject* ddolRoots = preloadedDdolRoots;
                if (!ddolRoots) {
                    Il2CppObject* hintGo = revealRootGo ? revealRootGo : highlightGo;
                    TryResolveDontDestroyOnLoadRoots(api, knownSceneHandles, hintGo, hierDeadline, ddolRoots);
                }
                if (ddolRoots) {
                    const uint32_t len = api.v1.il2cpp_array_length(ddolRoots);
                    if (!snap->scenes.empty() && snap->scenes.back().index == -1) {
                        snap->scenes.back().rootCount = static_cast<int32_t>(len);
                    }
                    rootGos.reserve(std::min<uint32_t>(len, 4096));
                    for (uint32_t i = 0; i < len && i < 4096; ++i) {
                        if ((i & 63u) == 0u && std::chrono::steady_clock::now() >= hierDeadline) {
                            budgetExceeded = true;
                            break;
                        }
                        Il2CppObject* go = nullptr;
                        if (ArrayReadRef(api, ddolRoots, i, &go) && go && IsAlive(api, go)) rootGos.push_back(go);
                    }
                    if (len > 4096u) snap->truncated = true;
                } else if (std::chrono::steady_clock::now() >= hierDeadline) {
                    budgetExceeded = true;
                } else if (meta.clsTransform && meta.mResourcesFindAll && meta.mTfGetParent &&
                           meta.mGoGetScene && meta.mSceneGetName) {
                    // Fallback when DontDestroyOnLoad Scene handle cannot be probed from lightweight objects.
                    // N-H4: Strictly require Scene.get_name() == "DontDestroyOnLoad" so ordinary scenes never leak.
                    Il2CppObject* tfType = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(meta.clsTransform));
                    void* args[]{tfType};
                    Il2CppObject* arr = nullptr;
                    if (tfType && seh::Invoke(api, meta.mResourcesFindAll, nullptr, args, &arr) && arr) {
                        std::unordered_map<int32_t, bool> sceneIsDdol;
                        const uint32_t len = api.v1.il2cpp_array_length(arr);
                        for (uint32_t i = 0; i < len && i < 65536; ++i) {
                            if ((i & 63u) == 0u && std::chrono::steady_clock::now() >= hierDeadline) {
                                budgetExceeded = true;
                                break;
                            }
                            Il2CppObject* tf = nullptr;
                            if (!ArrayReadRef(api, arr, i, &tf) || !tf || !IsAlive(api, tf)) continue;
                            Il2CppObject* parent = nullptr;
                            if (!seh::Invoke(api, meta.mTfGetParent, tf, nullptr, &parent) || parent != nullptr) continue;
                            Il2CppObject* go = GetGameObjectOf(api, tf);
                            if (!go) continue;
                            UnityScene sc{};
                            if (!InvokeVal(api, meta.mGoGetScene, go, nullptr, sc)) continue;
                            if (sc.handle == 0 || knownSceneHandles.count(sc.handle) > 0) continue;
                            bool isDdol = false;
                            if (auto sit = sceneIsDdol.find(sc.handle); sit != sceneIsDdol.end()) {
                                isDdol = sit->second;
                            } else {
                                Il2CppObject* nameObj = nullptr;
                                isDdol = seh::Invoke(api, meta.mSceneGetName, &sc, nullptr, &nameObj) &&
                                         nameObj && ReadString(api, nameObj) == "DontDestroyOnLoad";
                                sceneIsDdol.emplace(sc.handle, isDdol);
                            }
                            if (!isDdol) continue;
                            if (cachedDdolScene.handle == 0) cachedDdolScene = sc;
                            rootGos.push_back(go);
                        }
                        if (len > 65536u) snap->truncated = true;
                    }
                }
            }
        }

        // When revealing/pinned: promote the target's root branch to the top so it is visible immediately
        if (revealRootGo) {
            auto it = std::find(rootGos.begin(), rootGos.end(), revealRootGo);
            if (it != rootGos.end()) {
                std::rotate(rootGos.begin(), it, it + 1);
            } else {
                rootGos.insert(rootGos.begin(), revealRootGo);
            }
        }

        const bool hasFilter = !filter.empty();
        constexpr size_t kMaxHierarchyNodes = 4096;
        constexpr size_t kMaxHierarchyVisited = 16384;
        constexpr int32_t kMaxHierarchyDepth = 64;
        size_t visitedNodes = 0;
        std::vector<uint64_t> newHierIds;
        newHierIds.reserve(std::min<size_t>(rootGos.size(), kMaxHierarchyNodes));

        auto emitSubtree = [&](auto&& self, Il2CppObject* go, int32_t walkDepth) -> void {
            if (!go || budgetExceeded || snap->nodes.size() >= kMaxHierarchyNodes ||
                walkDepth > kMaxHierarchyDepth || visitedNodes >= kMaxHierarchyVisited) {
                return;
            }
            if ((visitedNodes & 63u) == 0u && std::chrono::steady_clock::now() >= hierDeadline) {
                budgetExceeded = true;
                return;
            }
            ++visitedNodes;

            uint8_t actSelf = 1, actHier = 1;
            if (meta.mGoGetActiveSelf) InvokeVal(api, meta.mGoGetActiveSelf, go, nullptr, actSelf);
            if (meta.mGoGetActiveInHierarchy) InvokeVal(api, meta.mGoGetActiveInHierarchy, go, nullptr, actHier);
            if (activeOnly && !actHier && go != highlightGo && focusChildOfParent.count(go) == 0) return;

            std::string name = UnityObjectName(api, go);
            if (name.empty()) name = "<Unnamed>";
            Il2CppObject* tf = GetTransformOf(api, go);
            int32_t childCount = 0;
            if (tf && meta.mTfGetChildCount) InvokeVal(api, meta.mTfGetChildCount, tf, nullptr, childCount);

            const bool matches = !hasFilter || ContainsCaseInsensitive(name, filter);
            uint64_t objId = 0;
            bool isExpanded = false;
            if (matches) {
                objId = TrackObject(api, go, false);
                if (objId) {
                    PinSnapshotRef(objId);
                    newHierIds.push_back(objId);
                }
                isExpanded = effectiveExpanded.count(objId) > 0;
                const bool isSel = (highlightGo != nullptr && go == highlightGo);
                const int32_t displayDepth = hasFilter ? 0 : walkDepth;
                snap->nodes.push_back({objId, std::move(name), actSelf != 0, actHier != 0, childCount, displayDepth, isExpanded, isSel});
            }

            const bool walkChildren = (hasFilter || isExpanded) && tf && childCount > 0 && meta.mTfGetChild &&
                                      walkDepth < kMaxHierarchyDepth;
            if (walkChildren) {
                const int32_t lim = std::min(childCount, 512);
                int32_t startIdx = 0;
                if (!hasFilter) {
                    auto fIt = focusChildOfParent.find(go);
                    if (fIt != focusChildOfParent.end() && childCount > 4) {
                        // Locate the focused branch child so we start 2 siblings before it (immediate scroll visibility!)
                        for (int32_t c = 0; c < childCount && c < 4096; ++c) {
                            if ((c & 63) == 0 && std::chrono::steady_clock::now() >= hierDeadline) {
                                budgetExceeded = true;
                                break;
                            }
                            void* cargs[]{&c};
                            Il2CppObject* cTf = nullptr;
                            if (!seh::Invoke(api, meta.mTfGetChild, tf, cargs, &cTf) || !cTf || !IsAlive(api, cTf)) continue;
                            if (GetGameObjectOf(api, cTf) == fIt->second) {
                                if (c > 2) startIdx = c - 2;
                                break;
                            }
                        }
                    }
                }
                const int32_t endIdx = std::min(childCount, startIdx + lim);
                for (int32_t c = startIdx; c < endIdx && !budgetExceeded && snap->nodes.size() < kMaxHierarchyNodes; ++c) {
                    void* cargs[]{&c};
                    Il2CppObject* cTf = nullptr;
                    if (!seh::Invoke(api, meta.mTfGetChild, tf, cargs, &cTf) || !cTf || !IsAlive(api, cTf)) continue;
                    if (Il2CppObject* cGo = GetGameObjectOf(api, cTf)) {
                        self(self, cGo, walkDepth + 1);
                    }
                }
            }
        };

        for (Il2CppObject* root : rootGos) {
            if (budgetExceeded || snap->nodes.size() >= kMaxHierarchyNodes) {
                snap->truncated = true;
                break;
            }
            emitSubtree(emitSubtree, root, 0);
        }
        if (budgetExceeded || visitedNodes >= kMaxHierarchyVisited) {
            snap->truncated = true;
        }
        CommitSnapshotPins(
            api,
            consumer == SnapshotConsumer::Mcp ? activeMcpHierarchyIds : activeUiHierarchyIds,
            std::move(newHierIds));
        return snap;
    }

    // ---------- UnityExplorer-style Object Search ----------

    std::shared_ptr<SearchSnapshot> SearchUnityObjects(const CabbirdIl2CppApiV2& api,
                                                       std::string_view typeQuery,
                                                       std::string_view nameQuery,
                                                       bool activeOnly,
                                                       size_t page,
                                                       uint64_t revision,
                                                       SnapshotConsumer consumer = SnapshotConsumer::Ui,
                                                       bool forceFresh = false,
                                                       std::chrono::steady_clock::time_point deadline = {}) {
        auto snap = std::make_shared<SearchSnapshot>();
        snap->revision = revision;
        snap->page = page;

        constexpr size_t kPageSize = 50;
        constexpr uint32_t kMaxSearchScanCap = 131072u;
        const size_t startIdx = page * kPageSize;
        const size_t desiredCount = startIdx + kPageSize;
        const auto now = std::chrono::steady_clock::now();
        const auto scanDeadline = ComputeBoundedDeadline(deadline, std::chrono::milliseconds(12));

        auto& cache = (consumer == SnapshotConsumer::Mcp) ? mcpSearchCache : uiSearchCache;
        auto& pinSlot = (consumer == SnapshotConsumer::Mcp) ? activeMcpSearchIds : activeUiSearchIds;

        // H4: Separate scan continuation from page index. Reuse cached scan state across ALL pages
        // (including returning to page 0 after scan completion) until the query changes or forceFresh is set.
        // UI pagination stays valid until the user triggers a fresh Search; MCP uses a 60s sliding TTL.
        const bool withinTtl = (consumer == SnapshotConsumer::Ui) ||
                               ((now - cache.builtAt) < std::chrono::seconds(60));
        const bool canResumeCache =
            !forceFresh &&
            cache.initialized &&
            cache.typeQuery == typeQuery &&
            cache.nameQuery == nameQuery &&
            cache.activeOnly == activeOnly &&
            withinTtl;

        auto scanMoreFromArray = [&](Il2CppObject* arr) {
            if (!arr || cache.scanComplete || cache.hitScanCap) return;
            const uint32_t len = std::min<uint32_t>(cache.rawTotal, api.v1.il2cpp_array_length(arr));
            const uint32_t startCursor = cache.scanCursor;
            uint32_t i = startCursor;
            for (; i < len && i < kMaxSearchScanCap; ++i) {
                if (((i - startCursor) & 63u) == 0u && std::chrono::steady_clock::now() >= scanDeadline) {
                    break;
                }
                Il2CppObject* obj = nullptr;
                if (!ArrayReadRef(api, arr, i, &obj) || !obj || !IsAlive(api, obj)) continue;
                bool isActive = true;
                Il2CppObject* go = GetGameObjectOf(api, obj);
                if (go && meta.mGoGetActiveInHierarchy) {
                    uint8_t a = 1;
                    InvokeVal(api, meta.mGoGetActiveInHierarchy, go, nullptr, a);
                    isActive = a != 0;
                }
                if (activeOnly && !isActive) continue;

                std::string name = UnityObjectName(api, obj);
                auto* objCls = seh::ObjectGetClass(api, obj);
                std::string clsName = objCls ? ClassFullName(api, objCls) : "";
                if (!nameQuery.empty() &&
                    !ContainsCaseInsensitive(name, nameQuery) &&
                    !ContainsCaseInsensitive(clsName, nameQuery)) {
                    continue;
                }
                const uint64_t id = TrackObject(api, obj, false);
                if (!id) continue;
                PinSnapshotRef(id);
                pinSlot.push_back(id);
                cache.matchedIds.push_back(id);
                if (cache.liveFilterComplete) {
                    cache.liveVerifiedIds.push_back(id);
                    cache.liveFilterCursor = cache.matchedIds.size();
                }
            }
            cache.scanCursor = i;
            // H4: Never report scanComplete=true when stopped by the hard scan cap before reaching len!
            cache.hitScanCap = (cache.scanCursor >= kMaxSearchScanCap && cache.scanCursor < len);
            cache.scanComplete = (cache.scanCursor >= len);
            cache.truncated = !cache.scanComplete;
            cache.builtAt = std::chrono::steady_clock::now();
            // N-M3: Release the FindObjectsOfTypeAll backing array pin immediately once scan finishes or hits cap.
            if (cache.scanComplete || cache.hitScanCap) {
                ReleaseSearchArrayPin(api, cache, pinSlot);
            }
        };

        bool didFreshScan = false;
        if (!canResumeCache) {
            Il2CppClass* targetCls = typeQuery.empty()
                ? meta.clsGameObject
                : ResolveClassByFullName(api, typeQuery, scanDeadline);
            if (!targetCls) {
                snap->errorCode = InspectorErrorCode::TypeNotFound;
                snap->error = "Type not found: " + std::string(typeQuery);
                return snap;
            }
            if (!meta.clsUnityObject || !api.v1.il2cpp_class_is_assignable_from(meta.clsUnityObject, targetCls)) {
                snap->errorCode = InspectorErrorCode::TypeNotUnityObject;
                snap->error = "Type must derive from UnityEngine.Object";
                return snap;
            }
            if (!meta.mResourcesFindAll) {
                snap->errorCode = InspectorErrorCode::FindObjectsUnavailable;
                snap->error = "Resources.FindObjectsOfTypeAll unavailable";
                return snap;
            }

            Il2CppObject* sysType = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(targetCls));
            void* args[]{sysType};
            Il2CppObject* arr = nullptr;
            if (!sysType || !seh::Invoke(api, meta.mResourcesFindAll, nullptr, args, &arr) || !arr) {
                snap->errorCode = InspectorErrorCode::FindObjectsFailed;
                snap->error = "FindObjectsOfTypeAll failed";
                return snap;
            }

            // Release previous search pin slot before starting the new scan
            CommitSnapshotPins(api, pinSlot, {});
            cache = {};
            cache.initialized = true;
            cache.typeQuery = std::string(typeQuery);
            cache.nameQuery = std::string(nameQuery);
            cache.activeOnly = activeOnly;
            cache.builtAt = now;
            cache.rawTotal = api.v1.il2cpp_array_length(arr);
            cache.scanCursor = 0;
            cache.scanComplete = (cache.rawTotal == 0);
            cache.hitScanCap = false;
            cache.truncated = false;
            cache.liveFilterCursor = 0;
            cache.liveVerifiedIds.clear();
            cache.liveFilterComplete = true;
            if (!cache.scanComplete) {
                cache.arrObjId = TrackObject(api, arr, false);
                if (cache.arrObjId) {
                    PinSnapshotRef(cache.arrObjId);
                    pinSlot.push_back(cache.arrObjId);
                }
                scanMoreFromArray(arr);
            }
            didFreshScan = true;
        } else {
            cache.builtAt = now;
            // H3 + M1: Start a fresh live-filter pass when the previous pass finished; resume when it paused on budget.
            if (cache.liveFilterComplete) {
                cache.liveFilterCursor = 0;
                cache.liveVerifiedIds.clear();
                cache.liveFilterComplete = cache.matchedIds.empty();
            }
        }

        // H3 + M1: Bounded incremental live filtering + dead-entry compaction.
        // Deadline is enforced unconditionally every 16 items (including step 0) regardless of page fullness.
        // Compact and unpin confirmed-dead IDs before returning even on budget timeout so pins never leak across pauses.
        auto advanceLiveFilter = [&]() {
            if (cache.liveFilterComplete) return;
            std::unordered_set<uint64_t> deadIds;
            auto compactDead = [&](size_t& cursor) {
                if (deadIds.empty()) return;
                std::vector<uint64_t> compacted;
                compacted.reserve(cache.matchedIds.size() > deadIds.size()
                    ? (cache.matchedIds.size() - deadIds.size()) : 0);
                size_t removedBeforeCursor = 0;
                for (size_t k = 0; k < cache.matchedIds.size(); ++k) {
                    const uint64_t cid = cache.matchedIds[k];
                    if (deadIds.count(cid) > 0) {
                        if (k < cursor) ++removedBeforeCursor;
                    } else {
                        compacted.push_back(cid);
                    }
                }
                cache.matchedIds = std::move(compacted);
                cursor = (cursor >= removedBeforeCursor) ? (cursor - removedBeforeCursor) : 0;
                std::vector<uint64_t> remainingPins;
                remainingPins.reserve(pinSlot.size());
                for (uint64_t pid : pinSlot) {
                    if (pid != cache.arrObjId && deadIds.count(pid) > 0) {
                        UnpinSnapshotRef(pid);
                    } else {
                        remainingPins.push_back(pid);
                    }
                }
                pinSlot = std::move(remainingPins);
                deadIds.clear();
                PruneTransientHandles(api);
            };
            const size_t n = cache.matchedIds.size();
            const size_t startF = std::min<size_t>(cache.liveFilterCursor, n);
            size_t i = startF;
            for (; i < n; ++i) {
                if (((i - startF) & 15u) == 0u && std::chrono::steady_clock::now() >= scanDeadline) {
                    compactDead(i);
                    cache.liveFilterCursor = i;
                    cache.liveFilterComplete = (i >= cache.matchedIds.size());
                    return;
                }
                const uint64_t id = cache.matchedIds[i];
                Il2CppObject* obj = ResolveObject(api, id);
                if (!obj) {
                    deadIds.insert(id);
                    continue;
                }
                bool isActive = true;
                Il2CppObject* go = GetGameObjectOf(api, obj);
                if (go && meta.mGoGetActiveInHierarchy) {
                    uint8_t a = 1;
                    InvokeVal(api, meta.mGoGetActiveInHierarchy, go, nullptr, a);
                    isActive = a != 0;
                }
                if (activeOnly && !isActive) continue;
                cache.liveVerifiedIds.push_back(id);
            }
            compactDead(i);
            cache.liveFilterCursor = cache.matchedIds.size();
            cache.liveFilterComplete = true;
        };

        if (!didFreshScan) {
            advanceLiveFilter();
        }
        // If live filtering finished and we still need more raw matches for desiredCount, advance the raw scan within budget.
        if (cache.liveFilterComplete && cache.liveVerifiedIds.size() < desiredCount &&
            !cache.scanComplete && !cache.hitScanCap && cache.arrObjId != 0 &&
            std::chrono::steady_clock::now() < scanDeadline) {
            if (Il2CppObject* arr = ResolveObject(api, cache.arrObjId)) {
                scanMoreFromArray(arr);
            } else {
                ReleaseSearchArrayPin(api, cache, pinSlot);
                cache.scanComplete = false;
                cache.hitScanCap = true;
                cache.truncated = true;
            }
        }

        // Materialize requested page slice strictly from live-verified effective IDs.
        snap->items.clear();
        const size_t effTotal = cache.liveVerifiedIds.size();
        const size_t endIdx = std::min<size_t>(effTotal, startIdx + kPageSize);
        for (size_t idx = startIdx; idx < endIdx; ++idx) {
            const uint64_t id = cache.liveVerifiedIds[idx];
            Il2CppObject* obj = ResolveObject(api, id);
            if (!obj) continue;
            bool isActive = true;
            Il2CppObject* go = GetGameObjectOf(api, obj);
            if (go && meta.mGoGetActiveInHierarchy) {
                uint8_t a = 1;
                InvokeVal(api, meta.mGoGetActiveInHierarchy, go, nullptr, a);
                isActive = a != 0;
            }
            if (activeOnly && !isActive) continue;
            std::string name = UnityObjectName(api, obj);
            auto* objCls = seh::ObjectGetClass(api, obj);
            SearchItem item{};
            item.objId = id;
            item.name = name.empty() ? "<Unnamed>" : std::move(name);
            item.typeName = objCls ? ClassFullName(api, objCls) : "";
            item.active = isActive;
            item.rawPtr = reinterpret_cast<uintptr_t>(obj);
            if (go && go != obj) item.extra = UnityObjectName(api, go);
            snap->items.push_back(std::move(item));
        }

        // M1: Report only verified effective matches as totalMatched; unify raw scan & live filter progress.
        snap->totalMatched = effTotal;
        snap->scannedCount = cache.scanCursor;
        snap->rawTotal = cache.rawTotal;
        snap->scanComplete = cache.scanComplete && cache.liveFilterComplete;
        snap->truncated = !cache.scanComplete || !cache.liveFilterComplete;
        snap->canContinueScan = (!cache.scanComplete && !cache.hitScanCap) || !cache.liveFilterComplete;
        const bool hasMoreCached = (startIdx + snap->items.size()) < effTotal;
        const bool pageFull = snap->items.size() >= kPageSize;
        snap->hasNextPage = hasMoreCached || (pageFull && snap->canContinueScan);
        snap->hasMore = snap->hasNextPage || snap->canContinueScan;
        return snap;
    }

    // ---------- IL2CPP Assemblies & Types Browser ----------

    // M3/M4: Incrementally populate the cached type catalog under a shared frame deadline so
    // querying/paging IL2CPP assemblies never stalls the Game thread synchronously.
    void AdvanceTypeCatalogUntil(const CabbirdIl2CppApiV2& api, std::chrono::steady_clock::time_point deadline) {
        if (typeCatalog.complete) return;
        auto* domain = api.v1.il2cpp_domain_get();
        if (!domain) return;
        size_t asmCount = 0;
        const auto** asms = api.v1.il2cpp_domain_get_assemblies(domain, &asmCount);
        if (!asms || asmCount > 4096) return;

        size_t stepped = 0;
        while (typeCatalog.asmCursor < asmCount) {
            auto* img = api.v1.il2cpp_assembly_get_image(asms[typeCatalog.asmCursor]);
            if (!img) {
                ++typeCatalog.asmCursor;
                typeCatalog.classCursor = 0;
                continue;
            }
            const char* imgNameC = api.v1.il2cpp_image_get_name(img);
            const std::string imgName = imgNameC ? std::string(imgNameC) : std::string{};
            const size_t cc = api.il2cpp_image_get_class_count(img);
            while (typeCatalog.classCursor < cc) {
                if ((stepped & 127u) == 0u && std::chrono::steady_clock::now() >= deadline) {
                    return;
                }
                auto* cls = api.il2cpp_image_get_class(img, typeCatalog.classCursor++);
                ++stepped;
                if (!cls) continue;
                std::string full = ClassFullName(api, cls);
                if (full.empty()) continue;
                typeCatalog.items.push_back({
                    reinterpret_cast<uintptr_t>(cls),
                    imgName,
                    std::move(full),
                    api.il2cpp_class_is_valuetype(cls),
                    api.il2cpp_class_is_enum(cls)
                });
            }
            ++typeCatalog.asmCursor;
            typeCatalog.classCursor = 0;
        }
        typeCatalog.complete = true;
    }

    void AdvanceTypeCatalog(const CabbirdIl2CppApiV2& api, std::chrono::milliseconds budget = std::chrono::milliseconds(8)) {
        AdvanceTypeCatalogUntil(api, std::chrono::steady_clock::now() + budget);
    }

    std::shared_ptr<TypesSnapshot> SearchIl2CppTypes(const CabbirdIl2CppApiV2& api,
                                                     std::string_view asmQuery,
                                                     std::string_view classQuery,
                                                     size_t page,
                                                     uint64_t revision,
                                                     std::chrono::steady_clock::time_point deadline = {}) {
        auto snap = std::make_shared<TypesSnapshot>();
        snap->revision = revision;
        snap->page = page;

        const auto frameDeadline = ComputeBoundedDeadline(deadline, std::chrono::milliseconds(10));
        const auto catalogDeadline = ComputeBoundedDeadline(frameDeadline, std::chrono::milliseconds(6));
        AdvanceTypeCatalogUntil(api, catalogDeadline);

        if (uiTypeFilterCache.asmQuery != asmQuery || uiTypeFilterCache.classQuery != classQuery) {
            uiTypeFilterCache = {};
            uiTypeFilterCache.asmQuery = std::string(asmQuery);
            uiTypeFilterCache.classQuery = std::string(classQuery);
        }

        // M1/M3: Unconditionally enforce frameDeadline during filtering (even with 0 matches)
        // and resume incrementally from uiTypeFilterCache.scannedCatalogCount on subsequent ticks.
        size_t i = uiTypeFilterCache.scannedCatalogCount;
        for (; i < typeCatalog.items.size(); ++i) {
            if ((i & 255u) == 0u && std::chrono::steady_clock::now() >= frameDeadline) {
                break;
            }
            const auto& item = typeCatalog.items[i];
            if (!asmQuery.empty() && !ContainsCaseInsensitive(item.assembly, asmQuery)) continue;
            if (!classQuery.empty() && !ContainsCaseInsensitive(item.fullName, classQuery)) continue;
            uiTypeFilterCache.matchedIndices.push_back(i);
        }
        uiTypeFilterCache.scannedCatalogCount = i;
        uiTypeFilterCache.complete =
            typeCatalog.complete && (uiTypeFilterCache.scannedCatalogCount >= typeCatalog.items.size());

        constexpr size_t kPageSize = 50;
        const size_t startIdx = page * kPageSize;
        const size_t total = uiTypeFilterCache.matchedIndices.size();
        for (size_t m = startIdx; m < total && snap->items.size() < kPageSize; ++m) {
            const size_t idx = uiTypeFilterCache.matchedIndices[m];
            if (idx < typeCatalog.items.size()) {
                snap->items.push_back(typeCatalog.items[idx]);
            }
        }
        snap->totalMatched = total;
        snap->truncated = !uiTypeFilterCache.complete;
        snap->canContinueScan = !uiTypeFilterCache.complete;
        const bool hasMoreCached = (startIdx + snap->items.size()) < total;
        const bool pageFull = snap->items.size() >= kPageSize;
        snap->hasNextPage = hasMoreCached || (pageFull && snap->canContinueScan);
        snap->hasMore = snap->hasNextPage || snap->canContinueScan;
        return snap;
    }

    // ---------- Blacklist, Enum & Reflection Metadata Caches ----------

    static bool IsBlacklistedMember(std::string_view declType, std::string_view memberName) {
        static constexpr std::string_view kBlacklist[] = {
            // Deprecated Unity Component shortcuts (throw / warn / crash in IL2CPP)
            "UnityEngine.MonoBehaviour.allowPrefabModeInPlayMode",
            "UnityEngine.MonoBehaviour.runInEditMode",
            "UnityEngine.Component.animation",
            "UnityEngine.Component.audio",
            "UnityEngine.Component.camera",
            "UnityEngine.Component.collider",
            "UnityEngine.Component.collider2D",
            "UnityEngine.Component.constantForce",
            "UnityEngine.Component.hingeJoint",
            "UnityEngine.Component.light",
            "UnityEngine.Component.networkView",
            "UnityEngine.Component.particleSystem",
            "UnityEngine.Component.renderer",
            "UnityEngine.Component.rigidbody",
            "UnityEngine.Component.rigidbody2D",
            "UnityEngine.Light.flare",
            // Known crash-prone IL2CPP reflection members (ported from UnityExplorer Il2CppHelper)
            "System.Type.DeclaringMethod",
            "System.RuntimeType.DeclaringMethod",
            "Unity.Jobs.LowLevel.Unsafe.JobsUtility.CreateJobReflectionData",
            "Unity.Profiling.ProfilerRecorder.CopyTo",
            "Unity.Profiling.ProfilerRecorder.StartNew",
            "UnityEngine.Analytics.Analytics.RegisterEvent",
            "UnityEngine.Analytics.Analytics.SendEvent",
            "UnityEngine.Animations.AnimationLayerMixerPlayable.Create",
            "UnityEngine.Animations.AnimationLayerMixerPlayable.CreateHandle",
            "UnityEngine.Animations.AnimationMixerPlayable.Create",
            "UnityEngine.Animations.AnimationMixerPlayable.CreateHandle",
            "UnityEngine.AssetBundle.RecompressAssetBundleAsync",
            "UnityEngine.Audio.AudioMixerPlayable.Create",
            "UnityEngine.BoxcastCommand.ScheduleBatch",
            "UnityEngine.Canvas.renderingDisplaySize",
            "UnityEngine.CapsulecastCommand.ScheduleBatch",
            "UnityEngine.Camera.CalculateProjectionMatrixFromPhysicalProperties",
            "UnityEngine.Collider2D.Cast",
            "UnityEngine.Collider2D.Raycast",
            "UnityEngine.ComputeBuffer.BeginBufferWrite",
            "UnityEngine.ComputeBuffer.EndBufferWrite",
            "UnityEngine.Cubemap.SetPixelDataImpl",
            "UnityEngine.Cubemap.SetPixelDataImplArray",
            "UnityEngine.CubemapArray.SetPixelDataImpl",
            "UnityEngine.CubemapArray.SetPixelDataImplArray",
            "UnityEngine.GUI.DoButtonGrid",
            "UnityEngine.GUI.Slider",
            "UnityEngine.GUI.Toolbar",
            "UnityEngine.Graphics.DrawMeshInstancedIndirect",
            "UnityEngine.Graphics.DrawMeshInstancedProcedural",
            "UnityEngine.Graphics.DrawProcedural",
            "UnityEngine.Graphics.DrawProceduralIndirect",
            "UnityEngine.Graphics.DrawProceduralIndirectNow",
            "UnityEngine.Graphics.DrawProceduralNow",
            "UnityEngine.LineRenderer.BakeMesh",
            "UnityEngine.Mesh.GetIndices",
            "UnityEngine.Mesh.GetTriangles",
            "UnityEngine.Mesh.SetIndices",
            "UnityEngine.Mesh.SetTriangles",
            "UnityEngine.Physics2D.BoxCast",
            "UnityEngine.Physics2D.CapsuleCast",
            "UnityEngine.Physics2D.CircleCast",
            "UnityEngine.PhysicsScene.BoxCast",
            "UnityEngine.PhysicsScene.CapsuleCast",
            "UnityEngine.PhysicsScene.OverlapBox",
            "UnityEngine.PhysicsScene.OverlapCapsule",
            "UnityEngine.PhysicsScene.SphereCast",
            "UnityEngine.PhysicsScene2D.BoxCast",
            "UnityEngine.PhysicsScene2D.CapsuleCast",
            "UnityEngine.PhysicsScene2D.CircleCast",
            "UnityEngine.PhysicsScene2D.GetRayIntersection",
            "UnityEngine.PhysicsScene2D.Linecast",
            "UnityEngine.PhysicsScene2D.OverlapArea",
            "UnityEngine.PhysicsScene2D.OverlapBox",
            "UnityEngine.PhysicsScene2D.OverlapCapsule",
            "UnityEngine.PhysicsScene2D.OverlapCircle",
            "UnityEngine.PhysicsScene2D.OverlapCollider",
            "UnityEngine.PhysicsScene2D.OverlapPoint",
            "UnityEngine.PhysicsScene2D.Raycast",
            "UnityEngine.Playables.Playable.Create",
            "UnityEngine.Profiling.CustomSampler.Create",
            "UnityEngine.RaycastCommand.ScheduleBatch",
            "UnityEngine.RenderTexture.GetTemporaryImpl",
            "UnityEngine.Rendering.AsyncGPUReadback.Request",
            "UnityEngine.Rendering.AttachmentDescriptor.ConfigureClear",
            "UnityEngine.Rendering.BatchRendererGroup.AddBatch",
            "UnityEngine.Rendering.CommandBuffer.DispatchRays",
            "UnityEngine.Rendering.CommandBuffer.DrawMeshInstancedProcedural",
            "UnityEngine.Rendering.CommandBuffer.ResolveAntiAliasedSurface",
            "UnityEngine.Rendering.ScriptableRenderContext.BeginRenderPass",
            "UnityEngine.Rendering.ScriptableRenderContext.BeginScopedRenderPass",
            "UnityEngine.Rendering.ScriptableRenderContext.BeginScopedSubPass",
            "UnityEngine.Rendering.ScriptableRenderContext.BeginSubPass",
            "UnityEngine.Rendering.ScriptableRenderContext.SetupCameraProperties",
            "UnityEngine.Rigidbody2D.Cast",
            "UnityEngine.SpherecastCommand.ScheduleBatch",
            "UnityEngine.Texture.GetPixelDataSize",
            "UnityEngine.Texture.GetPixelDataOffset",
            "UnityEngine.Texture2D.SetPixelDataImpl",
            "UnityEngine.Texture2D.SetPixelDataImplArray",
            "UnityEngine.Texture2DArray.SetPixelDataImpl",
            "UnityEngine.Texture2DArray.SetPixelDataImplArray",
            "UnityEngine.Texture3D.SetPixelDataImpl",
            "UnityEngine.Texture3D.SetPixelDataImplArray",
            "UnityEngine.TrailRenderer.BakeMesh",
            "UnityEngine.WWW.LoadFromCacheOrDownload",
            "UnityEngine.XR.InputDevice.SendHapticImpulse",
        };
        const size_t totalLen = declType.size() + 1 + memberName.size();
        for (std::string_view entry : kBlacklist) {
            if (entry.size() == totalLen &&
                entry[declType.size()] == '.' &&
                entry.substr(0, declType.size()) == declType &&
                entry.substr(declType.size() + 1) == memberName) {
                return true;
            }
        }
        return false;
    }

    const EnumInfo& GetEnumInfo(const CabbirdIl2CppApiV2& api, Il2CppClass* enumCls,
                                std::chrono::steady_clock::time_point deadline = {},
                                bool* outIncomplete = nullptr,
                                bool* outHitCap = nullptr) {
        if (!enumCls || !api.il2cpp_class_is_enum(enumCls)) return emptyEnumInfo;
        auto& entry = enumCache[enumCls];
        if (entry.complete) return entry.info;
        if (entry.hitCap) {
            if (outIncomplete) *outIncomplete = true;
            if (outHitCap) *outHitCap = true;
            return entry.info;
        }

        const bool hasDeadline = (deadline != std::chrono::steady_clock::time_point{});
        Il2CppObject* sysType = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(enumCls));
        if (entry.fieldCursor == 0 && sysType && meta.clsFlagsAttribute && meta.mAttrIsDefined) {
            Il2CppObject* flagsType = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(meta.clsFlagsAttribute));
            if (flagsType) {
                void* args[]{sysType, flagsType};
                uint8_t isF = 0;
                if (InvokeVal(api, meta.mAttrIsDefined, nullptr, args, isF)) entry.info.isFlags = (isF != 0);
            }
        }

        if (meta.mTypeGetFields && meta.mMemberGetName && meta.mFieldGetValue) {
            if (!sysType) {
                entry.failed = true;
                if (outIncomplete) *outIncomplete = true;
                return entry.info;
            }
            uint32_t flags = kBindingAllDeclared;
            void* fargs[]{&flags};
            Il2CppObject* fieldsArr = nullptr;
            if (!seh::InvokeVirtual(api, meta.mTypeGetFields, sysType, fargs, &fieldsArr) || !fieldsArr) {
                // M5: Reflection failure must not mark enum metadata complete.
                entry.failed = true;
                if (outIncomplete) *outIncomplete = true;
                return entry.info;
            }
            entry.failed = false;
            const uint32_t rawLen = api.v1.il2cpp_array_length(fieldsArr);
            const uint32_t fLen = std::min<uint32_t>(rawLen, 256u);
            uint32_t align = 0;
            const int32_t vsize = api.il2cpp_class_value_size(enumCls, &align);
            uint32_t i = entry.fieldCursor;
            for (; i < fLen; ++i) {
                if (hasDeadline && ((i - entry.fieldCursor) & 15u) == 0u &&
                    std::chrono::steady_clock::now() >= deadline) {
                    entry.fieldCursor = i;
                    if (outIncomplete) *outIncomplete = true;
                    return entry.info;
                }
                Il2CppObject* fi = nullptr;
                if (!ArrayReadRef(api, fieldsArr, i, &fi) || !fi) continue;
                Il2CppObject* nameObj = nullptr;
                if (!seh::InvokeVirtual(api, meta.mMemberGetName, fi, nullptr, &nameObj) || !nameObj) continue;
                std::string fname = ReadString(api, nameObj);
                if (fname.empty() || fname == "value__") continue;
                Il2CppField* nf = api.v1.il2cpp_class_get_field_from_name(enumCls, fname.c_str());
                if (!nf || (api.v1.il2cpp_field_get_flags(nf) & kFieldLiteral) == 0) continue;
                void* gargs[]{nullptr};
                Il2CppObject* boxed = nullptr;
                if (!seh::InvokeVirtual(api, meta.mFieldGetValue, fi, gargs, &boxed) || !boxed) continue;
                int64_t ev = 0;
                if (vsize == 1) { int8_t v{}; if (seh::UnboxCopy(api, boxed, &v, 1)) ev = v; }
                else if (vsize == 2) { int16_t v{}; if (seh::UnboxCopy(api, boxed, &v, 2)) ev = v; }
                else if (vsize == 4) { int32_t v{}; if (seh::UnboxCopy(api, boxed, &v, 4)) ev = v; }
                else if (vsize == 8) { seh::UnboxCopy(api, boxed, &ev, 8); }
                entry.info.options.push_back({std::move(fname), ev});
            }
            entry.fieldCursor = fLen;
            if (rawLen > 256u) {
                entry.hitCap = true;
                if (outIncomplete) *outIncomplete = true;
                if (outHitCap) *outHitCap = true;
                return entry.info;
            }
        }
        entry.complete = true;
        return entry.info;
    }

    static std::string BuildMethodLookupKey(std::string_view name, const std::vector<std::string>& paramTypes) {
        std::string key;
        key.reserve(name.size() + 2 + paramTypes.size() * 24);
        key.append(name);
        key.push_back('(');
        for (size_t i = 0; i < paramTypes.size(); ++i) {
            if (i > 0) key.push_back(',');
            // Strip trailing '&' so managed/native byref spelling aligns
            std::string_view pt = paramTypes[i];
            if (!pt.empty() && pt.back() == '&') pt.remove_suffix(1);
            key.append(pt);
        }
        key.push_back(')');
        return key;
    }

    const std::unordered_map<std::string, ReflectedMethodMeta>& GetClassMethodMeta(
        const CabbirdIl2CppApiV2& api, Il2CppClass* cls,
        std::chrono::steady_clock::time_point deadline = {},
        bool* outIncomplete = nullptr,
        bool* outHitCap = nullptr) {
        if (!cls) return emptyMethodMeta;
        auto& entry = methodMetaCache[cls];
        if (entry.complete) return entry.map;
        if (entry.hitCap && entry.methodsDone && entry.ctorsDone && !entry.failed) {
            if (outIncomplete) *outIncomplete = true;
            if (outHitCap) *outHitCap = true;
            return entry.map;
        }

        const bool hasDeadline = (deadline != std::chrono::steady_clock::time_point{});
        const std::string declName = ClassFullName(api, cls);
        Il2CppObject* sysType = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(cls));
        if (meta.mMethodGetParams && meta.mMemberGetName && (meta.mTypeGetMethods || meta.mTypeGetCtors)) {
            if (!sysType) {
                entry.failed = true;
                if (outIncomplete) *outIncomplete = true;
                return entry.map;
            }
            auto ingestArray = [&](Il2CppObject* arr, const char* forcedName, uint32_t& cursor, bool& doneFlag) -> bool {
                if (!arr) {
                    entry.failed = true;
                    if (outIncomplete) *outIncomplete = true;
                    return false;
                }
                const uint32_t rawLen = api.v1.il2cpp_array_length(arr);
                const uint32_t len = std::min<uint32_t>(rawLen, 512u);
                uint32_t i = cursor;
                for (; i < len; ++i) {
                    if (hasDeadline && ((i - cursor) & 7u) == 0u &&
                        std::chrono::steady_clock::now() >= deadline) {
                        cursor = i;
                        if (outIncomplete) *outIncomplete = true;
                        return false;
                    }
                    Il2CppObject* mb = nullptr;
                    if (!ArrayReadRef(api, arr, i, &mb) || !mb) continue;
                    std::string mname;
                    if (forcedName) {
                        mname = forcedName;
                    } else {
                        Il2CppObject* no = nullptr;
                        if (!seh::InvokeVirtual(api, meta.mMemberGetName, mb, nullptr, &no) || !no) continue;
                        mname = ReadString(api, no);
                    }
                    if (mname.empty()) continue;
                    // Skip blacklisted IL2CPP methods BEFORE calling GetParameters() to prevent IL2CPP metadata crashes/deadlocks
                    if (IsBlacklistedMember(declName, mname)) continue;
                    // Skip ordinary property/event accessors (keep indexers get_Item/set_Item)
                    if (mname != "get_Item" && mname != "set_Item" &&
                        (mname.rfind("get_", 0) == 0 || mname.rfind("set_", 0) == 0 ||
                         mname.rfind("add_", 0) == 0 || mname.rfind("remove_", 0) == 0)) {
                        continue;
                    }

                    ReflectedMethodMeta rm{};
                    if (meta.mMethodIsGenericDef) {
                        uint8_t isGen = 0;
                        Il2CppObject* gb = nullptr;
                        if (seh::InvokeVirtual(api, meta.mMethodIsGenericDef, mb, nullptr, &gb) && gb &&
                            seh::UnboxCopy(api, gb, &isGen, 1) && isGen != 0) {
                            rm.isGenericDef = true;
                            if (meta.mMethodGetGenericArgs) {
                                Il2CppObject* gArr = nullptr;
                                if (seh::InvokeVirtual(api, meta.mMethodGetGenericArgs, mb, nullptr, &gArr) && gArr) {
                                    const uint32_t glen = api.v1.il2cpp_array_length(gArr);
                                    for (uint32_t g = 0; g < glen && g < 8; ++g) {
                                        Il2CppObject* gt = nullptr;
                                        if (!ArrayReadRef(api, gArr, g, &gt) || !gt) continue;
                                        Il2CppObject* gno = nullptr;
                                        std::string gn = "T" + std::to_string(g);
                                        if (seh::InvokeVirtual(api, meta.mMemberGetName, gt, nullptr, &gno) && gno) {
                                            std::string s = ReadString(api, gno);
                                            if (!s.empty()) gn = std::move(s);
                                        }
                                        rm.genericParamNames.push_back(std::move(gn));
                                    }
                                }
                            }
                        }
                    }

                    Il2CppObject* paramsArr = nullptr;
                    std::vector<std::string> pTypes;
                    if (seh::InvokeVirtual(api, meta.mMethodGetParams, mb, nullptr, &paramsArr) && paramsArr) {
                        const uint32_t plen = api.v1.il2cpp_array_length(paramsArr);
                        rm.params.reserve(plen);
                        pTypes.reserve(plen);
                        for (uint32_t p = 0; p < plen && p < 16; ++p) {
                            Il2CppObject* pi = nullptr;
                            if (!ArrayReadRef(api, paramsArr, p, &pi) || !pi) continue;
                            MethodParamDesc pd{};
                            pd.name = "arg" + std::to_string(p);
                            if (meta.mParamGetName) {
                                Il2CppObject* pno = nullptr;
                                if (seh::InvokeVirtual(api, meta.mParamGetName, pi, nullptr, &pno) && pno) {
                                    std::string s = ReadString(api, pno);
                                    if (!s.empty()) pd.name = std::move(s);
                                }
                            }
                            if (meta.mParamGetType && meta.mTypeGetFullName) {
                                Il2CppObject* pto = nullptr;
                                if (seh::InvokeVirtual(api, meta.mParamGetType, pi, nullptr, &pto) && pto) {
                                    Il2CppObject* tno = nullptr;
                                    if (seh::InvokeVirtual(api, meta.mTypeGetFullName, pto, nullptr, &tno) && tno) {
                                        pd.typeName = ReadString(api, tno);
                                    }
                                }
                            }
                            if (meta.mParamGetIsOut) {
                                uint8_t io = 0;
                                Il2CppObject* ob = nullptr;
                                if (seh::InvokeVirtual(api, meta.mParamGetIsOut, pi, nullptr, &ob) && ob &&
                                    seh::UnboxCopy(api, ob, &io, 1)) {
                                    pd.isOut = (io != 0);
                                }
                            }
                            if (meta.mParamGetIsOptional) {
                                uint8_t opt = 0;
                                Il2CppObject* ob = nullptr;
                                if (seh::InvokeVirtual(api, meta.mParamGetIsOptional, pi, nullptr, &ob) && ob &&
                                    seh::UnboxCopy(api, ob, &opt, 1)) {
                                    pd.isOptional = (opt != 0);
                                }
                            }
                            if (pd.isOptional && meta.mParamGetHasDefault && meta.mParamGetDefaultValue) {
                                uint8_t hasDef = 0;
                                Il2CppObject* hb = nullptr;
                                if (seh::InvokeVirtual(api, meta.mParamGetHasDefault, pi, nullptr, &hb) && hb &&
                                    seh::UnboxCopy(api, hb, &hasDef, 1) && hasDef != 0) {
                                    Il2CppObject* defObj = nullptr;
                                    if (seh::InvokeVirtual(api, meta.mParamGetDefaultValue, pi, nullptr, &defObj)) {
                                        if (!defObj) {
                                            pd.defaultValue = "null";
                                        } else {
                                            auto* dCls = seh::ObjectGetClass(api, defObj);
                                            if (dCls == meta.clsString) {
                                                pd.defaultValue = ReadString(api, defObj);
                                            } else if (dCls && api.il2cpp_class_is_valuetype(dCls)) {
                                                uint32_t al = 0;
                                                const int32_t sz = api.il2cpp_class_value_size(dCls, &al);
                                                if (sz > 0 && sz <= kMaxValueTypeSize) {
                                                    std::vector<uint8_t> db(static_cast<size_t>(sz));
                                                    if (seh::UnboxCopy(api, defObj, db.data(), db.size())) {
                                                        MemberEntry tmp{};
                                                        DecodeValueIntoMember(api, dCls, db.data(), db.size(), false, nullptr, tmp);
                                                        pd.defaultValue = tmp.editText;
                                                    }
                                                }
                                            } else if (meta.mObjToString) {
                                                Il2CppObject* ds = nullptr;
                                                if (seh::InvokeVirtual(api, meta.mObjToString, defObj, nullptr, &ds) && ds) {
                                                    pd.defaultValue = ReadString(api, ds, 128);
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                            pTypes.push_back(pd.typeName);
                            rm.params.push_back(std::move(pd));
                        }
                    }
                    std::string key = BuildMethodLookupKey(mname, pTypes);
                    entry.map.try_emplace(std::move(key), std::move(rm));
                }
                cursor = len;
                doneFlag = true;
                if (rawLen > 512u) {
                    entry.hitCap = true;
                }
                return true;
            };

            entry.failed = false;
            if (!entry.methodsDone) {
                if (meta.mTypeGetMethods) {
                    if (hasDeadline && std::chrono::steady_clock::now() >= deadline) {
                        if (outIncomplete) *outIncomplete = true;
                        return entry.map;
                    }
                    uint32_t flags = kBindingAllDeclared;
                    void* margs[]{&flags};
                    Il2CppObject* arr = nullptr;
                    if (seh::InvokeVirtual(api, meta.mTypeGetMethods, sysType, margs, &arr) && arr) {
                        if (!ingestArray(arr, nullptr, entry.methodCursor, entry.methodsDone)) {
                            return entry.map;
                        }
                    } else {
                        // M5: Reflection failure must NOT be treated as complete metadata.
                        entry.failed = true;
                        if (outIncomplete) *outIncomplete = true;
                        return entry.map;
                    }
                } else {
                    entry.methodsDone = true;
                }
            }
            if (!entry.ctorsDone) {
                if (meta.mTypeGetCtors) {
                    if (hasDeadline && std::chrono::steady_clock::now() >= deadline) {
                        if (outIncomplete) *outIncomplete = true;
                        return entry.map;
                    }
                    uint32_t cflags = 2 | 4 | 16 | 32; // DeclaredOnly | Instance | Public | NonPublic
                    void* cargs[]{&cflags};
                    Il2CppObject* arr = nullptr;
                    if (seh::InvokeVirtual(api, meta.mTypeGetCtors, sysType, cargs, &arr) && arr) {
                        if (!ingestArray(arr, ".ctor", entry.ctorCursor, entry.ctorsDone)) {
                            return entry.map;
                        }
                    } else {
                        entry.failed = true;
                        if (outIncomplete) *outIncomplete = true;
                        return entry.map;
                    }
                } else {
                    entry.ctorsDone = true;
                }
            }
        }
        if (entry.hitCap || entry.failed) {
            if (outIncomplete) *outIncomplete = true;
            if (entry.hitCap && outHitCap) *outHitCap = true;
            return entry.map;
        }
        entry.complete = true;
        return entry.map;
    }

    bool IsClassAbstract(const CabbirdIl2CppApiV2& api, Il2CppClass* cls) const {
        if (!cls || !meta.mTypeGetIsAbstract) return false;
        Il2CppObject* sysType = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(cls));
        if (!sysType) return false;
        uint8_t abs = 0;
        Il2CppObject* ab = nullptr;
        if (seh::InvokeVirtual(api, meta.mTypeGetIsAbstract, sysType, nullptr, &ab) && ab &&
            seh::UnboxCopy(api, ab, &abs, 1)) {
            return abs != 0;
        }
        return false;
    }

    ValueKind ClassifyValueClass(const CabbirdIl2CppApiV2& api, Il2CppClass* cls) const {
        if (!cls) return ValueKind::Unknown;
        if (!api.il2cpp_class_is_valuetype(cls)) {
            return (cls == meta.clsString) ? ValueKind::String : ValueKind::ObjectRef;
        }
        if (api.il2cpp_class_is_enum(cls)) return ValueKind::Enum;
        if (cls == meta.clsBool) return ValueKind::Bool;
        if (cls == meta.clsSByte || cls == meta.clsInt16 || cls == meta.clsInt32 ||
            cls == meta.clsInt64 || cls == meta.clsLayerMask) return ValueKind::Int64;
        if (cls == meta.clsByte || cls == meta.clsUInt16 || cls == meta.clsUInt32 ||
            cls == meta.clsUInt64) return ValueKind::UInt64;
        if (cls == meta.clsSingle || cls == meta.clsDouble) return ValueKind::Double;
        if (cls == meta.clsChar) return ValueKind::String;
        if (cls == meta.clsDecimal) return ValueKind::Decimal;
        if (cls == meta.clsIntPtr || cls == meta.clsUIntPtr) return ValueKind::Pointer;
        if (cls == meta.clsVec2 || cls == meta.clsVec2Int) return ValueKind::Vec2;
        if (cls == meta.clsVec3 || cls == meta.clsVec3Int) return ValueKind::Vec3;
        if (cls == meta.clsVec4) return ValueKind::Vec4;
        if (cls == meta.clsQuat) return ValueKind::Quat;
        if (cls == meta.clsColor || cls == meta.clsColor32) return ValueKind::Color;
        if (cls == meta.clsRect || cls == meta.clsRectInt) return ValueKind::Rect;
        if (cls == meta.clsBounds) return ValueKind::Bounds;
        if (cls == meta.clsMat4) return ValueKind::Mat4;
        return ValueKind::ObjectRef;
    }

    bool CanWriteValueClass(const CabbirdIl2CppApiV2& api, Il2CppClass* cls) const {
        if (!cls) return false;
        if (!api.il2cpp_class_is_valuetype(cls)) return true;
        uint32_t al = 0;
        const int32_t sz = api.il2cpp_class_value_size(cls, &al);
        return sz > 0 && sz <= kMaxValueTypeSize;
    }

    // ---------- Value Formatting & Reading ----------

    void DecodeValueIntoMember(const CabbirdIl2CppApiV2& api, Il2CppClass* valCls,
                               const void* rawBytes, size_t byteSize, bool isRef,
                               Il2CppObject* refObj, MemberEntry& out) {
        if (isRef) {
            if (!refObj) {
                out.kind = ValueKind::Null;
                out.displayValue = "null";
                out.editText = "null";
                return;
            }
            auto* objCls = seh::ObjectGetClass(api, refObj);
            if (objCls == meta.clsString) {
                int32_t fullLen = 0;
                if (!seh::ReadIl2CppStringLength(api, refObj, fullLen) || fullLen < 0) {
                    out.kind = ValueKind::Unknown;
                    out.displayValue = "<string read error>";
                    out.editText.clear();
                    return;
                }
                if (fullLen == 0) {
                    out.kind = ValueKind::String;
                    out.displayValue = "\"\"";
                    out.editText.clear();
                    return;
                }
                std::string s = ReadString(api, refObj);
                out.kind = ValueKind::String;
                out.displayValue = "\"" + s + "\"";
                out.editText = s;
                return;
            }
            // Check array or ICollection
            if (objCls && api.il2cpp_class_get_element_class(objCls) != nullptr &&
                api.v1.il2cpp_class_get_parent(objCls) &&
                std::strcmp(api.il2cpp_class_get_name(api.v1.il2cpp_class_get_parent(objCls)), "Array") == 0) {
                const uint32_t alen = api.v1.il2cpp_array_length(refObj);
                out.kind = ValueKind::ArrayLike;
                out.arrayCount = static_cast<int32_t>(alen);
                out.refObjId = TrackObject(api, refObj, false);
                out.refLabel = std::string(api.il2cpp_class_get_name(objCls)) + "[" + std::to_string(alen) + "]";
                out.displayValue = out.refLabel;
                out.editText = out.refObjId ? ("#" + std::to_string(out.refObjId)) : "null";
                return;
            }
            if (objCls && meta.clsIDictionary &&
                api.v1.il2cpp_class_is_assignable_from(meta.clsIDictionary, objCls)) {
                int32_t cnt = -1;
                if (meta.clsICollection && meta.mICollectionGetCount) {
                    Il2CppObject* cntBox = nullptr;
                    if (seh::InvokeVirtual(api, meta.mICollectionGetCount, refObj, nullptr, &cntBox) && cntBox) {
                        seh::UnboxCopy(api, cntBox, &cnt, sizeof(cnt));
                    }
                }
                out.kind = ValueKind::ArrayLike;
                out.arrayCount = cnt;
                out.refObjId = TrackObject(api, refObj, false);
                out.refLabel = std::string(api.il2cpp_class_get_name(objCls)) +
                               (cnt >= 0 ? (" (Dict:" + std::to_string(cnt) + ")") : " (Dict)");
                out.displayValue = out.refLabel;
                out.editText = out.refObjId ? ("#" + std::to_string(out.refObjId)) : "null";
                return;
            }
            if (objCls && meta.clsICollection && meta.mICollectionGetCount &&
                api.v1.il2cpp_class_is_assignable_from(meta.clsICollection, objCls)) {
                int32_t cnt = -1;
                Il2CppObject* cntBox = nullptr;
                if (seh::InvokeVirtual(api, meta.mICollectionGetCount, refObj, nullptr, &cntBox) &&
                    cntBox && seh::UnboxCopy(api, cntBox, &cnt, sizeof(cnt)) && cnt >= 0) {
                    out.kind = ValueKind::ArrayLike;
                    out.arrayCount = cnt;
                    out.refObjId = TrackObject(api, refObj, false);
                    out.refLabel = std::string(api.il2cpp_class_get_name(objCls)) + " (Count=" + std::to_string(cnt) + ")";
                    out.displayValue = out.refLabel;
                    out.editText = out.refObjId ? ("#" + std::to_string(out.refObjId)) : "null";
                    return;
                }
            }
            if (objCls && meta.clsIEnumerable &&
                !(meta.clsTransform && api.v1.il2cpp_class_is_assignable_from(meta.clsTransform, objCls)) &&
                api.v1.il2cpp_class_is_assignable_from(meta.clsIEnumerable, objCls)) {
                out.kind = ValueKind::ArrayLike;
                out.arrayCount = -1;
                out.refObjId = TrackObject(api, refObj, false);
                out.refLabel = std::string(api.il2cpp_class_get_name(objCls)) + " (IEnumerable)";
                out.displayValue = out.refLabel;
                out.editText = out.refObjId ? ("#" + std::to_string(out.refObjId)) : "null";
                return;
            }
            out.kind = ValueKind::ObjectRef;
            out.refObjId = TrackObject(api, refObj, false);
            out.refLabel = ObjectShortLabel(api, refObj);
            out.displayValue = out.refLabel;
            out.editText = out.refObjId ? ("#" + std::to_string(out.refObjId)) : "null";
            return;
        }

        if (!valCls || (!rawBytes && !refObj)) {
            out.kind = ValueKind::Unknown;
            out.displayValue = "<unavailable>";
            return;
        }

        if (!rawBytes && refObj) {
            // H7: Already-boxed non-blittable value type from managed reflection/getter — never raw memcpy.
            out.kind = ValueKind::ObjectRef;
            out.isBoxedValueType = true;
            out.refObjId = TrackObject(api, refObj, false);
            std::string s;
            if (meta.mObjToString) {
                Il2CppObject* str = nullptr;
                if (seh::InvokeVirtual(api, meta.mObjToString, refObj, nullptr, &str) && str) s = ReadString(api, str, 256);
            }
            out.refLabel = s.empty() ? ClassFullName(api, valCls) : s;
            out.displayValue = out.refLabel;
            out.editText = out.refObjId ? ("#" + std::to_string(out.refObjId)) : "";
            return;
        }

        if (api.il2cpp_class_is_enum(valCls)) {
            int64_t ev = 0;
            if (byteSize == 1) { int8_t v{}; std::memcpy(&v, rawBytes, 1); ev = v; }
            else if (byteSize == 2) { int16_t v{}; std::memcpy(&v, rawBytes, 2); ev = v; }
            else if (byteSize == 4) { int32_t v{}; std::memcpy(&v, rawBytes, 4); ev = v; }
            else if (byteSize >= 8) { std::memcpy(&ev, rawBytes, 8); }
            out.kind = ValueKind::Enum;
            out.intVal = ev;
            out.editText = std::to_string(ev);
            // Virtual Enum.ToString() via boxed value gives the real member name (e.g. "Skybox (1)")
            Il2CppObject* boxed = nullptr;
            std::string label;
            if (seh::BoxValue(api, valCls, rawBytes, byteSize, &boxed) && boxed && meta.mObjToString) {
                Il2CppObject* str = nullptr;
                if (seh::InvokeVirtual(api, meta.mObjToString, boxed, nullptr, &str) && str) label = ReadString(api, str);
            }
            out.displayValue = label.empty() ? std::to_string(ev) : (label + " (" + std::to_string(ev) + ")");
            return;
        }

        if (valCls == meta.clsBool && byteSize >= 1) {
            uint8_t v{}; std::memcpy(&v, rawBytes, 1);
            out.kind = ValueKind::Bool;
            out.boolVal = v != 0;
            out.displayValue = out.boolVal ? "true" : "false";
            out.editText = out.displayValue;
            return;
        }
        if (valCls == meta.clsSByte && byteSize >= 1) {
            int8_t v{}; std::memcpy(&v, rawBytes, 1);
            out.kind = ValueKind::Int64; out.intVal = v;
            out.displayValue = out.editText = std::to_string(v); return;
        }
        if (valCls == meta.clsByte && byteSize >= 1) {
            uint8_t v{}; std::memcpy(&v, rawBytes, 1);
            out.kind = ValueKind::UInt64; out.uintVal = v;
            out.displayValue = out.editText = std::to_string(v); return;
        }
        if (valCls == meta.clsInt16 && byteSize >= 2) {
            int16_t v{}; std::memcpy(&v, rawBytes, 2);
            out.kind = ValueKind::Int64; out.intVal = v;
            out.displayValue = out.editText = std::to_string(v); return;
        }
        if (valCls == meta.clsUInt16 && byteSize >= 2) {
            uint16_t v{}; std::memcpy(&v, rawBytes, 2);
            out.kind = ValueKind::UInt64; out.uintVal = v;
            out.displayValue = out.editText = std::to_string(v); return;
        }
        if (valCls == meta.clsInt32 && byteSize >= 4) {
            int32_t v{}; std::memcpy(&v, rawBytes, 4);
            out.kind = ValueKind::Int64; out.intVal = v;
            out.displayValue = out.editText = std::to_string(v); return;
        }
        if (valCls == meta.clsUInt32 && byteSize >= 4) {
            uint32_t v{}; std::memcpy(&v, rawBytes, 4);
            out.kind = ValueKind::UInt64; out.uintVal = v;
            out.displayValue = out.editText = std::to_string(v); return;
        }
        if (valCls == meta.clsInt64 && byteSize >= 8) {
            int64_t v{}; std::memcpy(&v, rawBytes, 8);
            out.kind = ValueKind::Int64; out.intVal = v;
            out.displayValue = out.editText = std::to_string(v); return;
        }
        if (valCls == meta.clsUInt64 && byteSize >= 8) {
            uint64_t v{}; std::memcpy(&v, rawBytes, 8);
            out.kind = ValueKind::UInt64; out.uintVal = v;
            out.displayValue = out.editText = std::to_string(v); return;
        }
        if (valCls == meta.clsSingle && byteSize >= 4) {
            float v{}; std::memcpy(&v, rawBytes, 4);
            out.kind = ValueKind::Double; out.doubleVal = v;
            out.displayValue = FormatDouble(v, 5);
            out.editText = FormatFloatRoundTrip(v); return;
        }
        if (valCls == meta.clsDouble && byteSize >= 8) {
            double v{}; std::memcpy(&v, rawBytes, 8);
            out.kind = ValueKind::Double; out.doubleVal = v;
            out.displayValue = FormatDouble(v, 6);
            out.editText = FormatDoubleRoundTrip(v); return;
        }
        if (valCls == meta.clsChar && byteSize >= 2) {
            wchar_t wc{}; std::memcpy(&wc, rawBytes, 2);
            char u8[8]{};
            const int n = WideCharToMultiByte(CP_UTF8, 0, &wc, 1, u8, sizeof(u8) - 1, nullptr, nullptr);
            out.kind = ValueKind::String;
            out.editText = (n > 0) ? std::string(u8, static_cast<size_t>(n)) : std::to_string(static_cast<uint16_t>(wc));
            out.displayValue = "'" + out.editText + "'";
            return;
        }
        if (valCls == meta.clsLayerMask && byteSize >= sizeof(UnityLayerMask)) {
            UnityLayerMask v{}; std::memcpy(&v, rawBytes, sizeof(v));
            out.kind = ValueKind::Int64; out.intVal = v.bits;
            out.editText = std::to_string(v.bits);
            char hex[32]{};
            std::snprintf(hex, sizeof(hex), "%d (0x%X)", v.bits, static_cast<uint32_t>(v.bits));
            out.displayValue = hex; return;
        }
        if (valCls == meta.clsVec2Int && byteSize >= sizeof(UnityVec2Int)) {
            UnityVec2Int v{}; std::memcpy(&v, rawBytes, sizeof(v));
            out.kind = ValueKind::Vec2; out.vecVal = {static_cast<double>(v.x), static_cast<double>(v.y), 0, 0, 0, 0};
            out.editText = std::to_string(v.x) + ", " + std::to_string(v.y);
            out.displayValue = "(" + out.editText + ")"; return;
        }
        if (valCls == meta.clsVec3Int && byteSize >= sizeof(UnityVec3Int)) {
            UnityVec3Int v{}; std::memcpy(&v, rawBytes, sizeof(v));
            out.kind = ValueKind::Vec3; out.vecVal = {static_cast<double>(v.x), static_cast<double>(v.y), static_cast<double>(v.z), 0, 0, 0};
            out.editText = std::to_string(v.x) + ", " + std::to_string(v.y) + ", " + std::to_string(v.z);
            out.displayValue = "(" + out.editText + ")"; return;
        }
        if (valCls == meta.clsRectInt && byteSize >= sizeof(UnityRectInt)) {
            UnityRectInt v{}; std::memcpy(&v, rawBytes, sizeof(v));
            out.kind = ValueKind::Rect;
            out.vecVal = {static_cast<double>(v.x), static_cast<double>(v.y), static_cast<double>(v.w), static_cast<double>(v.h), 0, 0};
            out.editText = std::to_string(v.x) + ", " + std::to_string(v.y) + ", " + std::to_string(v.w) + ", " + std::to_string(v.h);
            out.displayValue = "RectInt(" + out.editText + ")"; return;
        }
        if (valCls == meta.clsVec2 && byteSize >= sizeof(UnityVec2)) {
            UnityVec2 v{}; std::memcpy(&v, rawBytes, sizeof(v));
            out.kind = ValueKind::Vec2; out.vecVal = {v.x, v.y, 0, 0, 0, 0};
            out.editText = FormatDouble(v.x) + ", " + FormatDouble(v.y);
            out.displayValue = "(" + out.editText + ")"; return;
        }
        if (valCls == meta.clsVec3 && byteSize >= sizeof(UnityVec3)) {
            UnityVec3 v{}; std::memcpy(&v, rawBytes, sizeof(v));
            out.kind = ValueKind::Vec3; out.vecVal = {v.x, v.y, v.z, 0, 0, 0};
            out.editText = FormatDouble(v.x) + ", " + FormatDouble(v.y) + ", " + FormatDouble(v.z);
            out.displayValue = "(" + out.editText + ")"; return;
        }
        if (valCls == meta.clsVec4 && byteSize >= sizeof(UnityVec4)) {
            UnityVec4 v{}; std::memcpy(&v, rawBytes, sizeof(v));
            out.kind = ValueKind::Vec4; out.vecVal = {v.x, v.y, v.z, v.w, 0, 0};
            out.editText = FormatDouble(v.x) + ", " + FormatDouble(v.y) + ", " + FormatDouble(v.z) + ", " + FormatDouble(v.w);
            out.displayValue = "(" + out.editText + ")"; return;
        }
        if (valCls == meta.clsQuat && byteSize >= sizeof(UnityQuat)) {
            UnityQuat v{}; std::memcpy(&v, rawBytes, sizeof(v));
            out.kind = ValueKind::Quat; out.vecVal = {v.x, v.y, v.z, v.w, 0, 0};
            out.editText = FormatDouble(v.x) + ", " + FormatDouble(v.y) + ", " + FormatDouble(v.z) + ", " + FormatDouble(v.w);
            out.displayValue = "(" + out.editText + ")"; return;
        }
        if (valCls == meta.clsColor && byteSize >= sizeof(UnityColor)) {
            UnityColor v{}; std::memcpy(&v, rawBytes, sizeof(v));
            out.kind = ValueKind::Color; out.vecVal = {v.r, v.g, v.b, v.a, 0, 0};
            out.editText = FormatDouble(v.r) + ", " + FormatDouble(v.g) + ", " + FormatDouble(v.b) + ", " + FormatDouble(v.a);
            out.displayValue = "RGBA(" + out.editText + ")"; return;
        }
        if (valCls == meta.clsColor32 && byteSize >= sizeof(UnityColor32)) {
            UnityColor32 v{}; std::memcpy(&v, rawBytes, sizeof(v));
            out.kind = ValueKind::Color;
            out.vecVal = {v.r / 255.0, v.g / 255.0, v.b / 255.0, v.a / 255.0, 0, 0};
            out.editText = std::to_string(v.r) + ", " + std::to_string(v.g) + ", " + std::to_string(v.b) + ", " + std::to_string(v.a);
            out.displayValue = "RGBA32(" + out.editText + ")"; return;
        }
        if (valCls == meta.clsRect && byteSize >= sizeof(UnityRect)) {
            UnityRect v{}; std::memcpy(&v, rawBytes, sizeof(v));
            out.kind = ValueKind::Rect; out.vecVal = {v.x, v.y, v.w, v.h, 0, 0};
            out.editText = FormatDouble(v.x) + ", " + FormatDouble(v.y) + ", " + FormatDouble(v.w) + ", " + FormatDouble(v.h);
            out.displayValue = "Rect(" + out.editText + ")"; return;
        }
        if (valCls == meta.clsBounds && byteSize >= sizeof(UnityBounds)) {
            UnityBounds v{}; std::memcpy(&v, rawBytes, sizeof(v));
            out.kind = ValueKind::Bounds;
            out.vecVal = {v.center.x, v.center.y, v.center.z, v.extents.x, v.extents.y, v.extents.z};
            out.editText = FormatDouble(v.center.x) + ", " + FormatDouble(v.center.y) + ", " + FormatDouble(v.center.z) + ", " +
                           FormatDouble(v.extents.x) + ", " + FormatDouble(v.extents.y) + ", " + FormatDouble(v.extents.z);
            out.displayValue = "C(" + FormatDouble(v.center.x, 2) + "," + FormatDouble(v.center.y, 2) + "," + FormatDouble(v.center.z, 2) +
                               ") E(" + FormatDouble(v.extents.x, 2) + "," + FormatDouble(v.extents.y, 2) + "," + FormatDouble(v.extents.z, 2) + ")";
            return;
        }
        if (valCls == meta.clsMat4 && byteSize >= sizeof(UnityMat4)) {
            UnityMat4 v{}; std::memcpy(&v, rawBytes, sizeof(v));
            out.kind = ValueKind::Mat4;
            std::string s;
            for (int k = 0; k < 16; ++k) {
                if (k > 0) s += ", ";
                s += FormatDouble(v.m[k], 3);
            }
            out.editText = s;
            out.displayValue = "Mat4(" + FormatDouble(v.m[0], 2) + "," + FormatDouble(v.m[5], 2) + "," +
                               FormatDouble(v.m[10], 2) + " | T:" + FormatDouble(v.m[12], 2) + "," +
                               FormatDouble(v.m[13], 2) + "," + FormatDouble(v.m[14], 2) + ")";
            return;
        }

        if (valCls == meta.clsDecimal && byteSize >= 16) {
            Il2CppObject* boxed = nullptr;
            std::string s = "0";
            if (seh::BoxValue(api, valCls, rawBytes, byteSize, &boxed) && boxed && meta.mObjToString) {
                Il2CppObject* str = nullptr;
                if (seh::InvokeVirtual(api, meta.mObjToString, boxed, nullptr, &str) && str) s = ReadString(api, str, 64);
            }
            out.kind = ValueKind::Decimal;
            out.displayValue = out.editText = s;
            return;
        }
        if ((valCls == meta.clsIntPtr || valCls == meta.clsUIntPtr) && byteSize >= sizeof(uintptr_t)) {
            uintptr_t p{};
            std::memcpy(&p, rawBytes, sizeof(p));
            out.kind = ValueKind::Pointer;
            out.uintVal = static_cast<uint64_t>(p);
            out.displayValue = out.editText = FormatHexPtr(p);
            return;
        }

        // Generic value type: reuse managed boxed object when provided, and only raw-box blittable structs.
        Il2CppObject* boxed = refObj;
        if (!boxed && rawBytes && byteSize > 0 && byteSize <= kMaxValueTypeSize && IsBlittableValueType(api, valCls)) {
            seh::BoxValue(api, valCls, rawBytes, byteSize, &boxed);
        }
        if (boxed) {
            out.kind = ValueKind::ObjectRef;
            out.isBoxedValueType = true;
            out.refObjId = TrackObject(api, boxed, false);
            std::string s;
            if (meta.mObjToString) {
                Il2CppObject* str = nullptr;
                if (seh::InvokeVirtual(api, meta.mObjToString, boxed, nullptr, &str) && str) s = ReadString(api, str, 256);
            }
            out.refLabel = s.empty() ? ClassFullName(api, valCls) : s;
            out.displayValue = out.refLabel;
            out.editText = "#" + std::to_string(out.refObjId);
            return;
        }
        out.kind = ValueKind::Unknown;
        out.displayValue = ClassFullName(api, valCls);
    }

    // B3: Recursively verify whether a value type contains zero managed reference fields.
    // Non-blittable structs (containing strings/object refs/arrays) must never be backed up
    // as unrooted raw bytes or written via raw memcpy without GC write barriers.
    bool IsBlittableValueType(const CabbirdIl2CppApiV2& api, Il2CppClass* cls, int depth = 0) const {
        if (!cls || depth > 8 || !api.il2cpp_class_is_valuetype(cls)) return false;
        if (api.il2cpp_class_is_enum(cls)) return true;
        if (cls == meta.clsBool || cls == meta.clsSByte || cls == meta.clsByte ||
            cls == meta.clsInt16 || cls == meta.clsUInt16 || cls == meta.clsInt32 ||
            cls == meta.clsUInt32 || cls == meta.clsInt64 || cls == meta.clsUInt64 ||
            cls == meta.clsSingle || cls == meta.clsDouble || cls == meta.clsChar ||
            cls == meta.clsDecimal || cls == meta.clsIntPtr || cls == meta.clsUIntPtr ||
            cls == meta.clsVec2 || cls == meta.clsVec3 || cls == meta.clsVec4 ||
            cls == meta.clsQuat || cls == meta.clsColor || cls == meta.clsColor32 ||
            cls == meta.clsRect || cls == meta.clsBounds || cls == meta.clsLayerMask ||
            cls == meta.clsVec2Int || cls == meta.clsVec3Int || cls == meta.clsRectInt ||
            cls == meta.clsMat4) {
            return true;
        }
        if (auto it = blittableCache.find(cls); it != blittableCache.end()) {
            return it->second;
        }
        // Fail closed on missing reflection metadata, cycles, or unresolvable fields
        if (!meta.mTypeGetFields || !meta.mMemberGetName) {
            blittableCache[cls] = false;
            return false;
        }
        Il2CppObject* sysType = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(cls));
        if (!sysType) {
            blittableCache[cls] = false;
            return false;
        }
        uint32_t qFlags = kBindingAllDeclared;
        void* fargs[]{&qFlags};
        Il2CppObject* fieldsArr = nullptr;
        if (!seh::InvokeVirtual(api, meta.mTypeGetFields, sysType, fargs, &fieldsArr) || !fieldsArr) {
            blittableCache[cls] = false;
            return false;
        }
        bool blittable = true;
        const uint32_t fLen = api.v1.il2cpp_array_length(fieldsArr);
        for (uint32_t i = 0; i < fLen; ++i) {
            Il2CppObject* fi = nullptr;
            if (!ArrayReadRef(api, fieldsArr, i, &fi) || !fi) {
                blittable = false;
                break;
            }
            Il2CppObject* nameObj = nullptr;
            if (!seh::InvokeVirtual(api, meta.mMemberGetName, fi, nullptr, &nameObj) || !nameObj) {
                blittable = false;
                break;
            }
            const std::string fname = ReadString(api, nameObj);
            if (fname.empty()) {
                blittable = false;
                break;
            }
            Il2CppField* field = api.v1.il2cpp_class_get_field_from_name(cls, fname.c_str());
            if (!field) {
                blittable = false;
                break;
            }
            const uint32_t flags = api.v1.il2cpp_field_get_flags(field);
            if ((flags & (kFieldStatic | kFieldLiteral)) != 0) continue;
            const Il2CppType* ft = api.v1.il2cpp_field_get_type(field);
            Il2CppClass* fCls = ft ? api.il2cpp_class_from_type(ft) : nullptr;
            if (!fCls || !api.il2cpp_class_is_valuetype(fCls)) {
                blittable = false;
                break;
            }
            if (fCls == cls) continue; // Self-referential primitive wrapper (e.g., m_value)
            if (!IsBlittableValueType(api, fCls, depth + 1)) {
                blittable = false;
                break;
            }
        }
        blittableCache[cls] = blittable;
        return blittable;
    }

    bool ParseValueBuffer(const CabbirdIl2CppApiV2& api, Il2CppClass* valCls,
                          std::string_view text, std::vector<uint8_t>& outRaw,
                          Il2CppObject*& outRefObj, bool& isRefOut) {
        outRaw.clear();
        outRefObj = nullptr;
        if (!valCls) return false;

        const bool isValType = api.il2cpp_class_is_valuetype(valCls);
        isRefOut = !isValType;
        if (isRefOut) {
            if (valCls == meta.clsString) {
                if (text == "null") { outRefObj = nullptr; return true; }
                outRefObj = api.v1.il2cpp_string_new(std::string(text).c_str());
                return outRefObj != nullptr;
            }
            if (text == "null" || text == "0" || text.empty()) {
                outRefObj = nullptr;
                return true;
            }
            // Allow passing an existing tracked objId via "#<id>" with runtime assignability check
            if (text[0] == '#') {
                uint64_t id = 0;
                const auto r = std::from_chars(text.data() + 1, text.data() + text.size(), id);
                if (r.ec == std::errc{} && r.ptr == text.data() + text.size() && id > 0) {
                    Il2CppObject* candidate = ResolveObject(api, id);
                    if (!candidate) return false;
                    Il2CppClass* actualCls = seh::ObjectGetClass(api, candidate);
                    if (!actualCls || !api.v1.il2cpp_class_is_assignable_from(valCls, actualCls)) {
                        return false;
                    }
                    outRefObj = candidate;
                    return true;
                }
                return false;
            }
            // Allow resolving System.Type directly from full or short Unity/System class name
            if (meta.clsType && api.v1.il2cpp_class_is_assignable_from(meta.clsType, valCls)) {
                Il2CppClass* targetCls = ResolveClassByFullName(api, text);
                if (!targetCls && text.find('.') == std::string_view::npos) {
                    const std::string s(text);
                    if (!targetCls) targetCls = FindClassAny(api, "UnityEngine", s.c_str());
                    if (!targetCls) targetCls = FindClassAny(api, "UnityEngine.UI", s.c_str());
                    if (!targetCls) targetCls = FindClassAny(api, "System", s.c_str());
                }
                if (targetCls) {
                    outRefObj = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(targetCls));
                    return outRefObj != nullptr;
                }
            }
            // For System.Object parameters/fields (e.g. Hashtable.Add, Queue.Enqueue), allow string literals
            if (valCls == meta.clsObject) {
                outRefObj = api.v1.il2cpp_string_new(std::string(text).c_str());
                return outRefObj != nullptr;
            }
            return false;
        }

        uint32_t align = 0;
        const int32_t vsize = api.il2cpp_class_value_size(valCls, &align);
        if (vsize <= 0 || vsize > 512) return false;

        // Allow passing any tracked boxed value type (including custom structs) via "#<objId>".
        // B3: For non-blittable structs containing managed refs, return the GC-rooted boxed object
        // in outRefObj and keep outRaw empty so callers never copy managed refs into raw buffers.
        if (!text.empty() && text[0] == '#') {
            uint64_t id = 0;
            const auto r = std::from_chars(text.data() + 1, text.data() + text.size(), id);
            if (r.ec == std::errc{} && r.ptr == text.data() + text.size() && id > 0) {
                if (Il2CppObject* boxed = ResolveObject(api, id)) {
                    auto* bCls = seh::ObjectGetClass(api, boxed);
                    if (bCls && (bCls == valCls || api.v1.il2cpp_class_is_assignable_from(valCls, bCls))) {
                        outRefObj = boxed;
                        if (IsBlittableValueType(api, valCls)) {
                            outRaw.assign(static_cast<size_t>(vsize), 0);
                            return seh::UnboxCopy(api, boxed, outRaw.data(), static_cast<size_t>(vsize));
                        }
                        outRaw.clear();
                        return true;
                    }
                }
            }
            return false;
        }
        outRaw.assign(static_cast<size_t>(vsize), 0);

        auto copyVal = [&](auto v) -> bool {
            if (sizeof(v) > outRaw.size()) return false;
            std::memcpy(outRaw.data(), &v, sizeof(v));
            return true;
        };

        auto trimAscii = [](std::string_view sv) -> std::string_view {
            while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) sv.remove_prefix(1);
            while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) sv.remove_suffix(1);
            return sv;
        };
        auto parseSignedStrict = [&](std::string_view rawSv, int64_t minV, int64_t maxV, int64_t& out) -> bool {
            const std::string_view sv = trimAscii(rawSv);
            if (sv.empty()) return false;
            try {
                size_t pos = 0;
                const std::string st(sv);
                const long long v = std::stoll(st, &pos, 0);
                if (pos != st.size()) return false;
                if (v < minV || v > maxV) return false;
                out = static_cast<int64_t>(v);
                return true;
            } catch (...) {
                return false;
            }
        };
        auto parseUnsignedStrict = [&](std::string_view rawSv, uint64_t maxV, uint64_t& out) -> bool {
            const std::string_view sv = trimAscii(rawSv);
            if (sv.empty() || sv.front() == '-') return false;
            try {
                size_t pos = 0;
                const std::string st(sv);
                const unsigned long long v = std::stoull(st, &pos, 0);
                if (pos != st.size()) return false;
                if (v > maxV) return false;
                out = static_cast<uint64_t>(v);
                return true;
            } catch (...) {
                return false;
            }
        };
        auto parseDoubleStrict = [&](std::string_view rawSv, double& out) -> bool {
            const std::string_view sv = trimAscii(rawSv);
            if (sv.empty()) return false;
            try {
                size_t pos = 0;
                const std::string st(sv);
                const double v = std::stod(st, &pos);
                if (pos != st.size() || !std::isfinite(v)) return false;
                out = v;
                return true;
            } catch (...) {
                return false;
            }
        };

        if (api.il2cpp_class_is_enum(valCls)) {
            int64_t ev = 0;
            uint64_t uev = 0;
            const std::string_view sv = trimAscii(text);
            if (vsize == 1) {
                if (parseSignedStrict(sv, -128, 255, ev)) return copyVal(static_cast<uint8_t>(ev));
            } else if (vsize == 2) {
                if (parseSignedStrict(sv, -32768, 65535, ev)) return copyVal(static_cast<uint16_t>(ev));
            } else if (vsize == 4) {
                if (parseSignedStrict(sv, -2147483648LL, 4294967295LL, ev)) return copyVal(static_cast<uint32_t>(ev));
            } else if (vsize == 8) {
                if (parseSignedStrict(sv, (std::numeric_limits<int64_t>::min)(), (std::numeric_limits<int64_t>::max)(), ev)) return copyVal(ev);
                if (parseUnsignedStrict(sv, (std::numeric_limits<uint64_t>::max)(), uev)) return copyVal(uev);
            }
            // Parse enum by member name via System.Enum.Parse(Type, string, ignoreCase=true)
            if (meta.mEnumParse && !sv.empty()) {
                Il2CppObject* enumTypeObj = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(valCls));
                Il2CppObject* nameStr = api.v1.il2cpp_string_new(std::string(sv).c_str());
                if (enumTypeObj && nameStr) {
                    uint8_t ignoreCase = 1;
                    const uint32_t pc = api.v1.il2cpp_method_get_param_count(meta.mEnumParse);
                    void* eargs3[]{enumTypeObj, nameStr, &ignoreCase};
                    void* eargs2[]{enumTypeObj, nameStr};
                    Il2CppObject* boxed = nullptr;
                    if (seh::Invoke(api, meta.mEnumParse, nullptr, pc == 3 ? eargs3 : eargs2, &boxed) && boxed) {
                        return seh::UnboxCopy(api, boxed, outRaw.data(), static_cast<size_t>(vsize));
                    }
                }
            }
            return false;
        }
        if (valCls == meta.clsBool) {
            const std::string low = ToLowerAscii(trimAscii(text));
            if (low == "true" || low == "1") return copyVal(static_cast<uint8_t>(1));
            if (low == "false" || low == "0") return copyVal(static_cast<uint8_t>(0));
            return false;
        }
        if (valCls == meta.clsChar) {
            if (text.empty()) return false;
            wchar_t wc[2]{};
            const int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), wc, 2);
            if (wlen == 1) {
                return copyVal(static_cast<uint16_t>(wc[0]));
            }
            uint64_t uv = 0;
            if (parseUnsignedStrict(text, 65535u, uv)) {
                return copyVal(static_cast<uint16_t>(uv));
            }
            return false;
        }
        {
            int64_t sv = 0;
            uint64_t uv = 0;
            double dv = 0.0;
            if (valCls == meta.clsLayerMask) {
                return parseSignedStrict(text, (std::numeric_limits<int32_t>::min)(), (std::numeric_limits<int32_t>::max)(), sv) &&
                       copyVal(UnityLayerMask{static_cast<int32_t>(sv)});
            }
            if (valCls == meta.clsSByte) {
                return parseSignedStrict(text, -128, 127, sv) && copyVal(static_cast<int8_t>(sv));
            }
            if (valCls == meta.clsByte) {
                return parseUnsignedStrict(text, 255u, uv) && copyVal(static_cast<uint8_t>(uv));
            }
            if (valCls == meta.clsInt16) {
                return parseSignedStrict(text, -32768, 32767, sv) && copyVal(static_cast<int16_t>(sv));
            }
            if (valCls == meta.clsUInt16) {
                return parseUnsignedStrict(text, 65535u, uv) && copyVal(static_cast<uint16_t>(uv));
            }
            if (valCls == meta.clsInt32) {
                return parseSignedStrict(text, (std::numeric_limits<int32_t>::min)(), (std::numeric_limits<int32_t>::max)(), sv) &&
                       copyVal(static_cast<int32_t>(sv));
            }
            if (valCls == meta.clsUInt32) {
                return parseUnsignedStrict(text, 4294967295ULL, uv) && copyVal(static_cast<uint32_t>(uv));
            }
            if (valCls == meta.clsInt64) {
                return parseSignedStrict(text, (std::numeric_limits<int64_t>::min)(), (std::numeric_limits<int64_t>::max)(), sv) &&
                       copyVal(sv);
            }
            if (valCls == meta.clsUInt64) {
                return parseUnsignedStrict(text, (std::numeric_limits<uint64_t>::max)(), uv) && copyVal(uv);
            }
            if (valCls == meta.clsSingle) {
                if (!parseDoubleStrict(text, dv)) return false;
                const float fv = static_cast<float>(dv);
                return std::isfinite(fv) && copyVal(fv);
            }
            if (valCls == meta.clsDouble) {
                return parseDoubleStrict(text, dv) && copyVal(dv);
            }
        }

        // M2: Strict vector/compound parsing: exact component count, no trailing garbage,
        // and finite float/int range verification.
        std::vector<double> nums;
        const bool parsedNums = ParseDoublesStrict(text, nums);
        auto allFiniteFloats = [&](size_t exactCount) -> bool {
            if (!parsedNums || nums.size() != exactCount) return false;
            for (size_t i = 0; i < exactCount; ++i) {
                if (!std::isfinite(nums[i]) || !std::isfinite(static_cast<float>(nums[i]))) return false;
            }
            return true;
        };
        auto allExactInt32 = [&](size_t exactCount) -> bool {
            if (!parsedNums || nums.size() != exactCount) return false;
            for (size_t i = 0; i < exactCount; ++i) {
                const double d = nums[i];
                if (!std::isfinite(d) || std::floor(d) != d ||
                    d < static_cast<double>((std::numeric_limits<int32_t>::min)()) ||
                    d > static_cast<double>((std::numeric_limits<int32_t>::max)())) {
                    return false;
                }
            }
            return true;
        };
        if (valCls == meta.clsVec2) {
            return allFiniteFloats(2) &&
                   copyVal(UnityVec2{static_cast<float>(nums[0]), static_cast<float>(nums[1])});
        }
        if (valCls == meta.clsVec3) {
            return allFiniteFloats(3) &&
                   copyVal(UnityVec3{static_cast<float>(nums[0]), static_cast<float>(nums[1]), static_cast<float>(nums[2])});
        }
        if (valCls == meta.clsVec4) {
            return allFiniteFloats(4) &&
                   copyVal(UnityVec4{static_cast<float>(nums[0]), static_cast<float>(nums[1]),
                                     static_cast<float>(nums[2]), static_cast<float>(nums[3])});
        }
        if (valCls == meta.clsQuat) {
            return allFiniteFloats(4) &&
                   copyVal(UnityQuat{static_cast<float>(nums[0]), static_cast<float>(nums[1]),
                                     static_cast<float>(nums[2]), static_cast<float>(nums[3])});
        }
        if (valCls == meta.clsColor) {
            if (allFiniteFloats(3)) {
                return copyVal(UnityColor{static_cast<float>(nums[0]), static_cast<float>(nums[1]),
                                          static_cast<float>(nums[2]), 1.f});
            }
            if (allFiniteFloats(4)) {
                return copyVal(UnityColor{static_cast<float>(nums[0]), static_cast<float>(nums[1]),
                                          static_cast<float>(nums[2]), static_cast<float>(nums[3])});
            }
            return false;
        }
        if (valCls == meta.clsColor32) {
            if (!parsedNums || (nums.size() != 3 && nums.size() != 4)) return false;
            for (double d : nums) {
                if (!std::isfinite(d) || std::floor(d) != d || d < 0.0 || d > 255.0) return false;
            }
            const uint8_t a = (nums.size() == 4) ? static_cast<uint8_t>(nums[3]) : 255;
            return copyVal(UnityColor32{static_cast<uint8_t>(nums[0]), static_cast<uint8_t>(nums[1]),
                                        static_cast<uint8_t>(nums[2]), a});
        }
        if (valCls == meta.clsRect) {
            return allFiniteFloats(4) &&
                   copyVal(UnityRect{static_cast<float>(nums[0]), static_cast<float>(nums[1]),
                                     static_cast<float>(nums[2]), static_cast<float>(nums[3])});
        }
        if (valCls == meta.clsBounds) {
            return allFiniteFloats(6) &&
                   copyVal(UnityBounds{
                       {static_cast<float>(nums[0]), static_cast<float>(nums[1]), static_cast<float>(nums[2])},
                       {static_cast<float>(nums[3]), static_cast<float>(nums[4]), static_cast<float>(nums[5])}
                   });
        }
        if (valCls == meta.clsVec2Int) {
            return allExactInt32(2) &&
                   copyVal(UnityVec2Int{static_cast<int32_t>(nums[0]), static_cast<int32_t>(nums[1])});
        }
        if (valCls == meta.clsVec3Int) {
            return allExactInt32(3) &&
                   copyVal(UnityVec3Int{static_cast<int32_t>(nums[0]), static_cast<int32_t>(nums[1]),
                                        static_cast<int32_t>(nums[2])});
        }
        if (valCls == meta.clsRectInt) {
            return allExactInt32(4) &&
                   copyVal(UnityRectInt{static_cast<int32_t>(nums[0]), static_cast<int32_t>(nums[1]),
                                        static_cast<int32_t>(nums[2]), static_cast<int32_t>(nums[3])});
        }
        if (valCls == meta.clsDecimal && meta.mDecimalParse && !text.empty()) {
            Il2CppObject* strObj = api.v1.il2cpp_string_new(std::string(text).c_str());
            if (strObj) {
                void* dargs[]{strObj};
                Il2CppObject* boxed = nullptr;
                if (seh::Invoke(api, meta.mDecimalParse, nullptr, dargs, &boxed) && boxed) {
                    return seh::UnboxCopy(api, boxed, outRaw.data(), static_cast<size_t>(vsize));
                }
            }
            return false;
        }
        if (valCls == meta.clsIntPtr || valCls == meta.clsUIntPtr) {
            uint64_t uv = 0;
            return parseUnsignedStrict(text, static_cast<uint64_t>((std::numeric_limits<uintptr_t>::max)()), uv) &&
                   copyVal(static_cast<uintptr_t>(uv));
        }
        if (valCls == meta.clsMat4) {
            if (!allFiniteFloats(16)) return false;
            UnityMat4 mat{};
            for (int k = 0; k < 16; ++k) mat.m[k] = static_cast<float>(nums[static_cast<size_t>(k)]);
            return copyVal(mat);
        }
        return false;
    }

    static bool IsEditableKind(ValueKind k) noexcept {
        switch (k) {
            case ValueKind::Bool:
            case ValueKind::Int64:
            case ValueKind::UInt64:
            case ValueKind::Double:
            case ValueKind::String:
            case ValueKind::Enum:
            case ValueKind::Vec2:
            case ValueKind::Vec3:
            case ValueKind::Vec4:
            case ValueKind::Quat:
            case ValueKind::Color:
            case ValueKind::Rect:
            case ValueKind::Bounds:
            case ValueKind::Mat4:
            case ValueKind::Decimal:
            case ValueKind::Pointer:
                return true;
            default:
                return false;
        }
    }

    // ---------- Collection Page Cache (M1) ----------

    void ClearCollectionPageCache(uint64_t tabId) {
        for (auto it = collectionPageCaches.begin(); it != collectionPageCaches.end(); ) {
            if (it->tabId == tabId) {
                UnpinCollectionPageCache(*it);
                it = collectionPageCaches.erase(it);
            } else {
                ++it;
            }
        }
    }

    void UnpinCollectionPageCache(CollectionPageCache& c) {
        if (c.enumeratorObjId) {
            UnpinSnapshotRef(c.enumeratorObjId);
            c.enumeratorObjId = 0;
        }
        for (auto& a : c.listVerifyAnchors) {
            if (a.value.refObjId) UnpinSnapshotRef(a.value.refObjId);
        }
        c.listVerifyAnchors.clear();
        for (auto& a : c.listVerifiedAnchors) {
            if (a.value.refObjId) UnpinSnapshotRef(a.value.refObjId);
        }
        c.listVerifiedAnchors.clear();
        c.listVerifySpannedFrames = false;
    }

    CollectionPageCache* FindCollectionPageCache(uint64_t tabId, uint64_t objId) noexcept {
        for (auto& c : collectionPageCaches) {
            if (c.tabId == tabId && c.objId == objId) return &c;
        }
        return nullptr;
    }

    void EraseCollectionPageCache(uint64_t tabId, uint64_t objId) {
        for (auto it = collectionPageCaches.begin(); it != collectionPageCaches.end(); ) {
            if (it->tabId == tabId && it->objId == objId) {
                UnpinCollectionPageCache(*it);
                it = collectionPageCaches.erase(it);
            } else {
                ++it;
            }
        }
    }

    CollectionPageCache& UpsertCollectionPageCache(uint64_t tabId, uint64_t objId) {
        if (auto* existing = FindCollectionPageCache(tabId, objId)) return *existing;
        if (collectionPageCaches.size() >= 16) {
            UnpinCollectionPageCache(collectionPageCaches.front());
            collectionPageCaches.erase(collectionPageCaches.begin());
        }
        CollectionPageCache fresh{};
        fresh.tabId = tabId;
        fresh.objId = objId;
        collectionPageCaches.push_back(std::move(fresh));
        return collectionPageCaches.back();
    }

    // ---------- Deep Object / Static Class Inspection ----------

    std::shared_ptr<InspectorTabSnapshot> InspectObject(const CabbirdIl2CppApiV2& api,
                                                        uint64_t tabId,
                                                        uint64_t objId,
                                                        uintptr_t staticClassPtr,
                                                        bool evalProperties,
                                                        size_t arrayPage = 0,
                                                        const std::unordered_set<std::string>* forceEvalProps = nullptr,
                                                        std::chrono::steady_clock::time_point callerDeadline = {},
                                                        bool continueCollectionPage = false,
                                                        bool skipCollections = false) {
        auto snap = std::make_shared<InspectorTabSnapshot>();
        snap->tabId = tabId;
        snap->objId = objId;
        snap->staticClassPtr = staticClassPtr;
        snap->isStaticClass = (staticClassPtr != 0 && objId == 0);
        // M4: Unified single-frame deadline shared across collection pagination and reflection loops.
        const auto inspectDeadline = ComputeBoundedDeadline(callerDeadline, std::chrono::milliseconds(10));

        Il2CppObject* obj = nullptr;
        Il2CppClass* cls = nullptr;
        if (snap->isStaticClass) {
            cls = reinterpret_cast<Il2CppClass*>(staticClassPtr);
            snap->alive = (cls != nullptr);
            if (!cls) return snap;
            snap->fullTypeName = ClassFullName(api, cls);
            snap->title = "[Static] " + std::string(api.il2cpp_class_get_name(cls));
        } else {
            obj = ResolveObject(api, objId);
            if (!obj) {
                snap->alive = false;
                snap->title = "<Destroyed>";
                return snap;
            }
            cls = seh::ObjectGetClass(api, obj);
            if (!cls) {
                snap->alive = false;
                return snap;
            }
            snap->rawPtr = reinterpret_cast<uintptr_t>(obj);
            snap->fullTypeName = ClassFullName(api, cls);
            const std::string uname = UnityObjectName(api, obj);
            snap->title = uname.empty() ? std::string(api.il2cpp_class_get_name(cls)) : uname;
            if (auto spIt = structParents.find(objId); spIt != structParents.end()) {
                snap->hasStructParent = true;
                snap->structParentObjId = spIt->second.parentObjId;
                snap->structParentLabel = spIt->second.label;
            }
        }

        snap->classPtr = reinterpret_cast<uintptr_t>(cls);
        snap->isUnityObject = cls && meta.clsUnityObject &&
                              api.v1.il2cpp_class_is_assignable_from(meta.clsUnityObject, cls);
        {
            Il2CppClass* cur = cls;
            for (int depth = 0; cur && depth < 16; ++depth) {
                const char* sn = api.il2cpp_class_get_name(cur);
                snap->superChain.push_back({
                    reinterpret_cast<uintptr_t>(cur),
                    sn ? std::string(sn) : std::string{},
                    ClassFullName(api, cur)
                });
                cur = api.v1.il2cpp_class_get_parent(cur);
            }
        }

        // GameObject / Component / Transform info
        if (obj) {
            snap->isGameObject = meta.clsGameObject && api.v1.il2cpp_class_is_assignable_from(meta.clsGameObject, cls);
            snap->isComponent = meta.clsComponent && api.v1.il2cpp_class_is_assignable_from(meta.clsComponent, cls);

            Il2CppObject* go = GetGameObjectOf(api, obj);
            if (go) {
                snap->ownerGameObjectId = (go == obj) ? objId : TrackObject(api, go, false);
                snap->hierarchyPath = BuildHierarchyPath(api, go);
                uint8_t aSelf = 1, aHier = 1;
                if (meta.mGoGetActiveSelf) InvokeVal(api, meta.mGoGetActiveSelf, go, nullptr, aSelf);
                if (meta.mGoGetActiveInHierarchy) InvokeVal(api, meta.mGoGetActiveInHierarchy, go, nullptr, aHier);
                snap->activeSelf = aSelf != 0;
                snap->activeInHierarchy = aHier != 0;
                if (meta.mGoGetTag) {
                    Il2CppObject* t = nullptr;
                    if (seh::Invoke(api, meta.mGoGetTag, go, nullptr, &t) && t) snap->tag = ReadString(api, t);
                }
                if (meta.mGoGetLayer) InvokeVal(api, meta.mGoGetLayer, go, nullptr, snap->layer);
                if (meta.mGoGetScene && meta.mSceneGetName) {
                    UnityScene sc{};
                    if (InvokeVal(api, meta.mGoGetScene, go, nullptr, sc)) {
                        Il2CppObject* sn = nullptr;
                        if (seh::Invoke(api, meta.mSceneGetName, &sc, nullptr, &sn) && sn) snap->sceneName = ReadString(api, sn);
                    }
                }
            }

            // Behaviour / Renderer / Collider enabled toggle
            if (meta.clsBehaviour && api.v1.il2cpp_class_is_assignable_from(meta.clsBehaviour, cls) && meta.mBehaviourGetEnabled) {
                uint8_t en = 0;
                if (InvokeVal(api, meta.mBehaviourGetEnabled, obj, nullptr, en)) {
                    snap->hasEnabled = true; snap->enabled = en != 0;
                }
            } else if (meta.clsRenderer && api.v1.il2cpp_class_is_assignable_from(meta.clsRenderer, cls) && meta.mRendererGetEnabled) {
                uint8_t en = 0;
                if (InvokeVal(api, meta.mRendererGetEnabled, obj, nullptr, en)) {
                    snap->hasEnabled = true; snap->enabled = en != 0;
                }
            } else if (meta.clsCollider && api.v1.il2cpp_class_is_assignable_from(meta.clsCollider, cls) && meta.mColliderGetEnabled) {
                uint8_t en = 0;
                if (InvokeVal(api, meta.mColliderGetEnabled, obj, nullptr, en)) {
                    snap->hasEnabled = true; snap->enabled = en != 0;
                }
            }

            // Transform
            if (Il2CppObject* tf = GetTransformOf(api, obj)) {
                if (ReadTransformPose(api, tf, snap->worldPose, &snap->localPos, &snap->localEuler)) {
                    snap->hasTransform = true;
                    snap->worldEuler = snap->worldPose.rotation.ToUnityEuler();
                    snap->localScale = snap->worldPose.scale;
                    snap->hasOriginalTransform = originalTransforms.count(snap->ownerGameObjectId ? snap->ownerGameObjectId : objId) > 0;
                }
                // Parent
                if (meta.mTfGetParent) {
                    Il2CppObject* ptf = nullptr;
                    if (seh::Invoke(api, meta.mTfGetParent, tf, nullptr, &ptf) && ptf && IsAlive(api, ptf)) {
                        if (Il2CppObject* pgo = GetGameObjectOf(api, ptf)) {
                            snap->parentGameObjectId = TrackObject(api, pgo, false);
                            snap->parentName = UnityObjectName(api, pgo);
                        }
                    }
                }
                // Children (when inspecting GameObject or Transform)
                if ((snap->isGameObject || cls == meta.clsTransform || cls == meta.clsRectTransform) &&
                    meta.mTfGetChildCount && meta.mTfGetChild) {
                    int32_t cc = 0;
                    if (InvokeVal(api, meta.mTfGetChildCount, tf, nullptr, cc)) {
                        const int32_t lim = std::min(cc, 256);
                        snap->children.reserve(static_cast<size_t>(lim));
                        for (int32_t i = 0; i < lim; ++i) {
                            void* cargs[]{&i};
                            Il2CppObject* ctf = nullptr;
                            if (!seh::Invoke(api, meta.mTfGetChild, tf, cargs, &ctf) || !ctf || !IsAlive(api, ctf)) continue;
                            Il2CppObject* cgo = GetGameObjectOf(api, ctf);
                            if (!cgo) continue;
                            ChildEntry ce{};
                            ce.objId = TrackObject(api, cgo, false);
                            ce.name = UnityObjectName(api, cgo);
                            if (ce.name.empty()) ce.name = "<Unnamed>";
                            uint8_t aSelf = 1, aHier = 1;
                            if (meta.mGoGetActiveSelf) InvokeVal(api, meta.mGoGetActiveSelf, cgo, nullptr, aSelf);
                            if (meta.mGoGetActiveInHierarchy) InvokeVal(api, meta.mGoGetActiveInHierarchy, cgo, nullptr, aHier);
                            ce.activeSelf = aSelf != 0;
                            ce.activeInHierarchy = aHier != 0;
                            InvokeVal(api, meta.mTfGetChildCount, ctf, nullptr, ce.childCount);
                            snap->children.push_back(std::move(ce));
                        }
                    }
                }
            }

            // Components on GameObject
            if (snap->isGameObject && meta.clsComponent && meta.mGoGetComponents) {
                Il2CppObject* compType = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(meta.clsComponent));
                void* args[]{compType};
                Il2CppObject* comps = nullptr;
                if (compType && seh::Invoke(api, meta.mGoGetComponents, obj, args, &comps) && comps) {
                    const uint32_t len = api.v1.il2cpp_array_length(comps);
                    snap->components.reserve(std::min<uint32_t>(len, 128));
                    for (uint32_t i = 0; i < len && i < 128; ++i) {
                        Il2CppObject* c = nullptr;
                        if (!ArrayReadRef(api, comps, i, &c) || !c || !IsAlive(api, c)) continue;
                        auto* cCls = seh::ObjectGetClass(api, c);
                        ComponentEntry ce{};
                        ce.objId = TrackObject(api, c, false);
                        ce.typeName = cCls ? ClassFullName(api, cCls) : "Component";
                        if (cCls && meta.clsBehaviour && api.v1.il2cpp_class_is_assignable_from(meta.clsBehaviour, cCls) && meta.mBehaviourGetEnabled) {
                            uint8_t en = 0;
                            if (InvokeVal(api, meta.mBehaviourGetEnabled, c, nullptr, en)) { ce.hasEnabled = true; ce.enabled = en != 0; }
                        } else if (cCls && meta.clsRenderer && api.v1.il2cpp_class_is_assignable_from(meta.clsRenderer, cCls) && meta.mRendererGetEnabled) {
                            uint8_t en = 0;
                            if (InvokeVal(api, meta.mRendererGetEnabled, c, nullptr, en)) { ce.hasEnabled = true; ce.enabled = en != 0; }
                        } else if (cCls && meta.clsCollider && api.v1.il2cpp_class_is_assignable_from(meta.clsCollider, cCls) && meta.mColliderGetEnabled) {
                            uint8_t en = 0;
                            if (InvokeVal(api, meta.mColliderGetEnabled, c, nullptr, en)) { ce.hasEnabled = true; ce.enabled = en != 0; }
                        }
                        snap->components.push_back(std::move(ce));
                    }
                }
            }

            // Collection inspection: Array -> IDictionary -> IList -> IEnumerable (paginated 50/page)
            auto decodeBoxedOrRef = [&](Il2CppObject* item, MemberEntry& outTmp) {
                if (!item) {
                    DecodeValueIntoMember(api, nullptr, nullptr, 0, true, nullptr, outTmp);
                    return;
                }
                auto* eCls = seh::ObjectGetClass(api, item);
                if (eCls && api.il2cpp_class_is_valuetype(eCls)) {
                    if (!IsBlittableValueType(api, eCls)) {
                        DecodeValueIntoMember(api, eCls, nullptr, 0, false, item, outTmp);
                        return;
                    }
                    uint32_t al = 0;
                    const int32_t sz = api.il2cpp_class_value_size(eCls, &al);
                    if (sz > 0 && sz <= kMaxValueTypeSize) {
                        std::vector<uint8_t> b(static_cast<size_t>(sz));
                        if (seh::UnboxCopy(api, item, b.data(), b.size())) {
                            DecodeValueIntoMember(api, eCls, b.data(), b.size(), false, item, outTmp);
                            return;
                        }
                    }
                    outTmp.displayValue = ClassFullName(api, eCls);
                } else {
                    DecodeValueIntoMember(api, eCls, nullptr, 0, true, item, outTmp);
                }
            };

            if (!skipCollections && api.il2cpp_class_get_element_class(cls) != nullptr &&
                api.v1.il2cpp_class_get_parent(cls) &&
                std::strcmp(api.il2cpp_class_get_name(api.v1.il2cpp_class_get_parent(cls)), "Array") == 0) {
                snap->isArrayLike = true;
                snap->collectionKind = "array";
                const uint32_t alen = api.v1.il2cpp_array_length(obj);
                snap->arrayLength = static_cast<int32_t>(alen);
                snap->arrayPage = arrayPage;
                auto* elemCls = api.il2cpp_class_get_element_class(cls);
                snap->arrayElemType = elemCls ? ClassFullName(api, elemCls) : "";
                const bool elemIsVal = elemCls && api.il2cpp_class_is_valuetype(elemCls);
                const size_t base = ArrayElemBase(api);
                uint32_t align = 0;
                const int32_t elemSize = elemIsVal ? api.il2cpp_class_value_size(elemCls, &align) : static_cast<int32_t>(sizeof(void*));
                snap->arrayCanWrite = (base > 0 && elemSize > 0 && (!elemIsVal || elemSize <= 512));
                const size_t startIdx = arrayPage * kArrayPageSize;
                const size_t endIdx = std::min<size_t>(alen, startIdx + kArrayPageSize);
                size_t curIdx = startIdx;
                if (continueCollectionPage) {
                    if (auto* cache = FindCollectionPageCache(tabId, objId);
                        cache && cache->kind == "array" && cache->page == arrayPage && !cache->pageComplete &&
                        cache->cursorIndex >= startIdx && cache->cursorIndex <= endIdx) {
                        snap->arrayElements = cache->entries;
                        curIdx = cache->cursorIndex;
                    } else {
                        EraseCollectionPageCache(tabId, objId);
                    }
                } else {
                    EraseCollectionPageCache(tabId, objId);
                }
                const auto arrDeadline = ComputeBoundedDeadline(inspectDeadline, std::chrono::milliseconds(6));
                size_t stepCount = 0;
                bool timedOut = false;
                for (; curIdx < endIdx && base > 0 && elemSize > 0; ++curIdx) {
                    if ((stepCount++ & 31u) == 0u && std::chrono::steady_clock::now() >= arrDeadline) {
                        timedOut = true;
                        break;
                    }
                    ArrayElemEntry ae{};
                    ae.index = static_cast<int32_t>(curIdx);
                    MemberEntry tmp{};
                    if (!elemIsVal) {
                        Il2CppObject* eObj = nullptr;
                        ArrayReadRef(api, obj, static_cast<uint32_t>(curIdx), &eObj);
                        DecodeValueIntoMember(api, elemCls, nullptr, 0, true, eObj, tmp);
                        ae.valueObjId = (eObj && tmp.kind == ValueKind::String) ? TrackObject(api, eObj, false) : 0;
                        ae.canWrite = true;
                    } else if (elemSize <= 512) {
                        if (!IsBlittableValueType(api, elemCls)) {
                            Il2CppObject* boxedElem = nullptr;
                            int32_t idx32 = static_cast<int32_t>(curIdx);
                            void* gargs[]{&idx32};
                            if (meta.mArrayGetValue && seh::InvokeVirtual(api, meta.mArrayGetValue, obj, gargs, &boxedElem) && boxedElem) {
                                DecodeValueIntoMember(api, elemCls, nullptr, 0, false, boxedElem, tmp);
                            } else {
                                tmp.displayValue = ClassFullName(api, elemCls);
                            }
                        } else {
                            std::vector<uint8_t> buf(static_cast<size_t>(elemSize));
                            if (seh::ReadRaw(reinterpret_cast<uintptr_t>(obj) + base + curIdx * static_cast<size_t>(elemSize),
                                             buf.data(), buf.size())) {
                                DecodeValueIntoMember(api, elemCls, buf.data(), buf.size(), false, nullptr, tmp);
                            }
                        }
                        ae.canWrite = CanWriteValueClass(api, elemCls);
                    }
                    ae.kind = tmp.kind;
                    ae.displayValue = std::move(tmp.displayValue);
                    ae.editText = std::move(tmp.editText);
                    ae.refObjId = tmp.refObjId;
                    ae.refLabel = std::move(tmp.refLabel);
                    snap->arrayElements.push_back(std::move(ae));
                }
                snap->arrayTruncated = timedOut;
                snap->arrayCanContinue = timedOut;
                snap->arrayHasNextPage = !timedOut && (endIdx < alen);
                snap->arrayHasMore = snap->arrayCanContinue || snap->arrayHasNextPage;
                if (timedOut) {
                    auto& cache = UpsertCollectionPageCache(tabId, objId);
                    if (cache.enumeratorObjId) { UnpinSnapshotRef(cache.enumeratorObjId); cache.enumeratorObjId = 0; }
                    cache.kind = "array";
                    cache.page = arrayPage;
                    cache.cursorIndex = curIdx;
                    cache.observedCount = static_cast<int32_t>(alen);
                    cache.pageComplete = false;
                    cache.reachedEnd = false;
                    cache.enumeratorAtCurrent = false;
                    cache.entries = snap->arrayElements;
                } else {
                    EraseCollectionPageCache(tabId, objId);
                }
            } else if (!skipCollections && meta.clsIDictionary && meta.mIDictGetEnumerator && meta.mIEnumMoveNext &&
                       meta.mIDictEnumGetKey && meta.mIDictEnumGetValue &&
                       api.v1.il2cpp_class_is_assignable_from(meta.clsIDictionary, cls)) {
                int32_t cnt = -1;
                if (meta.clsICollection && meta.mICollectionGetCount) {
                    Il2CppObject* cntBox = nullptr;
                    if (seh::InvokeVirtual(api, meta.mICollectionGetCount, obj, nullptr, &cntBox) && cntBox) {
                        seh::UnboxCopy(api, cntBox, &cnt, sizeof(cnt));
                    }
                }
                bool isReadOnly = false;
                if (meta.mIDictGetIsReadOnly) {
                    uint8_t ro = 0;
                    Il2CppObject* rob = nullptr;
                    if (seh::InvokeVirtual(api, meta.mIDictGetIsReadOnly, obj, nullptr, &rob) && rob &&
                        seh::UnboxCopy(api, rob, &ro, 1)) {
                        isReadOnly = (ro != 0);
                    }
                }
                snap->isArrayLike = true;
                snap->isDictionary = true;
                snap->collectionKind = "dictionary";
                snap->arrayCanWrite = (!isReadOnly && meta.mIDictSetItem != nullptr);
                snap->arrayLength = cnt;
                snap->arrayPage = arrayPage;
                const size_t startIdx = arrayPage * kArrayPageSize;
                const size_t endIdx = startIdx + kArrayPageSize;

                Il2CppObject* dictEnum = nullptr;
                uint64_t reusedEnumObjId = 0;
                size_t idx = 0;
                bool atCurrent = false;
                bool usedCachedEnum = false;
                bool invalidated = false;

                auto* existingCache = FindCollectionPageCache(tabId, objId);
                const bool canResumeSame = continueCollectionPage && existingCache &&
                    existingCache->kind == "dictionary" && existingCache->page == arrayPage &&
                    !existingCache->pageComplete && existingCache->enumeratorObjId != 0;
                const bool canAdvanceNext = !continueCollectionPage && existingCache &&
                    existingCache->kind == "dictionary" && existingCache->page + 1 == arrayPage &&
                    existingCache->pageComplete && !existingCache->reachedEnd &&
                    existingCache->enumeratorObjId != 0;

                if (canResumeSame || canAdvanceNext) {
                    if (cnt >= 0 && existingCache->observedCount >= 0 && cnt != existingCache->observedCount) {
                        invalidated = true;
                    } else {
                        dictEnum = ResolveObject(api, existingCache->enumeratorObjId);
                        if (!dictEnum) {
                            invalidated = true;
                        } else {
                            reusedEnumObjId = existingCache->enumeratorObjId;
                            idx = existingCache->cursorIndex;
                            atCurrent = existingCache->enumeratorAtCurrent;
                            if (canResumeSame) snap->arrayElements = existingCache->entries;
                            usedCachedEnum = true;
                        }
                    }
                } else {
                    EraseCollectionPageCache(tabId, objId);
                    seh::InvokeVirtual(api, meta.mIDictGetEnumerator, obj, nullptr, &dictEnum);
                }

                if (invalidated) {
                    EraseCollectionPageCache(tabId, objId);
                    snap->arrayInvalidated = true;
                    snap->arrayTruncated = false;
                    snap->arrayCanContinue = false;
                    snap->arrayHasNextPage = false;
                    snap->arrayHasMore = false;
                    RecordError(snap->lastError, InspectorErrorCode::CollectionInvalidated,
                                "Collection was modified during pagination; reload to restart");
                    snap->lastErrorCode = InspectorErrorCode::CollectionInvalidated;
                } else if (dictEnum) {
                    bool reachedEnd = false;
                    bool timedOut = false;
                    bool hitLimit = false;
                    bool hasNextPage = false;
                    size_t stepCount = 0;
                    const auto collDeadline = ComputeBoundedDeadline(inspectDeadline, std::chrono::milliseconds(6));
                    while (idx < endIdx) {
                        if (idx >= 16384) { hitLimit = true; break; }
                        if ((stepCount++ & 31u) == 0u && std::chrono::steady_clock::now() >= collDeadline) {
                            timedOut = true;
                            break;
                        }
                        if (!atCurrent) {
                            uint8_t moved = 0;
                            Il2CppObject* mb = nullptr;
                            if (!seh::InvokeVirtual(api, meta.mIEnumMoveNext, dictEnum, nullptr, &mb) || !mb ||
                                !seh::UnboxCopy(api, mb, &moved, 1)) {
                                invalidated = true;
                                break;
                            }
                            if (!moved) {
                                reachedEnd = true;
                                break;
                            }
                            atCurrent = true;
                        }
                        if (idx >= startIdx) {
                            Il2CppObject* kObj = nullptr;
                            Il2CppObject* vObj = nullptr;
                            const bool kOk = seh::InvokeVirtual(api, meta.mIDictEnumGetKey, dictEnum, nullptr, &kObj);
                            const bool vOk = kOk && seh::InvokeVirtual(api, meta.mIDictEnumGetValue, dictEnum, nullptr, &vObj);
                            if ((!kOk || !vOk) && usedCachedEnum) {
                                invalidated = true;
                                break;
                            }
                            ArrayElemEntry ae{};
                            ae.index = static_cast<int32_t>(idx);
                            if (!kOk) {
                                // O-H1: Never synthesize "null" keyEditText or allow writes when get_Key failed.
                                ae.keyDisplay = "<key read error>";
                                ae.keyEditText.clear();
                                ae.keyRefObjId = 0;
                                ae.displayValue = "<error>";
                                ae.editText.clear();
                                ae.canWrite = false;
                                if (snap->lastError.empty()) {
                                    RecordError(snap->lastError, InspectorErrorCode::CollectionReadFailed,
                                                "IDictionaryEnumerator.get_Key failed");
                                    snap->lastErrorCode = InspectorErrorCode::CollectionReadFailed;
                                }
                            } else {
                                MemberEntry kTmp{};
                                decodeBoxedOrRef(kObj, kTmp);
                                ae.keyDisplay = std::move(kTmp.displayValue);
                                ae.keyEditText = std::move(kTmp.editText);
                                // H3: Always track boxed/ref key object for exact dictionary identity,
                                // while keeping UI click navigation restricted to actual ref/struct keys.
                                ae.keyRefObjId = kObj ? TrackObject(api, kObj, false) : 0;
                                ae.keyIsNavigable = (kTmp.refObjId != 0);
                                ae.keyRefLabel = std::move(kTmp.refLabel);
                                if (!vOk) {
                                    ae.displayValue = "<value read error>";
                                    ae.editText.clear();
                                    ae.canWrite = false;
                                    if (snap->lastError.empty()) {
                                        RecordError(snap->lastError, InspectorErrorCode::CollectionReadFailed,
                                                    "IDictionaryEnumerator.get_Value failed");
                                        snap->lastErrorCode = InspectorErrorCode::CollectionReadFailed;
                                    }
                                } else {
                                    MemberEntry vTmp{};
                                    decodeBoxedOrRef(vObj, vTmp);
                                    ae.kind = vTmp.kind;
                                    ae.displayValue = std::move(vTmp.displayValue);
                                    ae.editText = std::move(vTmp.editText);
                                    ae.refObjId = vTmp.refObjId;
                                    ae.refLabel = std::move(vTmp.refLabel);
                                    ae.canWrite = snap->arrayCanWrite && (!kObj || ae.keyRefObjId != 0);
                                }
                            }
                            snap->arrayElements.push_back(std::move(ae));
                        }
                        ++idx;
                        atCurrent = false;
                    }

                    if (!invalidated && !timedOut && !reachedEnd && !hitLimit && idx == endIdx) {
                        if (cnt >= 0) {
                            hasNextPage = (endIdx < static_cast<size_t>(cnt));
                        } else {
                            uint8_t moved = 0;
                            Il2CppObject* mb = nullptr;
                            if (!seh::InvokeVirtual(api, meta.mIEnumMoveNext, dictEnum, nullptr, &mb) || !mb ||
                                !seh::UnboxCopy(api, mb, &moved, 1)) {
                                invalidated = true;
                            } else if (moved) {
                                hasNextPage = true;
                                atCurrent = true;
                            } else {
                                reachedEnd = true;
                            }
                        }
                    }

                    if (invalidated) {
                        EraseCollectionPageCache(tabId, objId);
                        snap->arrayInvalidated = true;
                        snap->arrayTruncated = false;
                        snap->arrayCanContinue = false;
                        snap->arrayHasNextPage = false;
                        snap->arrayHasMore = false;
                        RecordError(snap->lastError, InspectorErrorCode::CollectionInvalidated,
                                    "Collection was modified during pagination; reload to restart");
                        snap->lastErrorCode = InspectorErrorCode::CollectionInvalidated;
                    } else if (timedOut) {
                        snap->arrayTruncated = true;
                        snap->arrayCanContinue = true;
                        snap->arrayHasNextPage = false;
                        snap->arrayHasMore = true;
                        uint64_t enumId = reusedEnumObjId ? reusedEnumObjId : TrackObject(api, dictEnum, false);
                        if (enumId != 0) {
                            auto& cache = UpsertCollectionPageCache(tabId, objId);
                            if (cache.enumeratorObjId != enumId) {
                                if (cache.enumeratorObjId) UnpinSnapshotRef(cache.enumeratorObjId);
                                PinSnapshotRef(enumId);
                                cache.enumeratorObjId = enumId;
                            }
                            cache.kind = "dictionary";
                            cache.page = arrayPage;
                            cache.cursorIndex = idx;
                            cache.observedCount = cnt;
                            cache.pageComplete = false;
                            cache.reachedEnd = false;
                            cache.enumeratorAtCurrent = atCurrent;
                            cache.entries = snap->arrayElements;
                        } else {
                            EraseCollectionPageCache(tabId, objId);
                        }
                    } else {
                        // O-M4: Report arrayTruncated=true when stopped by the hard 16384 enumeration cap.
                        snap->arrayTruncated = hitLimit;
                        snap->arrayCanContinue = false;
                        snap->arrayHasNextPage = !reachedEnd && !hitLimit && (hasNextPage || (cnt >= 0 && endIdx < static_cast<size_t>(cnt)));
                        snap->arrayHasMore = snap->arrayHasNextPage;
                        if (snap->arrayLength < 0 && reachedEnd) snap->arrayLength = static_cast<int32_t>(idx);
                        if (snap->arrayHasNextPage) {
                            uint64_t enumId = reusedEnumObjId ? reusedEnumObjId : TrackObject(api, dictEnum, false);
                            if (enumId != 0) {
                                auto& cache = UpsertCollectionPageCache(tabId, objId);
                                if (cache.enumeratorObjId != enumId) {
                                    if (cache.enumeratorObjId) UnpinSnapshotRef(cache.enumeratorObjId);
                                    PinSnapshotRef(enumId);
                                    cache.enumeratorObjId = enumId;
                                }
                                cache.kind = "dictionary";
                                cache.page = arrayPage;
                                cache.cursorIndex = idx;
                                cache.observedCount = cnt;
                                cache.pageComplete = true;
                                cache.reachedEnd = false;
                                cache.enumeratorAtCurrent = atCurrent;
                                cache.entries.clear();
                            } else {
                                EraseCollectionPageCache(tabId, objId);
                            }
                        } else {
                            EraseCollectionPageCache(tabId, objId);
                        }
                    }
                } else {
                    snap->isArrayLike = false;
                    snap->isDictionary = false;
                    snap->collectionKind.clear();
                }
            } else if (!skipCollections && meta.clsIList && meta.clsICollection && meta.mICollectionGetCount && meta.mIListGetItem &&
                       api.v1.il2cpp_class_is_assignable_from(meta.clsIList, cls)) {
                int32_t cnt = 0;
                Il2CppObject* cntBox = nullptr;
                if (seh::InvokeVirtual(api, meta.mICollectionGetCount, obj, nullptr, &cntBox) &&
                    cntBox && seh::UnboxCopy(api, cntBox, &cnt, sizeof(cnt)) && cnt >= 0) {
                    snap->isArrayLike = true;
                    snap->collectionKind = "list";
                    snap->arrayCanWrite = (meta.mIListSetItem != nullptr);
                    snap->arrayLength = cnt;
                    snap->arrayPage = arrayPage;
                    const size_t startIdx = arrayPage * kArrayPageSize;
                    const size_t endIdx = std::min<size_t>(static_cast<size_t>(cnt), startIdx + kArrayPageSize);
                    size_t idx = startIdx;
                    bool invalidated = false;
                    std::vector<ListAnchor> pendingVerifyAnchors;
                    std::vector<ListAnchor> verifiedAnchors;
                    bool spannedFrames = false;
                    auto unpinAnchorList = [&](std::vector<ListAnchor>& list) {
                        for (const auto& anc : list) {
                            if (anc.value.refObjId) UnpinSnapshotRef(anc.value.refObjId);
                        }
                        list.clear();
                    };
                    if (continueCollectionPage) {
                        if (auto* cache = FindCollectionPageCache(tabId, objId);
                            cache && cache->kind == "list" && cache->page == arrayPage && !cache->pageComplete) {
                            // H1: Verify count unchanged immediately and restore both pending and previously verified anchors
                            // so no consistency evidence is dropped across verification pauses.
                            const bool structChanged = (cache->observedCount >= 0 && cnt != cache->observedCount) ||
                                                       (cache->cursorIndex < startIdx || cache->cursorIndex > endIdx) ||
                                                       (cache->listVerifyAnchors.empty() && cache->listVerifiedAnchors.empty());
                            if (structChanged) {
                                invalidated = true;
                                EraseCollectionPageCache(tabId, objId);
                            } else {
                                snap->arrayElements = cache->entries;
                                idx = cache->cursorIndex;
                                pendingVerifyAnchors = std::move(cache->listVerifyAnchors);
                                cache->listVerifyAnchors.clear();
                                verifiedAnchors = std::move(cache->listVerifiedAnchors);
                                cache->listVerifiedAnchors.clear();
                                spannedFrames = cache->listVerifySpannedFrames;
                                cache->listVerifySpannedFrames = false;
                            }
                        } else {
                            EraseCollectionPageCache(tabId, objId);
                        }
                    } else {
                        EraseCollectionPageCache(tabId, objId);
                    }
                    if (!invalidated) {
                        const auto listDeadline = ComputeBoundedDeadline(inspectDeadline, std::chrono::milliseconds(6));
                        size_t stepCount = 0;
                        bool timedOut = false;
                        // H2: Capture every element read in this batch (at most kArrayPageSize = 50)
                        // directly from the already-fetched elem without extra get_Item calls.
                        std::vector<ListAnchor> newlyReadAnchors;
                        std::vector<ListAnchor> thisFrameVerified;
                        for (; idx < endIdx; ++idx) {
                            if ((stepCount++ & 31u) == 0u && std::chrono::steady_clock::now() >= listDeadline) {
                                timedOut = true;
                                break;
                            }
                            int32_t i = static_cast<int32_t>(idx);
                            void* iargs[]{&i};
                            Il2CppObject* elem = nullptr;
                            ArrayElemEntry ae{};
                            ae.index = i;
                            ListAnchor anc{};
                            anc.index = i;
                            if (seh::InvokeVirtual(api, meta.mIListGetItem, obj, iargs, &elem)) {
                                MemberEntry tmp{};
                                decodeBoxedOrRef(elem, tmp);
                                ae.canWrite = snap->arrayCanWrite;
                                ae.kind = tmp.kind;
                                ae.displayValue = std::move(tmp.displayValue);
                                ae.editText = std::move(tmp.editText);
                                ae.refObjId = tmp.refObjId;
                                ae.valueObjId = (elem && tmp.kind == ValueKind::String) ? TrackObject(api, elem, false) : 0;
                                ae.refLabel = std::move(tmp.refLabel);
                                CaptureBoxedObjectAsLossless(api, elem, anc.value);
                            } else {
                                ae.displayValue = "<error>";
                            }
                            if (anc.value.refObjId) PinSnapshotRef(anc.value.refObjId);
                            newlyReadAnchors.push_back(std::move(anc));
                            snap->arrayElements.push_back(std::move(ae));
                        }
                        // H1: Verify pending cached elements under listDeadline without discarding verified anchors.
                        if (!timedOut && !pendingVerifyAnchors.empty()) {
                            size_t vStep = 0;
                            while (!pendingVerifyAnchors.empty()) {
                                if ((vStep++ & 15u) == 0u && std::chrono::steady_clock::now() >= listDeadline) {
                                    timedOut = true;
                                    spannedFrames = true;
                                    break;
                                }
                                const auto& va = pendingVerifyAnchors.back();
                                if (va.index < 0 || va.index >= cnt || !va.value.valid) {
                                    invalidated = true;
                                    break;
                                }
                                int32_t vIdx = va.index;
                                void* vargs[]{&vIdx};
                                Il2CppObject* curElem = nullptr;
                                if (!seh::InvokeVirtual(api, meta.mIListGetItem, obj, vargs, &curElem) ||
                                    CompareLosslessValue(api, curElem, va.value) != ValueCompareResult::Match) {
                                    invalidated = true;
                                    break;
                                }
                                thisFrameVerified.push_back(std::move(pendingVerifyAnchors.back()));
                                pendingVerifyAnchors.pop_back();
                            }
                        }
                        // H1: If verification spanned earlier frames, re-verify earlier-frame anchors within remaining
                        // budget for a true same-frame consistency proof; if budget cannot fit them, degrade cleanly
                        // to a non-writable historical snapshot instead of looping or claiming full verification.
                        bool unverifiedHistorical = false;
                        if (!invalidated && !timedOut && spannedFrames && !verifiedAnchors.empty()) {
                            size_t rvStep = 0;
                            for (const auto& va : verifiedAnchors) {
                                if ((rvStep++ & 15u) == 0u && std::chrono::steady_clock::now() >= listDeadline) {
                                    unverifiedHistorical = true;
                                    break;
                                }
                                if (va.index < 0 || va.index >= cnt || !va.value.valid) {
                                    invalidated = true;
                                    break;
                                }
                                int32_t vIdx = va.index;
                                void* vargs[]{&vIdx};
                                Il2CppObject* curElem = nullptr;
                                if (!seh::InvokeVirtual(api, meta.mIListGetItem, obj, vargs, &curElem) ||
                                    CompareLosslessValue(api, curElem, va.value) != ValueCompareResult::Match) {
                                    invalidated = true;
                                    break;
                                }
                            }
                        }
                        if (invalidated) {
                            unpinAnchorList(pendingVerifyAnchors);
                            unpinAnchorList(verifiedAnchors);
                            unpinAnchorList(thisFrameVerified);
                            unpinAnchorList(newlyReadAnchors);
                            snap->arrayElements.clear();
                            EraseCollectionPageCache(tabId, objId);
                        } else if (timedOut) {
                            snap->arrayTruncated = true;
                            snap->arrayCanContinue = true;
                            snap->arrayHasNextPage = false;
                            snap->arrayHasMore = true;
                            auto& cache = UpsertCollectionPageCache(tabId, objId);
                            UnpinCollectionPageCache(cache);
                            cache.kind = "list";
                            cache.page = arrayPage;
                            cache.cursorIndex = idx;
                            cache.observedCount = cnt;
                            cache.pageComplete = false;
                            cache.reachedEnd = false;
                            cache.enumeratorAtCurrent = false;
                            // Preserve element canWrite flags for the completed page, but mark the
                            // incomplete/unverified partial snapshot returned now as non-writable.
                            cache.entries = snap->arrayElements;
                            for (auto& ae : snap->arrayElements) ae.canWrite = false;
                            cache.listVerifyAnchors = std::move(pendingVerifyAnchors);
                            for (auto& anc : newlyReadAnchors) {
                                cache.listVerifyAnchors.push_back(std::move(anc));
                            }
                            newlyReadAnchors.clear();
                            cache.listVerifiedAnchors = std::move(verifiedAnchors);
                            for (auto& anc : thisFrameVerified) {
                                cache.listVerifiedAnchors.push_back(std::move(anc));
                            }
                            thisFrameVerified.clear();
                            cache.listVerifySpannedFrames = spannedFrames || !cache.listVerifiedAnchors.empty();
                        } else if (unverifiedHistorical) {
                            unpinAnchorList(pendingVerifyAnchors);
                            unpinAnchorList(verifiedAnchors);
                            unpinAnchorList(thisFrameVerified);
                            unpinAnchorList(newlyReadAnchors);
                            for (auto& ae : snap->arrayElements) ae.canWrite = false;
                            snap->arrayTruncated = true;
                            snap->arrayCanContinue = false;
                            snap->arrayHasNextPage = (endIdx < static_cast<size_t>(cnt));
                            snap->arrayHasMore = snap->arrayHasNextPage;
                            EraseCollectionPageCache(tabId, objId);
                            RecordError(snap->lastError, InspectorErrorCode::CollectionUnverifiedSnapshot,
                                        "List verification spanned multiple frames; displaying read-only snapshot");
                            snap->lastErrorCode = InspectorErrorCode::CollectionUnverifiedSnapshot;
                        } else {
                            unpinAnchorList(pendingVerifyAnchors);
                            unpinAnchorList(verifiedAnchors);
                            unpinAnchorList(thisFrameVerified);
                            unpinAnchorList(newlyReadAnchors);
                            snap->arrayTruncated = false;
                            snap->arrayCanContinue = false;
                            snap->arrayHasNextPage = (endIdx < static_cast<size_t>(cnt));
                            snap->arrayHasMore = snap->arrayHasNextPage;
                            EraseCollectionPageCache(tabId, objId);
                        }
                    }
                    if (invalidated) {
                        unpinAnchorList(pendingVerifyAnchors);
                        unpinAnchorList(verifiedAnchors);
                        snap->arrayInvalidated = true;
                        snap->arrayTruncated = false;
                        snap->arrayCanContinue = false;
                        snap->arrayHasNextPage = false;
                        snap->arrayHasMore = false;
                        RecordError(snap->lastError, InspectorErrorCode::CollectionInvalidated,
                                    "Collection was modified during pagination; reload to restart");
                        snap->lastErrorCode = InspectorErrorCode::CollectionInvalidated;
                    }
                }
            } else if (!skipCollections && meta.clsIEnumerable && meta.mIEnumGetEnumerator && meta.mIEnumMoveNext && meta.mIEnumGetCurrent &&
                       cls != meta.clsString &&
                       !(meta.clsTransform && api.v1.il2cpp_class_is_assignable_from(meta.clsTransform, cls)) &&
                       api.v1.il2cpp_class_is_assignable_from(meta.clsIEnumerable, cls)) {
                int32_t cnt = -1;
                if (meta.clsICollection && meta.mICollectionGetCount &&
                    api.v1.il2cpp_class_is_assignable_from(meta.clsICollection, cls)) {
                    Il2CppObject* cntBox = nullptr;
                    if (seh::InvokeVirtual(api, meta.mICollectionGetCount, obj, nullptr, &cntBox) && cntBox) {
                        seh::UnboxCopy(api, cntBox, &cnt, sizeof(cnt));
                    }
                }
                snap->isArrayLike = true;
                snap->collectionKind = "enumerable";
                snap->arrayCanWrite = false;
                snap->arrayLength = cnt;
                snap->arrayPage = arrayPage;
                const size_t startIdx = arrayPage * kArrayPageSize;
                const size_t endIdx = startIdx + kArrayPageSize;

                Il2CppObject* enumerator = nullptr;
                uint64_t reusedEnumObjId = 0;
                size_t idx = 0;
                bool atCurrent = false;
                bool usedCachedEnum = false;
                bool invalidated = false;

                auto* existingCache = FindCollectionPageCache(tabId, objId);
                const bool canResumeSame = continueCollectionPage && existingCache &&
                    existingCache->kind == "enumerable" && existingCache->page == arrayPage &&
                    !existingCache->pageComplete && existingCache->enumeratorObjId != 0;
                const bool canAdvanceNext = !continueCollectionPage && existingCache &&
                    existingCache->kind == "enumerable" && existingCache->page + 1 == arrayPage &&
                    existingCache->pageComplete && !existingCache->reachedEnd &&
                    existingCache->enumeratorObjId != 0;

                if (canResumeSame || canAdvanceNext) {
                    if (cnt >= 0 && existingCache->observedCount >= 0 && cnt != existingCache->observedCount) {
                        invalidated = true;
                    } else {
                        enumerator = ResolveObject(api, existingCache->enumeratorObjId);
                        if (!enumerator) {
                            invalidated = true;
                        } else {
                            reusedEnumObjId = existingCache->enumeratorObjId;
                            idx = existingCache->cursorIndex;
                            atCurrent = existingCache->enumeratorAtCurrent;
                            if (canResumeSame) snap->arrayElements = existingCache->entries;
                            usedCachedEnum = true;
                        }
                    }
                } else {
                    EraseCollectionPageCache(tabId, objId);
                    seh::InvokeVirtual(api, meta.mIEnumGetEnumerator, obj, nullptr, &enumerator);
                }

                if (invalidated) {
                    EraseCollectionPageCache(tabId, objId);
                    snap->arrayInvalidated = true;
                    snap->arrayTruncated = false;
                    snap->arrayCanContinue = false;
                    snap->arrayHasNextPage = false;
                    snap->arrayHasMore = false;
                    RecordError(snap->lastError, InspectorErrorCode::CollectionInvalidated,
                                "Collection was modified during pagination; reload to restart");
                    snap->lastErrorCode = InspectorErrorCode::CollectionInvalidated;
                } else if (enumerator) {
                    bool reachedEnd = false;
                    bool timedOut = false;
                    bool hitLimit = false;
                    bool hasNextPage = false;
                    size_t stepCount = 0;
                    const auto enumDeadline = ComputeBoundedDeadline(inspectDeadline, std::chrono::milliseconds(6));
                    while (idx < endIdx) {
                        if (idx >= 16384) { hitLimit = true; break; }
                        if ((stepCount++ & 31u) == 0u && std::chrono::steady_clock::now() >= enumDeadline) {
                            timedOut = true;
                            break;
                        }
                        if (!atCurrent) {
                            uint8_t moved = 0;
                            Il2CppObject* mb = nullptr;
                            if (!seh::InvokeVirtual(api, meta.mIEnumMoveNext, enumerator, nullptr, &mb) || !mb ||
                                !seh::UnboxCopy(api, mb, &moved, 1)) {
                                invalidated = true;
                                break;
                            }
                            if (!moved) {
                                reachedEnd = true;
                                break;
                            }
                            atCurrent = true;
                        }
                        if (idx >= startIdx) {
                            Il2CppObject* elem = nullptr;
                            const bool curOk = seh::InvokeVirtual(api, meta.mIEnumGetCurrent, enumerator, nullptr, &elem);
                            if (!curOk && usedCachedEnum) {
                                invalidated = true;
                                break;
                            }
                            ArrayElemEntry ae{};
                            ae.index = static_cast<int32_t>(idx);
                            ae.canWrite = false;
                            if (!curOk) {
                                ae.displayValue = "<error>";
                            } else {
                                MemberEntry tmp{};
                                decodeBoxedOrRef(elem, tmp);
                                ae.kind = tmp.kind;
                                ae.displayValue = std::move(tmp.displayValue);
                                ae.editText = std::move(tmp.editText);
                                ae.refObjId = tmp.refObjId;
                                ae.refLabel = std::move(tmp.refLabel);
                            }
                            snap->arrayElements.push_back(std::move(ae));
                        }
                        ++idx;
                        atCurrent = false;
                    }

                    if (!invalidated && !timedOut && !reachedEnd && !hitLimit && idx == endIdx) {
                        if (cnt >= 0) {
                            hasNextPage = (endIdx < static_cast<size_t>(cnt));
                        } else {
                            uint8_t moved = 0;
                            Il2CppObject* mb = nullptr;
                            if (!seh::InvokeVirtual(api, meta.mIEnumMoveNext, enumerator, nullptr, &mb) || !mb ||
                                !seh::UnboxCopy(api, mb, &moved, 1)) {
                                invalidated = true;
                            } else if (moved) {
                                hasNextPage = true;
                                atCurrent = true;
                            } else {
                                reachedEnd = true;
                            }
                        }
                    }

                    if (invalidated) {
                        EraseCollectionPageCache(tabId, objId);
                        snap->arrayInvalidated = true;
                        snap->arrayTruncated = false;
                        snap->arrayCanContinue = false;
                        snap->arrayHasNextPage = false;
                        snap->arrayHasMore = false;
                        RecordError(snap->lastError, InspectorErrorCode::CollectionInvalidated,
                                    "Collection was modified during pagination; reload to restart");
                        snap->lastErrorCode = InspectorErrorCode::CollectionInvalidated;
                    } else if (timedOut) {
                        snap->arrayTruncated = true;
                        snap->arrayCanContinue = true;
                        snap->arrayHasNextPage = false;
                        snap->arrayHasMore = true;
                        uint64_t enumId = reusedEnumObjId ? reusedEnumObjId : TrackObject(api, enumerator, false);
                        if (enumId != 0) {
                            auto& cache = UpsertCollectionPageCache(tabId, objId);
                            if (cache.enumeratorObjId != enumId) {
                                if (cache.enumeratorObjId) UnpinSnapshotRef(cache.enumeratorObjId);
                                PinSnapshotRef(enumId);
                                cache.enumeratorObjId = enumId;
                            }
                            cache.kind = "enumerable";
                            cache.page = arrayPage;
                            cache.cursorIndex = idx;
                            cache.observedCount = cnt;
                            cache.pageComplete = false;
                            cache.reachedEnd = false;
                            cache.enumeratorAtCurrent = atCurrent;
                            cache.entries = snap->arrayElements;
                        } else {
                            EraseCollectionPageCache(tabId, objId);
                        }
                    } else {
                        // O-M4: Report arrayTruncated=true when stopped by the hard 16384 enumeration cap.
                        snap->arrayTruncated = hitLimit;
                        snap->arrayCanContinue = false;
                        snap->arrayHasNextPage = !reachedEnd && !hitLimit && (hasNextPage || (cnt >= 0 && endIdx < static_cast<size_t>(cnt)));
                        snap->arrayHasMore = snap->arrayHasNextPage;
                        if (snap->arrayLength < 0 && reachedEnd) snap->arrayLength = static_cast<int32_t>(idx);
                        if (snap->arrayHasNextPage) {
                            uint64_t enumId = reusedEnumObjId ? reusedEnumObjId : TrackObject(api, enumerator, false);
                            if (enumId != 0) {
                                auto& cache = UpsertCollectionPageCache(tabId, objId);
                                if (cache.enumeratorObjId != enumId) {
                                    if (cache.enumeratorObjId) UnpinSnapshotRef(cache.enumeratorObjId);
                                    PinSnapshotRef(enumId);
                                    cache.enumeratorObjId = enumId;
                                }
                                cache.kind = "enumerable";
                                cache.page = arrayPage;
                                cache.cursorIndex = idx;
                                cache.observedCount = cnt;
                                cache.pageComplete = true;
                                cache.reachedEnd = false;
                                cache.enumeratorAtCurrent = atCurrent;
                                cache.entries.clear();
                            } else {
                                EraseCollectionPageCache(tabId, objId);
                            }
                        } else {
                            EraseCollectionPageCache(tabId, objId);
                        }
                    }
                } else {
                    snap->isArrayLike = false;
                    snap->collectionKind.clear();
                }
            }
        }

        // Enumerate Fields + Properties + Methods across inheritance chain
        const auto backupMapIt = originalMembers.find(objId);
        std::unordered_set<std::string> seenProps;
        int depth = 0;

        Il2CppClass* cur = cls;
        for (; cur && depth < 16; cur = api.v1.il2cpp_class_get_parent(cur), ++depth) {
            if (std::chrono::steady_clock::now() >= inspectDeadline) {
                snap->membersTruncated = true;
                break;
            }
            const std::string declName = ClassFullName(api, cur);
            if (declName == "System.Object" && depth > 0) { cur = nullptr; break; }
            const bool inherited = (depth > 0);
            Il2CppObject* sysType = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(cur));

            // 1. Fields via System.Type.GetFields(BindingFlags) + native il2cpp_class_get_field_from_name
            if (sysType && meta.mTypeGetFields && meta.mMemberGetName) {
                uint32_t flags = kBindingAllDeclared;
                void* fargs[]{&flags};
                Il2CppObject* fieldsArr = nullptr;
                if (seh::InvokeVirtual(api, meta.mTypeGetFields, sysType, fargs, &fieldsArr) && fieldsArr) {
                    const uint32_t fLen = api.v1.il2cpp_array_length(fieldsArr);
                    if (fLen > 256u) {
                        snap->membersTruncated = true;
                        snap->membersHitHardLimit = true;
                    }
                    for (uint32_t i = 0; i < fLen && i < 256u; ++i) {
                        if ((i & 15u) == 0u && std::chrono::steady_clock::now() >= inspectDeadline) {
                            snap->membersTruncated = true;
                            break;
                        }
                        Il2CppObject* fi = nullptr;
                        if (!ArrayReadRef(api, fieldsArr, i, &fi) || !fi) {
                            snap->membersTruncated = true;
                            continue;
                        }
                        Il2CppObject* nameObj = nullptr;
                        if (!seh::InvokeVirtual(api, meta.mMemberGetName, fi, nullptr, &nameObj) || !nameObj) {
                            snap->membersTruncated = true;
                            continue;
                        }
                        std::string fname = ReadString(api, nameObj);
                        if (fname.empty()) {
                            snap->membersTruncated = true;
                            continue;
                        }

                        Il2CppField* nativeField = api.v1.il2cpp_class_get_field_from_name(cur, fname.c_str());
                        if (!nativeField) {
                            snap->membersTruncated = true;
                            continue;
                        }
                        const uint32_t fFlags = api.v1.il2cpp_field_get_flags(nativeField);
                        const bool isStatic = (fFlags & kFieldStatic) != 0;
                        const bool isLiteral = (fFlags & kFieldLiteral) != 0;
                        if (snap->isStaticClass && !isStatic) continue;

                        MemberEntry me{};
                        me.id = "F:" + declName + ":" + fname;
                        me.name = fname;
                        me.declaringType = declName;
                        me.isProperty = false;
                        me.isStatic = isStatic;
                        me.isPublic = (fFlags & 0x0007) == kFieldPublic;
                        me.isInherited = inherited;
                        me.fieldPtr = reinterpret_cast<uintptr_t>(nativeField);
                        me.declaringClassPtr = reinterpret_cast<uintptr_t>(cur);
                        me.hasBackup = backupMapIt != originalMembers.end() && backupMapIt->second.count(me.id) > 0;

                        const Il2CppType* fType = api.v1.il2cpp_field_get_type(nativeField);
                        me.typeName = TypeName(api, fType);
                        Il2CppClass* fCls = fType ? api.il2cpp_class_from_type(fType) : nullptr;

                        if (isLiteral) {
                            me.canRead = true;
                            me.canWrite = false;
                            if (meta.mFieldGetValue) {
                                void* gargs[]{nullptr};
                                Il2CppObject* boxed = nullptr;
                                if (seh::InvokeVirtual(api, meta.mFieldGetValue, fi, gargs, &boxed)) {
                                    if (!boxed) {
                                        DecodeValueIntoMember(api, fCls, nullptr, 0, true, nullptr, me);
                                    } else if (fCls && api.il2cpp_class_is_valuetype(fCls)) {
                                        if (!IsBlittableValueType(api, fCls)) {
                                            DecodeValueIntoMember(api, fCls, nullptr, 0, false, boxed, me);
                                        } else {
                                            uint32_t al = 0; int32_t sz = api.il2cpp_class_value_size(fCls, &al);
                                            if (sz > 0 && sz <= kMaxValueTypeSize) {
                                                std::vector<uint8_t> b(static_cast<size_t>(sz));
                                                if (seh::UnboxCopy(api, boxed, b.data(), b.size()))
                                                    DecodeValueIntoMember(api, fCls, b.data(), b.size(), false, boxed, me);
                                            }
                                        }
                                    } else {
                                        DecodeValueIntoMember(api, fCls, nullptr, 0, true, boxed, me);
                                    }
                                }
                            }
                        } else if (fCls && !api.il2cpp_class_is_valuetype(fCls)) {
                            Il2CppObject* refVal = nullptr;
                            const bool got = isStatic
                                ? seh::FieldStaticGetValue(api, nativeField, &refVal)
                                : (obj && seh::FieldGetValue(api, obj, nativeField, &refVal));
                            if (got) DecodeValueIntoMember(api, fCls, nullptr, 0, true, refVal, me);
                            else me.displayValue = "<read error>";
                            me.canWrite = (fCls == meta.clsString) || true;
                        } else if (fCls) {
                            if (!IsBlittableValueType(api, fCls)) {
                                // H7: Box non-blittable struct fields via managed FieldInfo.GetValue (never raw memcpy).
                                Il2CppObject* boxedVal = nullptr;
                                void* gargs[]{isStatic ? nullptr : obj};
                                if (meta.mFieldGetValue && (isStatic || obj) &&
                                    seh::InvokeVirtual(api, meta.mFieldGetValue, fi, gargs, &boxedVal) && boxedVal) {
                                    DecodeValueIntoMember(api, fCls, nullptr, 0, false, boxedVal, me);
                                } else {
                                    me.displayValue = "<non-blittable struct>";
                                }
                            } else {
                                uint32_t al = 0;
                                const int32_t sz = api.il2cpp_class_value_size(fCls, &al);
                                if (sz > 0 && sz <= kMaxValueTypeSize) {
                                    std::vector<uint8_t> buf(static_cast<size_t>(sz));
                                    const bool got = isStatic
                                        ? seh::FieldStaticGetValue(api, nativeField, buf.data())
                                        : (obj && seh::FieldGetValue(api, obj, nativeField, buf.data()));
                                    if (got) DecodeValueIntoMember(api, fCls, buf.data(), buf.size(), false, nullptr, me);
                                    else me.displayValue = "<read error>";
                                } else {
                                    me.displayValue = "<struct " + std::to_string(sz) + "B>";
                                }
                            }
                            me.canWrite = CanWriteValueClass(api, fCls);
                        }
                        if (isStatic && !meta.mFieldSetValue) me.canWrite = false;
                        if (fCls && api.il2cpp_class_is_enum(fCls)) {
                            bool enumInc = false;
                            bool enumCap = false;
                            snap->enumCatalog.try_emplace(me.typeName, GetEnumInfo(api, fCls, inspectDeadline, &enumInc, &enumCap));
                            if (enumInc) snap->membersTruncated = true;
                            if (enumCap) snap->membersHitHardLimit = true;
                        }
                        if (me.isBoxedValueType && me.refObjId != 0 && me.canWrite) {
                            structParents[me.refObjId] = {objId, staticClassPtr, me, snap->title + "." + me.name};
                        }
                        snap->members.push_back(std::move(me));
                    }
                } else {
                    snap->membersTruncated = true;
                }
            }

            // 2. Properties via get_*/set_* pairing from native il2cpp_class_get_methods
            // (100% metadata-safe even when System.Reflection PropertyInfo is stripped, AND gives direct native MethodInfo*!)
            struct PropPair {
                std::string name;
                const Il2CppMethod* getter{};
                const Il2CppMethod* setter{};
            };
            std::unordered_map<std::string, PropPair> propMap;
            std::vector<std::string> propOrder;
            bool mmetaIncomplete = false;
            bool mmetaHitCap = false;
            const auto& mmetaMap = GetClassMethodMeta(api, cur, inspectDeadline, &mmetaIncomplete, &mmetaHitCap);
            if (mmetaIncomplete) snap->membersTruncated = true;
            if (mmetaHitCap) snap->membersHitHardLimit = true;
            const bool canConstructHere = (depth == 0) && !IsClassAbstract(api, cur);
            bool sawZeroArgCtor = false;
            {
                void* iter = nullptr;
                size_t mStep = 0;
                while (const auto* m = api.v1.il2cpp_class_get_methods(cur, &iter)) {
                    if ((mStep++ & 31u) == 0u && std::chrono::steady_clock::now() >= inspectDeadline) {
                        snap->membersTruncated = true;
                        break;
                    }
                    const char* mnC = api.v1.il2cpp_method_get_name(m);
                    if (!mnC) continue;
                    std::string_view mn(mnC);
                    if (mn == ".cctor") continue;
                    const uint32_t mFlags = api.v1.il2cpp_method_get_flags(m, nullptr);
                    const bool isStatic = (mFlags & kMethodStatic) != 0;
                    const bool isSpecial = (mFlags & kMethodSpecialName) != 0;
                    const uint32_t pCount = api.v1.il2cpp_method_get_param_count(m);
                    const bool isCtor = (mn == ".ctor");

                    // Collect getter/setter properties (0-arg getter, 1-arg setter)
                    if (isSpecial && mn.size() > 4 && mn.substr(0, 4) == "get_" && pCount == 0 &&
                        (!snap->isStaticClass || isStatic)) {
                        std::string pname(mn.substr(4));
                        if (propMap.find(pname) == propMap.end()) propOrder.push_back(pname);
                        auto& pp = propMap[pname];
                        pp.name = pname;
                        pp.getter = m;
                    } else if (isSpecial && mn.size() > 4 && mn.substr(0, 4) == "set_" && pCount == 1 &&
                               (!snap->isStaticClass || isStatic)) {
                        const Il2CppType* sp0 = api.v1.il2cpp_method_get_param(m, 0);
                        // Skip internal Unity *_Injected(ref T) P/Invoke glue, which are not real C# properties
                        if (!sp0 || !api.il2cpp_type_is_byref(sp0)) {
                            std::string pname(mn.substr(4));
                            if (propMap.find(pname) == propMap.end()) propOrder.push_back(pname);
                            auto& pp = propMap[pname];
                            pp.name = pname;
                            pp.setter = m;
                        }
                    }

                    // Collect Methods & Constructors
                    if (isCtor) {
                        if (!canConstructHere) continue;
                        if (pCount == 0) sawZeroArgCtor = true;
                    } else if (snap->isStaticClass && !isStatic) {
                        continue;
                    }

                    const bool isIndexer = isSpecial && ((mn == "get_Item" && pCount >= 1) || (mn == "set_Item" && pCount >= 2));

                    MethodEntry me{};
                    me.name = std::string(mn);
                    me.declaringType = declName;
                    me.isStatic = isCtor ? true : isStatic;
                    me.isConstructor = isCtor;
                    me.isIndexer = isIndexer;
                    me.isPublic = (mFlags & 0x0007) == kMethodPublic;
                    me.isInherited = inherited;
                    me.isSpecial = !isCtor && !isIndexer &&
                                   (isSpecial || (mn.size() > 4 && (mn.substr(0, 4) == "get_" || mn.substr(0, 4) == "set_")));
                    me.returnType = isCtor ? declName : TypeName(api, api.v1.il2cpp_method_get_return_type(m));
                    me.methodPtr = reinterpret_cast<uintptr_t>(m);
                    me.declaringClassPtr = reinterpret_cast<uintptr_t>(cur);

                    std::vector<std::string> rawParamTypes;
                    rawParamTypes.reserve(pCount);
                    for (uint32_t p = 0; p < pCount; ++p) {
                        const Il2CppType* pt = api.v1.il2cpp_method_get_param(m, p);
                        const bool byRef = pt && api.il2cpp_type_is_byref(pt);
                        std::string ptn = TypeName(api, pt);
                        rawParamTypes.push_back(ptn);
                        if (pt) {
                            if (Il2CppClass* pCls = api.il2cpp_class_from_type(pt)) {
                                if (api.il2cpp_class_is_enum(pCls)) {
                                    bool enumInc = false;
                                    bool enumCap = false;
                                    snap->enumCatalog.try_emplace(ptn, GetEnumInfo(api, pCls, inspectDeadline, &enumInc, &enumCap));
                                    if (enumInc) snap->membersTruncated = true;
                                    if (enumCap) snap->membersHitHardLimit = true;
                                }
                            }
                        }
                        me.params.push_back({"arg" + std::to_string(p), std::move(ptn), byRef, false, false, {}});
                    }

                    // Merge cached System.Reflection parameter names, optional defaults, and generic args
                    const std::string lookupKey = BuildMethodLookupKey(mn, rawParamTypes);
                    if (auto mit = mmetaMap.find(lookupKey); mit != mmetaMap.end()) {
                        const auto& rm = mit->second;
                        me.isGeneric = rm.isGenericDef;
                        me.genericParamNames = rm.genericParamNames;
                        for (size_t p = 0; p < me.params.size() && p < rm.params.size(); ++p) {
                            me.params[p].name = rm.params[p].name;
                            me.params[p].isOut = rm.params[p].isOut;
                            me.params[p].isOptional = rm.params[p].isOptional;
                            me.params[p].defaultValue = rm.params[p].defaultValue;
                        }
                    }

                    std::string sig;
                    if (isCtor) {
                        sig = "new " + declName + "(";
                    } else {
                        sig = (isStatic ? "static " : "") + me.returnType + " " + me.name;
                        if (me.isGeneric && !me.genericParamNames.empty()) {
                            sig += "<";
                            for (size_t g = 0; g < me.genericParamNames.size(); ++g) {
                                if (g > 0) sig += ", ";
                                sig += me.genericParamNames[g];
                            }
                            sig += ">";
                        }
                        sig += "(";
                    }
                    for (uint32_t p = 0; p < pCount; ++p) {
                        const auto& pd = me.params[p];
                        if (p > 0) sig += ", ";
                        if (pd.isByRef) sig += (pd.isOut ? "out " : "ref ");
                        sig += pd.typeName;
                        if (!pd.name.empty()) {
                            sig += " ";
                            sig += pd.name;
                        }
                        if (pd.isOptional) {
                            sig += " = " + (pd.defaultValue.empty() ? "default" : pd.defaultValue);
                        }
                    }
                    sig += ")";
                    me.signature = std::move(sig);
                    me.id = declName + "::" + me.signature;
                    me.canInvoke = (pCount <= kMaxInvokeParams) && !IsBlacklistedMember(declName, mn);
                    snap->methods.push_back(std::move(me));
                }
            }
            // Structs always have an implicit parameterless default(T) constructor
            if (canConstructHere && api.il2cpp_class_is_valuetype(cur) && !api.il2cpp_class_is_enum(cur) && !sawZeroArgCtor) {
                MethodEntry defCtor{};
                defCtor.name = ".ctor";
                defCtor.declaringType = declName;
                defCtor.returnType = declName;
                defCtor.signature = "new " + declName + "() [default]";
                defCtor.id = declName + "::" + defCtor.signature;
                defCtor.isStatic = true;
                defCtor.isPublic = true;
                defCtor.isConstructor = true;
                defCtor.isSyntheticDefaultCtor = true;
                defCtor.canInvoke = true;
                defCtor.declaringClassPtr = reinterpret_cast<uintptr_t>(cur);
                snap->methods.push_back(std::move(defCtor));
            }

            // Skip known side-effecting Unity getters (Mesh/Material instancing getters!)
            static constexpr std::string_view kSkipAutoGetters[] = {
                "mesh", "material", "materials", "instanceId"
            };
            auto isSkippedAutoGetter = [](std::string_view n) noexcept {
                for (std::string_view s : kSkipAutoGetters) {
                    if (s == n) return true;
                }
                return false;
            };

            size_t propStep = 0;
            for (const auto& pname : propOrder) {
                if ((propStep++ & 15u) == 0u && std::chrono::steady_clock::now() >= inspectDeadline) {
                    snap->membersTruncated = true;
                    break;
                }
                if (seenProps.count(pname) > 0) continue;
                seenProps.insert(pname);
                auto pp = propMap[pname];
                if (!pp.getter && !pp.setter) continue;
                // H5: If derived class overrode only getter or only setter, inherit the missing
                // accessor from base classes ONLY when static-ness and property value type match.
                if (!pp.getter || !pp.setter) {
                    const std::string gName = "get_" + pname;
                    const std::string sName = "set_" + pname;
                    const Il2CppMethod* existingAccessor = pp.getter ? pp.getter : pp.setter;
                    const bool wantStatic = (api.v1.il2cpp_method_get_flags(existingAccessor, nullptr) & kMethodStatic) != 0;
                    const std::string wantType = pp.getter
                        ? TypeName(api, api.v1.il2cpp_method_get_return_type(pp.getter))
                        : TypeName(api, api.v1.il2cpp_method_get_param(pp.setter, 0));
                    for (Il2CppClass* base = api.v1.il2cpp_class_get_parent(cur); base; base = api.v1.il2cpp_class_get_parent(base)) {
                        if (!pp.getter && !wantType.empty()) {
                            if (const auto* bm = FindMethodBySig(api, base, gName.c_str(), {}, wantStatic ? 1 : 0, wantType.c_str())) {
                                pp.getter = bm;
                            }
                        }
                        if (!pp.setter && !wantType.empty()) {
                            if (const auto* bm = FindMethodBySig(api, base, sName.c_str(), {wantType.c_str()}, wantStatic ? 1 : 0, "System.Void")) {
                                pp.setter = bm;
                            }
                        }
                        if (pp.getter && pp.setter) break;
                    }
                }

                const Il2CppMethod* refMethod = pp.getter ? pp.getter : pp.setter;
                const uint32_t mFlags = api.v1.il2cpp_method_get_flags(refMethod, nullptr);
                const bool isStatic = (mFlags & kMethodStatic) != 0;

                MemberEntry me{};
                me.id = "P:" + declName + ":" + pname;
                me.name = pname;
                me.declaringType = declName;
                me.isProperty = true;
                me.isStatic = isStatic;
                me.isPublic = (mFlags & 0x0007) == kMethodPublic;
                me.isInherited = inherited;
                me.canRead = (pp.getter != nullptr);
                me.canWrite = (pp.setter != nullptr);
                me.fieldPtr = reinterpret_cast<uintptr_t>(pp.getter);
                me.declaringClassPtr = reinterpret_cast<uintptr_t>(pp.setter);
                me.hasBackup = backupMapIt != originalMembers.end() && backupMapIt->second.count(me.id) > 0;

                const Il2CppType* pType = pp.getter
                    ? api.v1.il2cpp_method_get_return_type(pp.getter)
                    : api.v1.il2cpp_method_get_param(pp.setter, 0);
                me.typeName = TypeName(api, pType);
                Il2CppClass* pCls = pType ? api.il2cpp_class_from_type(pType) : nullptr;
                if (pCls && api.il2cpp_class_is_enum(pCls)) {
                    bool enumInc = false;
                    bool enumCap = false;
                    snap->enumCatalog.try_emplace(me.typeName, GetEnumInfo(api, pCls, inspectDeadline, &enumInc, &enumCap));
                    if (enumInc) snap->membersTruncated = true;
                    if (enumCap) snap->membersHitHardLimit = true;
                }

                const bool blacklisted = IsBlacklistedMember(declName, pname);
                const bool forcedEval = forceEvalProps && (forceEvalProps->count(pname) > 0 || forceEvalProps->count(me.id) > 0 || forceEvalProps->count("*") > 0);
                if (blacklisted && !forcedEval) {
                    me.isBlacklisted = true;
                    me.isLazy = true;
                    me.kind = ClassifyValueClass(api, pCls);
                    me.displayValue = "<blacklisted>";
                } else if (((evalProperties && !isSkippedAutoGetter(pname)) || forcedEval) && pp.getter && (isStatic || obj != nullptr)) {
                    Il2CppObject* res = nullptr;
                    if (seh::InvokeVirtual(api, pp.getter, isStatic ? nullptr : obj, nullptr, &res)) {
                        if (pCls && api.il2cpp_class_is_valuetype(pCls)) {
                            if (res && !IsBlittableValueType(api, pCls)) {
                                DecodeValueIntoMember(api, pCls, nullptr, 0, false, res, me);
                            } else {
                                uint32_t al = 0;
                                const int32_t sz = api.il2cpp_class_value_size(pCls, &al);
                                if (res && sz > 0 && sz <= kMaxValueTypeSize) {
                                    std::vector<uint8_t> buf(static_cast<size_t>(sz));
                                    if (seh::UnboxCopy(api, res, buf.data(), buf.size())) {
                                        DecodeValueIntoMember(api, pCls, buf.data(), buf.size(), false, res, me);
                                    }
                                } else {
                                    me.kind = ClassifyValueClass(api, pCls);
                                    me.displayValue = "<value>";
                                }
                            }
                        } else {
                            DecodeValueIntoMember(api, pCls, nullptr, 0, true, res, me);
                        }
                    } else {
                        me.kind = ClassifyValueClass(api, pCls);
                        me.displayValue = "<exception>";
                    }
                } else if (!pp.getter) {
                    me.kind = ClassifyValueClass(api, pCls);
                    me.displayValue = "<write-only>";
                } else {
                    me.isLazy = true;
                    me.kind = ClassifyValueClass(api, pCls);
                    me.displayValue = "<lazy>";
                }
                if (me.canWrite && pCls && !CanWriteValueClass(api, pCls)) {
                    me.canWrite = false;
                }
                if (me.isBoxedValueType && me.refObjId != 0 && me.canWrite) {
                    structParents[me.refObjId] = {objId, staticClassPtr, me, snap->title + "." + me.name};
                }
                snap->members.push_back(std::move(me));
            }
        }
        if (cur != nullptr && depth >= 16) {
            snap->membersTruncated = true;
            snap->membersHitHardLimit = true;
        }
        // M2: Count all backups belonging to this inspected target (members, collection items, transform, active state).
        snap->modifiedMemberCount = ObjectEditBackupCount(objId, staticClassPtr);
        snap->totalBackupCount = TotalEditBackupCount();
        return snap;
    }

    // ---------- Member Write & Lossless Backup/Restore ----------

    // M7: Format a LosslessValue with lossless round-trip representation (never rounded to "0").
    std::string FormatLosslessValue(const CabbirdIl2CppApiV2& api, const LosslessValue& val) const {
        if (!val.valid) return {};
        if (val.isRef) {
            if (val.isNullRef || val.refObjId == 0) return "null";
            Il2CppObject* obj = ResolveObject(api, val.refObjId);
            if (!obj) return "#" + std::to_string(val.refObjId);
            auto* cls = seh::ObjectGetClass(api, obj);
            if (cls == meta.clsString) return ReadString(api, obj);
            return "#" + std::to_string(val.refObjId);
        }
        if (val.isBoxedValueType) {
            return val.refObjId ? ("#" + std::to_string(val.refObjId)) : std::string{};
        }
        Il2CppClass* cls = val.valueCls;
        const uint8_t* raw = val.rawBytes.data();
        const size_t sz = val.rawBytes.size();
        if (!cls || !raw || sz == 0) return {};
        if (cls == meta.clsDouble && sz >= sizeof(double)) {
            double v{}; std::memcpy(&v, raw, sizeof(v));
            return FormatDoubleRoundTrip(v);
        }
        if (cls == meta.clsSingle && sz >= sizeof(float)) {
            float v{}; std::memcpy(&v, raw, sizeof(v));
            return FormatFloatRoundTrip(v);
        }
        if (cls == meta.clsVec2 && sz >= sizeof(UnityVec2)) {
            UnityVec2 v{}; std::memcpy(&v, raw, sizeof(v));
            return FormatFloatRoundTrip(v.x) + ", " + FormatFloatRoundTrip(v.y);
        }
        if (cls == meta.clsVec3 && sz >= sizeof(UnityVec3)) {
            UnityVec3 v{}; std::memcpy(&v, raw, sizeof(v));
            return FormatFloatRoundTrip(v.x) + ", " + FormatFloatRoundTrip(v.y) + ", " + FormatFloatRoundTrip(v.z);
        }
        if (cls == meta.clsVec4 && sz >= sizeof(UnityVec4)) {
            UnityVec4 v{}; std::memcpy(&v, raw, sizeof(v));
            return FormatFloatRoundTrip(v.x) + ", " + FormatFloatRoundTrip(v.y) + ", " +
                   FormatFloatRoundTrip(v.z) + ", " + FormatFloatRoundTrip(v.w);
        }
        if (cls == meta.clsQuat && sz >= sizeof(UnityQuat)) {
            UnityQuat v{}; std::memcpy(&v, raw, sizeof(v));
            return FormatFloatRoundTrip(v.x) + ", " + FormatFloatRoundTrip(v.y) + ", " +
                   FormatFloatRoundTrip(v.z) + ", " + FormatFloatRoundTrip(v.w);
        }
        if (cls == meta.clsColor && sz >= sizeof(UnityColor)) {
            UnityColor v{}; std::memcpy(&v, raw, sizeof(v));
            return FormatFloatRoundTrip(v.r) + ", " + FormatFloatRoundTrip(v.g) + ", " +
                   FormatFloatRoundTrip(v.b) + ", " + FormatFloatRoundTrip(v.a);
        }
        if (cls == meta.clsRect && sz >= sizeof(UnityRect)) {
            UnityRect v{}; std::memcpy(&v, raw, sizeof(v));
            return FormatFloatRoundTrip(v.x) + ", " + FormatFloatRoundTrip(v.y) + ", " +
                   FormatFloatRoundTrip(v.w) + ", " + FormatFloatRoundTrip(v.h);
        }
        if (cls == meta.clsBounds && sz >= sizeof(UnityBounds)) {
            UnityBounds v{}; std::memcpy(&v, raw, sizeof(v));
            return FormatFloatRoundTrip(v.center.x) + ", " + FormatFloatRoundTrip(v.center.y) + ", " +
                   FormatFloatRoundTrip(v.center.z) + ", " + FormatFloatRoundTrip(v.extents.x) + ", " +
                   FormatFloatRoundTrip(v.extents.y) + ", " + FormatFloatRoundTrip(v.extents.z);
        }
        if (cls == meta.clsBool && sz >= 1) return raw[0] ? "true" : "false";
        if (cls == meta.clsSByte && sz >= 1) { int8_t v{}; std::memcpy(&v, raw, 1); return std::to_string(v); }
        if (cls == meta.clsByte && sz >= 1) { uint8_t v{}; std::memcpy(&v, raw, 1); return std::to_string(v); }
        if (cls == meta.clsInt16 && sz >= 2) { int16_t v{}; std::memcpy(&v, raw, 2); return std::to_string(v); }
        if (cls == meta.clsUInt16 && sz >= 2) { uint16_t v{}; std::memcpy(&v, raw, 2); return std::to_string(v); }
        if (cls == meta.clsInt32 && sz >= 4) { int32_t v{}; std::memcpy(&v, raw, 4); return std::to_string(v); }
        if (cls == meta.clsUInt32 && sz >= 4) { uint32_t v{}; std::memcpy(&v, raw, 4); return std::to_string(v); }
        if (cls == meta.clsInt64 && sz >= 8) { int64_t v{}; std::memcpy(&v, raw, 8); return std::to_string(v); }
        if (cls == meta.clsUInt64 && sz >= 8) { uint64_t v{}; std::memcpy(&v, raw, 8); return std::to_string(v); }
        if (api.il2cpp_class_is_enum(cls)) {
            if (sz == 1) { int8_t v{}; std::memcpy(&v, raw, 1); return std::to_string(v); }
            if (sz == 2) { int16_t v{}; std::memcpy(&v, raw, 2); return std::to_string(v); }
            if (sz == 4) { int32_t v{}; std::memcpy(&v, raw, 4); return std::to_string(v); }
            if (sz >= 8) { int64_t v{}; std::memcpy(&v, raw, 8); return std::to_string(v); }
        }
        return {};
    }

    bool GetFieldBoxedViaReflection(const CabbirdIl2CppApiV2& api, Il2CppClass* declCls,
                                    std::string_view fieldName, Il2CppObject* instanceOrNull,
                                    Il2CppObject** outBoxed) {
        if (outBoxed) *outBoxed = nullptr;
        if (!declCls || !outBoxed || !meta.mTypeGetFields || !meta.mMemberGetName || !meta.mFieldGetValue) {
            return false;
        }
        Il2CppObject* sysType = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(declCls));
        if (!sysType) return false;
        uint32_t flags = kBindingAllDeclared;
        void* fargs[]{&flags};
        Il2CppObject* fieldsArr = nullptr;
        if (!seh::InvokeVirtual(api, meta.mTypeGetFields, sysType, fargs, &fieldsArr) || !fieldsArr) {
            return false;
        }
        const uint32_t fLen = api.v1.il2cpp_array_length(fieldsArr);
        for (uint32_t i = 0; i < fLen && i < 256; ++i) {
            Il2CppObject* fi = nullptr;
            if (!ArrayReadRef(api, fieldsArr, i, &fi) || !fi) continue;
            Il2CppObject* no = nullptr;
            if (seh::InvokeVirtual(api, meta.mMemberGetName, fi, nullptr, &no) && no &&
                ReadString(api, no) == fieldName) {
                void* gargs[]{instanceOrNull};
                Il2CppObject* boxed = nullptr;
                if (!seh::InvokeVirtual(api, meta.mFieldGetValue, fi, gargs, &boxed) || !boxed) {
                    return false;
                }
                *outBoxed = boxed;
                return true;
            }
        }
        return false;
    }

    bool SetFieldBoxedViaReflection(const CabbirdIl2CppApiV2& api, Il2CppClass* declCls,
                                    std::string_view fieldName, Il2CppObject* instanceOrNull,
                                    Il2CppObject* boxedVal) {
        if (!declCls || !meta.mTypeGetFields || !meta.mMemberGetName || !meta.mFieldSetValue) {
            return false;
        }
        Il2CppObject* sysType = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(declCls));
        if (!sysType) return false;
        uint32_t flags = kBindingAllDeclared;
        void* fargs[]{&flags};
        Il2CppObject* fieldsArr = nullptr;
        if (!seh::InvokeVirtual(api, meta.mTypeGetFields, sysType, fargs, &fieldsArr) || !fieldsArr) {
            return false;
        }
        const uint32_t fLen = api.v1.il2cpp_array_length(fieldsArr);
        for (uint32_t i = 0; i < fLen && i < 256; ++i) {
            Il2CppObject* fi = nullptr;
            if (!ArrayReadRef(api, fieldsArr, i, &fi) || !fi) continue;
            Il2CppObject* no = nullptr;
            if (seh::InvokeVirtual(api, meta.mMemberGetName, fi, nullptr, &no) && no &&
                ReadString(api, no) == fieldName) {
                void* sargs[]{instanceOrNull, boxedVal};
                Il2CppObject* res = nullptr;
                return seh::InvokeVirtual(api, meta.mFieldSetValue, fi, sargs, &res);
            }
        }
        return false;
    }

    bool CaptureMemberLossless(const CabbirdIl2CppApiV2& api, Il2CppObject* obj, uintptr_t staticClassPtr,
                               const MemberEntry& target, LosslessValue& outVal) {
        outVal = {};
        if (target.isProperty) {
            const auto* getter = reinterpret_cast<const Il2CppMethod*>(target.fieldPtr);
            if (!getter) return false;
            const Il2CppType* pType = api.v1.il2cpp_method_get_return_type(getter);
            Il2CppClass* pCls = pType ? api.il2cpp_class_from_type(pType) : nullptr;
            if (!pCls) return false;
            Il2CppObject* res = nullptr;
            if (!seh::InvokeVirtual(api, getter, target.isStatic ? nullptr : obj, nullptr, &res)) {
                return false;
            }
            if (api.il2cpp_class_is_valuetype(pCls)) {
                if (!res) return false;
                // B3/H7: Non-blittable structs (containing managed references) stay GC-rooted as boxed objects.
                if (!IsBlittableValueType(api, pCls)) {
                    outVal.isBoxedValueType = true;
                    outVal.valueCls = pCls;
                    outVal.refObjId = TrackObject(api, res, false);
                    outVal.valid = (outVal.refObjId != 0);
                    return outVal.valid;
                }
                uint32_t al = 0;
                const int32_t sz = api.il2cpp_class_value_size(pCls, &al);
                if (sz <= 0 || sz > kMaxValueTypeSize) return false;
                outVal.rawBytes.assign(static_cast<size_t>(sz), 0);
                if (!seh::UnboxCopy(api, res, outVal.rawBytes.data(), outVal.rawBytes.size())) return false;
                outVal.valueCls = pCls;
                outVal.isRef = false;
                outVal.valid = true;
                return true;
            }
            outVal.isRef = true;
            outVal.isNullRef = (res == nullptr);
            outVal.refObjId = res ? TrackObject(api, res, false) : 0;
            outVal.valid = (res == nullptr || outVal.refObjId != 0);
            return outVal.valid;
        }

        auto* field = reinterpret_cast<Il2CppField*>(target.fieldPtr);
        if (!field) return false;
        const Il2CppType* ft = api.v1.il2cpp_field_get_type(field);
        Il2CppClass* fCls = ft ? api.il2cpp_class_from_type(ft) : nullptr;
        if (!fCls) return false;
        const bool isValType = api.il2cpp_class_is_valuetype(fCls);

        if (!target.isStatic && !obj) return false;

        if (isValType) {
            if (!IsBlittableValueType(api, fCls)) {
                // H7: Use managed FieldInfo.GetValue so IL2CPP boxes the struct with proper GC write barriers.
                // Never raw-memcpy non-blittable structs via seh::BoxValue!
                auto* declCls = reinterpret_cast<Il2CppClass*>(
                    target.declaringClassPtr ? target.declaringClassPtr : staticClassPtr);
                if (!declCls && obj) declCls = seh::ObjectGetClass(api, obj);
                Il2CppObject* boxed = nullptr;
                if (!GetFieldBoxedViaReflection(api, declCls, target.name,
                                                target.isStatic ? nullptr : obj, &boxed) || !boxed) {
                    return false;
                }
                outVal.isBoxedValueType = true;
                outVal.valueCls = fCls;
                outVal.refObjId = TrackObject(api, boxed, false);
                outVal.valid = (outVal.refObjId != 0);
                return outVal.valid;
            }
            uint32_t al = 0;
            const int32_t sz = api.il2cpp_class_value_size(fCls, &al);
            if (sz <= 0 || sz > kMaxValueTypeSize) return false;
            std::vector<uint8_t> tmp(static_cast<size_t>(sz), 0);
            const bool got = target.isStatic
                ? seh::FieldStaticGetValue(api, field, tmp.data())
                : seh::FieldGetValue(api, obj, field, tmp.data());
            if (!got) return false;
            outVal.rawBytes = std::move(tmp);
            outVal.valueCls = fCls;
            outVal.isRef = false;
            outVal.valid = true;
            return true;
        }

        Il2CppObject* curRef = nullptr;
        const bool got = target.isStatic
            ? seh::FieldStaticGetValue(api, field, &curRef)
            : seh::FieldGetValue(api, obj, field, &curRef);
        if (!got) return false;
        outVal.isRef = true;
        outVal.isNullRef = (curRef == nullptr);
        outVal.refObjId = curRef ? TrackObject(api, curRef, false) : 0;
        outVal.valid = (curRef == nullptr || outVal.refObjId != 0);
        return outVal.valid;
    }

    bool WriteMemberRaw(const CabbirdIl2CppApiV2& api, uint64_t objId, uintptr_t staticClassPtr,
                        const MemberEntry& target, const std::vector<uint8_t>& raw,
                        Il2CppObject* refVal, bool isRef, Il2CppClass* valCls,
                        std::string& outError, int structDepth = 0, bool recordBackup = true) {
        Il2CppObject* obj = objId ? ResolveObject(api, objId) : nullptr;
        if (!target.isStatic && !obj) {
            RecordError(outError, InspectorErrorCode::ObjectDead, "Target object is no longer alive");
            return false;
        }

        // B3: Resolve value pointer for both blittable raw buffers and GC-rooted boxed non-blittable structs.
        auto resolveArgPtr = [&]() -> void* {
            if (isRef) return static_cast<void*>(refVal);
            if (!raw.empty()) return const_cast<void*>(static_cast<const void*>(raw.data()));
            if (refVal) return api.v1.il2cpp_object_unbox(refVal);
            return nullptr;
        };

        // H6: Propagate write-back errors to caller AND forward recordBackup so restore never creates new parent backups.
        auto propagateIfBoxedStruct = [&]() -> bool {
            if (target.isStatic || !objId) return true;
            auto spIt = structParents.find(objId);
            if (spIt == structParents.end()) return true;
            if (structDepth >= 8) {
                RecordError(outError, InspectorErrorCode::StructWritebackFailed,
                            "Nested struct write-back exceeded maximum depth");
                return false;
            }
            const StructParentBinding binding = spIt->second;
            std::string parentErr;
            if (!WriteMember(api, binding.parentObjId, binding.parentStaticClassPtr,
                             binding.parentMember, "#" + std::to_string(objId), parentErr,
                             structDepth + 1, recordBackup)) {
                RecordError(outError, InspectorErrorCode::StructWritebackFailed,
                            "Struct parent write-back failed (" + binding.label + "): " +
                            (parentErr.empty() ? "unknown error" : parentErr));
                return false;
            }
            return true;
        };

        if (target.isProperty) {
            const auto* setter = reinterpret_cast<const Il2CppMethod*>(target.declaringClassPtr);
            if (!setter) { RecordError(outError, InspectorErrorCode::WriteFailed, "Property has no setter"); return false; }
            void* argPtr = resolveArgPtr();
            if (!isRef && !argPtr) { RecordError(outError, InspectorErrorCode::WriteFailed, "Invalid value payload for property setter"); return false; }
            void* args[]{argPtr};
            Il2CppObject* res = nullptr;
            if (!seh::InvokeVirtual(api, setter, target.isStatic ? nullptr : obj, args, &res)) {
                RecordError(outError, InspectorErrorCode::WriteFailed, "Property setter threw an exception");
                return false;
            }
            return propagateIfBoxedStruct();
        }

        auto* field = reinterpret_cast<Il2CppField*>(target.fieldPtr);
        if (!field) { RecordError(outError, InspectorErrorCode::WriteFailed, "Invalid field handle"); return false; }
        if (!target.isStatic) {
            if (!isRef && valCls && api.il2cpp_class_is_valuetype(valCls) && !IsBlittableValueType(api, valCls)) {
                if (!refVal) {
                    RecordError(outError, InspectorErrorCode::WriteFailed, "Non-blittable struct field write requires a boxed #<objId> value");
                    return false;
                }
                auto* declCls = reinterpret_cast<Il2CppClass*>(
                    target.declaringClassPtr ? target.declaringClassPtr : staticClassPtr);
                if (!declCls && obj) declCls = seh::ObjectGetClass(api, obj);
                if (meta.mFieldSetValue) {
                    if (!SetFieldBoxedViaReflection(api, declCls, target.name, obj, refVal)) {
                        RecordError(outError, InspectorErrorCode::WriteFailed, "FieldInfo.SetValue failed for non-blittable struct");
                        return false;
                    }
                    return propagateIfBoxedStruct();
                }
            }
            void* valPtr = resolveArgPtr();
            if (!isRef && !valPtr) { RecordError(outError, InspectorErrorCode::WriteFailed, "Invalid value payload for field write"); return false; }
            if (!seh::FieldSetValue(api, obj, field, valPtr)) {
                RecordError(outError, InspectorErrorCode::WriteFailed, "Field write failed");
                return false;
            }
            return propagateIfBoxedStruct();
        }

        auto* declCls = reinterpret_cast<Il2CppClass*>(target.declaringClassPtr ? target.declaringClassPtr : staticClassPtr);
        if (!declCls || !meta.mTypeGetFields || !meta.mMemberGetName || !meta.mFieldSetValue) {
            RecordError(outError, InspectorErrorCode::WriteFailed, "Static field reflection setter unavailable");
            return false;
        }
        Il2CppObject* boxedArg = refVal;
        if (!isRef && !boxedArg) {
            if (!valCls || raw.empty() || !IsBlittableValueType(api, valCls) ||
                !seh::BoxValue(api, valCls, raw.data(), raw.size(), &boxedArg) || !boxedArg) {
                RecordError(outError, InspectorErrorCode::WriteFailed, "Failed to box value for static field");
                return false;
            }
        }
        if (!SetFieldBoxedViaReflection(api, declCls, target.name, nullptr, boxedArg)) {
            RecordError(outError, InspectorErrorCode::WriteFailed, "Static FieldInfo.SetValue failed");
            return false;
        }
        return true;
    }

    bool WriteMember(const CabbirdIl2CppApiV2& api, uint64_t objId, uintptr_t staticClassPtr,
                     const MemberEntry& target, std::string_view newText, std::string& outError,
                     int structDepth = 0, bool recordBackup = true) {
        ClearError();
        outError.clear();
        Il2CppObject* obj = objId ? ResolveObject(api, objId) : nullptr;
        if (!target.isStatic && !obj) {
            RecordError(outError, InspectorErrorCode::ObjectDead, "Target object is no longer alive");
            return false;
        }

        Il2CppClass* valCls = nullptr;
        if (target.isProperty) {
            const auto* setter = reinterpret_cast<const Il2CppMethod*>(target.declaringClassPtr);
            if (!setter) { outError = "Property has no setter"; return false; }
            const Il2CppType* pt = api.v1.il2cpp_method_get_param(setter, 0);
            valCls = pt ? api.il2cpp_class_from_type(pt) : nullptr;
        } else {
            auto* field = reinterpret_cast<Il2CppField*>(target.fieldPtr);
            if (!field) { outError = "Invalid field handle"; return false; }
            const Il2CppType* ft = api.v1.il2cpp_field_get_type(field);
            valCls = ft ? api.il2cpp_class_from_type(ft) : nullptr;
        }

        std::vector<uint8_t> raw;
        Il2CppObject* refVal = nullptr;
        bool isRef = false;
        if (!ParseValueBuffer(api, valCls, newText, raw, refVal, isRef)) {
            RecordError(outError, InspectorErrorCode::InvalidValueFormat,
                        "Invalid value format for " + target.typeName);
            return false;
        }

        // H3: Capture lossless original value BEFORE write and REFUSE irreversible writes if capture fails.
        bool needBackup = recordBackup;
        if (needBackup) {
            if (auto oit = originalMembers.find(objId); oit != originalMembers.end()) {
                needBackup = (oit->second.find(target.id) == oit->second.end());
            }
        }
        LosslessValue capturedOrig{};
        if (needBackup) {
            if (!CaptureMemberLossless(api, obj, staticClassPtr, target, capturedOrig) || !capturedOrig.valid) {
                RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                            "Cannot capture original value for reversible backup");
                return false;
            }
        }

        if (!WriteMemberRaw(api, objId, staticClassPtr, target, raw, refVal, isRef, valCls,
                            outError, structDepth, recordBackup)) {
            return false;
        }

        if (needBackup && capturedOrig.valid) {
            MemberBackup bk{};
            bk.original = std::move(capturedOrig);
            bk.displayText = FormatLosslessValue(api, bk.original);
            if (bk.displayText.empty()) bk.displayText = target.editText;
            bk.kind = target.kind;
            bk.refObjId = bk.original.refObjId;
            bk.member = target;
            bk.staticClassPtr = staticClassPtr;
            if (bk.refObjId) PinBackupRef(bk.refObjId);
            if (objId) PinBackupRef(objId);
            originalMembers[objId].emplace(target.id, std::move(bk));
        }
        return true;
    }

    bool RestoreMemberFromBackup(const CabbirdIl2CppApiV2& api, uint64_t objId, uintptr_t staticClassPtr,
                                 const MemberBackup& backup, std::string& outError) {
        if (!backup.original.valid) {
            outError = "Stored backup value is invalid";
            return false;
        }
        if (backup.original.isRef) {
            Il2CppObject* refObj = nullptr;
            if (!backup.original.isNullRef) {
                refObj = ResolveObject(api, backup.original.refObjId);
                if (!refObj) {
                    outError = "Original referenced object is no longer alive";
                    return false;
                }
            }
            return WriteMemberRaw(api, objId, staticClassPtr, backup.member, {}, refObj, true, nullptr,
                                  outError, /*structDepth=*/0, /*recordBackup=*/false);
        }
        if (backup.original.isBoxedValueType) {
            Il2CppObject* boxed = ResolveObject(api, backup.original.refObjId);
            if (!boxed) {
                outError = "Original boxed value object is no longer alive";
                return false;
            }
            return WriteMemberRaw(api, objId, staticClassPtr, backup.member, {}, boxed, false,
                                  backup.original.valueCls, outError, /*structDepth=*/0, /*recordBackup=*/false);
        }
        return WriteMemberRaw(api, objId, staticClassPtr, backup.member, backup.original.rawBytes,
                              nullptr, false, backup.original.valueCls, outError, /*structDepth=*/0, /*recordBackup=*/false);
    }

    bool RestoreMemberBackup(const CabbirdIl2CppApiV2& api, uint64_t objId, uintptr_t staticClassPtr,
                             const MemberEntry& target, std::string& outRestoredText, std::string& outError) {
        ClearError();
        outRestoredText.clear();
        outError.clear();
        auto oit = originalMembers.find(objId);
        if (oit == originalMembers.end()) {
            RecordError(outError, InspectorErrorCode::NoMemberBackup, "No backup stored for " + target.id);
            return false;
        }
        auto mit = oit->second.find(target.id);
        if (mit == oit->second.end()) {
            RecordError(outError, InspectorErrorCode::NoMemberBackup, "No backup stored for " + target.id);
            return false;
        }
        const MemberBackup backup = mit->second;
        if (!RestoreMemberFromBackup(api, objId, staticClassPtr ? staticClassPtr : backup.staticClassPtr, backup, outError)) {
            return false;
        }
        // M7: Return lossless round-trip text from original backup payload.
        outRestoredText = FormatLosslessValue(api, backup.original);
        if (outRestoredText.empty()) outRestoredText = backup.displayText;
        oit->second.erase(mit);
        if (oit->second.empty()) originalMembers.erase(oit);
        if (backup.refObjId) UnpinBackupRef(backup.refObjId);
        if (objId) UnpinBackupRef(objId);
        return true;
    }

    size_t ObjectEditBackupCount(uint64_t objId, uintptr_t staticClassPtr) const noexcept {
        size_t n = 0;
        if (objId != 0) {
            if (auto it = originalMembers.find(objId); it != originalMembers.end()) n += it->second.size();
            if (auto cit = originalCollectionItems.find(objId); cit != originalCollectionItems.end()) n += cit->second.size();
            if (originalTransforms.find(objId) != originalTransforms.end()) ++n;
            if (originalActiveStates.find(objId) != originalActiveStates.end()) ++n;
        } else if (staticClassPtr != 0) {
            if (auto it = originalMembers.find(0); it != originalMembers.end()) {
                for (const auto& [mid, bk] : it->second) {
                    if (bk.staticClassPtr == staticClassPtr) ++n;
                }
            }
        }
        return n;
    }

    size_t TotalEditBackupCount() const noexcept {
        size_t n = originalTransforms.size() + originalActiveStates.size();
        for (const auto& [oid, m] : originalMembers) n += m.size();
        for (const auto& [oid, cm] : originalCollectionItems) n += cm.size();
        return n;
    }

    void PinListAnchors(const std::vector<ListAnchor>& anchors) {
        for (const auto& a : anchors) {
            if (a.value.refObjId) PinBackupRef(a.value.refObjId);
        }
    }

    void UnpinListAnchors(const std::vector<ListAnchor>& anchors) {
        for (const auto& a : anchors) {
            if (a.value.refObjId) UnpinBackupRef(a.value.refObjId);
        }
    }

    void UnpinCollectionBackup(uint64_t objId, const CollectionEditBackup& cb) {
        if (cb.keyObjId) UnpinBackupRef(cb.keyObjId);
        if (cb.original.refObjId) UnpinBackupRef(cb.original.refObjId);
        if (cb.lastWritten.refObjId) UnpinBackupRef(cb.lastWritten.refObjId);
        UnpinListAnchors(cb.listAnchors);
        if (objId) UnpinBackupRef(objId);
    }

    bool CaptureListStructuralSnapshot(const CabbirdIl2CppApiV2& api, Il2CppObject* obj, int32_t editedIndex,
                                       int32_t& outCount, std::vector<ListAnchor>& outAnchors) {
        outCount = -1;
        outAnchors.clear();
        if (!obj || !meta.mIListGetItem || editedIndex < 0) return false;
        std::vector<int32_t> probeIndices;
        auto addProbe = [&](int32_t idx) {
            if (idx < 0 || idx == editedIndex) return;
            for (int32_t existing : probeIndices) {
                if (existing == idx) return;
            }
            probeIndices.push_back(idx);
        };
        if (meta.mICollectionGetCount) {
            Il2CppObject* cntBox = nullptr;
            int32_t cnt = -1;
            if (!seh::InvokeVirtual(api, meta.mICollectionGetCount, obj, nullptr, &cntBox) ||
                !cntBox || !seh::UnboxCopy(api, cntBox, &cnt, sizeof(cnt)) || cnt < 0 || editedIndex >= cnt) {
                return false;
            }
            outCount = cnt;
            if (editedIndex > 1) addProbe(0);
            if (editedIndex > 0) addProbe(editedIndex - 1);
            if (editedIndex + 1 < cnt) addProbe(editedIndex + 1);
            if (cnt - 1 > editedIndex + 1) addProbe(cnt - 1);
        } else {
            // Without ICollection.get_Count, only probe strictly smaller indices (< editedIndex) so
            // we never read out of bounds while still detecting leading insertions/shifts.
            if (editedIndex > 1) addProbe(0);
            if (editedIndex > 0) addProbe(editedIndex - 1);
        }
        outAnchors.reserve(probeIndices.size());
        for (int32_t aIdx : probeIndices) {
            void* gargs[]{&aIdx};
            Il2CppObject* aObj = nullptr;
            if (!seh::InvokeVirtual(api, meta.mIListGetItem, obj, gargs, &aObj)) {
                outAnchors.clear();
                return false;
            }
            ListAnchor anchor{};
            anchor.index = aIdx;
            if (!CaptureBoxedObjectAsLossless(api, aObj, anchor.value) || !anchor.value.valid) {
                outAnchors.clear();
                return false;
            }
            outAnchors.push_back(std::move(anchor));
        }
        return true;
    }

    ValueCompareResult VerifyListStructuralSnapshot(const CabbirdIl2CppApiV2& api, Il2CppObject* obj,
                                                    uint64_t objId, const CollectionEditBackup& cb) const {
        if (!obj || !meta.mIListGetItem) return ValueCompareResult::Unverified;
        if (cb.expectedListCount >= 0) {
            if (!meta.mICollectionGetCount) return ValueCompareResult::Unverified;
            Il2CppObject* cntBox = nullptr;
            int32_t cnt = -1;
            if (!seh::InvokeVirtual(api, meta.mICollectionGetCount, obj, nullptr, &cntBox) ||
                !cntBox || !seh::UnboxCopy(api, cntBox, &cnt, sizeof(cnt)) || cnt < 0) {
                return ValueCompareResult::Unverified;
            }
            if (cnt != cb.expectedListCount) return ValueCompareResult::Different;
        }
        const auto cit = originalCollectionItems.find(objId);
        for (const auto& anchor : cb.listAnchors) {
            int32_t aIdx = anchor.index;
            void* gargs[]{&aIdx};
            Il2CppObject* aObj = nullptr;
            if (!seh::InvokeVirtual(api, meta.mIListGetItem, obj, gargs, &aObj)) {
                return ValueCompareResult::Unverified;
            }
            const LosslessValue* expectedAnchor = &anchor.value;
            if (cit != originalCollectionItems.end()) {
                const std::string otherKey = "[" + std::to_string(aIdx) + "]";
                if (auto oit = cit->second.find(otherKey);
                    oit != cit->second.end() &&
                    oit->second.kind == CollectionKind::List &&
                    oit->second.lastWritten.valid) {
                    expectedAnchor = &oit->second.lastWritten;
                }
            }
            const auto cmp = CompareLosslessValue(api, aObj, *expectedAnchor);
            if (cmp != ValueCompareResult::Match) return cmp;
        }
        return ValueCompareResult::Match;
    }

    // O-H2: After restoring a List slot, update any remaining sibling backups on the same list
    // whose structural anchor references that restored index so retries succeed after partial failure.
    void UpdateRemainingListAnchorsAfterRestore(uint64_t objId, int32_t restoredIdx, const LosslessValue& restoredVal) {
        auto cit = originalCollectionItems.find(objId);
        if (cit == originalCollectionItems.end()) return;
        for (auto& [ek, sib] : cit->second) {
            if (sib.kind != CollectionKind::List) continue;
            for (auto& anc : sib.listAnchors) {
                if (anc.index != restoredIdx) continue;
                if (anc.value.refObjId) UnpinBackupRef(anc.value.refObjId);
                anc.value = restoredVal;
                if (anc.value.refObjId) PinBackupRef(anc.value.refObjId);
            }
        }
    }

    CollectionRestoreOutcome VerifyListBackupBeforeRestore(
        const CabbirdIl2CppApiV2& api, Il2CppObject* obj, uint64_t objId,
        const CollectionEditBackup& cb, std::string& outError) const {
        if (!meta.mIListGetItem || !meta.mIListSetItem) {
            RecordError(outError, InspectorErrorCode::BackupVerificationFailed, "IList indexer unavailable");
            return CollectionRestoreOutcome::Unverified;
        }
        if (meta.mICollectionGetCount) {
            Il2CppObject* cntBox = nullptr;
            int32_t cnt = -1;
            if (!seh::InvokeVirtual(api, meta.mICollectionGetCount, obj, nullptr, &cntBox) ||
                !cntBox || !seh::UnboxCopy(api, cntBox, &cnt, sizeof(cnt)) || cnt < 0) {
                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                            "ICollection.get_Count failed during restore verification");
                return CollectionRestoreOutcome::Unverified;
            }
            if (cb.index < 0 || cb.index >= cnt) {
                // O-H3: List shrunk (e.g. RemoveAt); edited element may have shifted to a lower index.
                // Retain backup as unresolved conflict instead of silently dropping it.
                RecordError(outError, InspectorErrorCode::ListRestoreConflict,
                            "List shrunk since edit; edited element may have shifted; keeping backup");
                return CollectionRestoreOutcome::Unverified;
            }
        }
        int32_t idx = cb.index;
        void* gargs[]{&idx};
        Il2CppObject* curObj = nullptr;
        if (!seh::InvokeVirtual(api, meta.mIListGetItem, obj, gargs, &curObj)) {
            RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                        "IList.get_Item failed during restore verification");
            return CollectionRestoreOutcome::Unverified;
        }
        if (cb.lastWritten.valid) {
            const auto valCmp = CompareLosslessValue(api, curObj, cb.lastWritten);
            if (valCmp == ValueCompareResult::Unverified) {
                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                            "Cannot verify current list element value during restore");
                return CollectionRestoreOutcome::Unverified;
            }
            if (valCmp == ValueCompareResult::Different) {
                // O-H3: Value at original index changed. Only treat as confirmed in-place game overwrite
                // (OwnershipTransferred) when structural context (Count + anchors) proves the list did NOT shift.
                // If structure changed or cannot be verified, the edited element may still live at another index -> keep backup.
                const bool hasStructProof = (cb.expectedListCount >= 0 || !cb.listAnchors.empty());
                const auto structCmp = hasStructProof
                    ? VerifyListStructuralSnapshot(api, obj, objId, cb)
                    : ValueCompareResult::Unverified;
                if (structCmp == ValueCompareResult::Match) {
                    RecordError(outError, InspectorErrorCode::ListRestoreConflict,
                                "List element was overwritten in place by game since edit; restore skipped");
                    return CollectionRestoreOutcome::OwnershipTransferred;
                }
                RecordError(outError, InspectorErrorCode::ListRestoreConflict,
                            "List shifted or structure changed since edit; keeping unresolved backup");
                return CollectionRestoreOutcome::Unverified;
            }
            // H1: Element value still equals lastWritten; also verify structural context (Count + anchors)
            // so duplicate-value shifts (e.g. [C, B] -> [C, C] -> [X, C, C]) never overwrite an unrelated C.
            const auto structCmp = VerifyListStructuralSnapshot(api, obj, objId, cb);
            if (structCmp == ValueCompareResult::Different) {
                RecordError(outError, InspectorErrorCode::ListRestoreConflict,
                            "List structure changed while element value matched; restore refused to avoid overwriting shifted duplicate");
                return CollectionRestoreOutcome::Unverified;
            }
            if (structCmp == ValueCompareResult::Unverified) {
                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                            "Cannot verify list structure during restore");
                return CollectionRestoreOutcome::Unverified;
            }
        }
        return CollectionRestoreOutcome::Restored;
    }

    CollectionRestoreOutcome RestoreCollectionEntry(
        const CabbirdIl2CppApiV2& api, uint64_t objId,
        const CollectionEditBackup& cb, std::string& outError,
        std::chrono::steady_clock::time_point callerDeadline = {},
        bool preVerifiedList = false) {
        ClearError();
        outError.clear();
        Il2CppObject* obj = ResolveObject(api, objId);
        if (!obj) {
            RecordError(outError, InspectorErrorCode::ObjectDead, "Target collection is no longer alive");
            return CollectionRestoreOutcome::TargetDestroyed;
        }
        auto resolveBoxedOrRef = [&](Il2CppObject*& outObj) -> bool {
            if (cb.original.isRef) {
                if (cb.original.isNullRef || cb.original.refObjId == 0) { outObj = nullptr; return true; }
                outObj = ResolveObject(api, cb.original.refObjId);
                return outObj != nullptr;
            }
            if (cb.original.isBoxedValueType) {
                outObj = ResolveObject(api, cb.original.refObjId);
                return outObj != nullptr;
            }
            if (!cb.original.valueCls || cb.original.rawBytes.empty() || !IsBlittableValueType(api, cb.original.valueCls)) return false;
            return seh::BoxValue(api, cb.original.valueCls, cb.original.rawBytes.data(),
                                 cb.original.rawBytes.size(), &outObj) && outObj != nullptr;
        };

        if (cb.kind == CollectionKind::Array) {
            if (cb.index < 0 || static_cast<uint32_t>(cb.index) >= api.v1.il2cpp_array_length(obj)) {
                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                            "Array index out of range during restore");
                return CollectionRestoreOutcome::Unverified;
            }
            auto* cls = seh::ObjectGetClass(api, obj);
            auto* elemCls = cls ? api.il2cpp_class_get_element_class(cls) : nullptr;
            if (!elemCls) {
                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                            "Array element class unavailable during restore");
                return CollectionRestoreOutcome::Unverified;
            }
            const bool isRefElem = !api.il2cpp_class_is_valuetype(elemCls);
            const bool isBlittableElem = !isRefElem && IsBlittableValueType(api, elemCls);

            // H2: 3-way verification before restoring array elements: only confirmed Different transfers ownership;
            // Unverified keeps the backup intact and reports a verification failure.
            if (isRefElem) {
                Il2CppObject* curRef = nullptr;
                if (!ArrayReadRef(api, obj, static_cast<uint32_t>(cb.index), &curRef)) {
                    RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                "Cannot read current array element during restore verification");
                    return CollectionRestoreOutcome::Unverified;
                }
                if (cb.lastWritten.valid) {
                    const auto cmp = CompareLosslessValue(api, curRef, cb.lastWritten);
                    if (cmp == ValueCompareResult::Unverified) {
                        RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                    "Cannot verify current array element value during restore");
                        return CollectionRestoreOutcome::Unverified;
                    }
                    if (cmp == ValueCompareResult::Different) {
                        RecordError(outError, InspectorErrorCode::ArrayRestoreConflict,
                                    "Array element was modified by game since edit; restore skipped");
                        return CollectionRestoreOutcome::OwnershipTransferred;
                    }
                }
                Il2CppObject* valObj = nullptr;
                if (!resolveBoxedOrRef(valObj)) {
                    RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                "Original array element object is no longer alive");
                    return CollectionRestoreOutcome::Unverified;
                }
                if (!SetArrayRefElement(api, obj, static_cast<uint32_t>(cb.index), valObj)) {
                    RecordError(outError, InspectorErrorCode::WriteFailed, "Array.SetValue restore failed");
                    return CollectionRestoreOutcome::WriteFailed;
                }
                return CollectionRestoreOutcome::Restored;
            }
            if (!isBlittableElem) {
                Il2CppObject* curBoxed = nullptr;
                int32_t idxArg = cb.index;
                void* gargs[]{&idxArg};
                if (!meta.mArrayGetValue || !seh::InvokeVirtual(api, meta.mArrayGetValue, obj, gargs, &curBoxed) || !curBoxed) {
                    RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                "Cannot read current non-blittable array element during restore verification");
                    return CollectionRestoreOutcome::Unverified;
                }
                if (cb.lastWritten.valid) {
                    const auto cmp = CompareLosslessValue(api, curBoxed, cb.lastWritten);
                    if (cmp == ValueCompareResult::Unverified) {
                        RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                    "Cannot verify current non-blittable array element during restore");
                        return CollectionRestoreOutcome::Unverified;
                    }
                    if (cmp == ValueCompareResult::Different) {
                        RecordError(outError, InspectorErrorCode::ArrayRestoreConflict,
                                    "Array element was modified by game since edit; restore skipped");
                        return CollectionRestoreOutcome::OwnershipTransferred;
                    }
                }
                Il2CppObject* valObj = nullptr;
                if (!resolveBoxedOrRef(valObj)) {
                    RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                "Original array element object is no longer alive");
                    return CollectionRestoreOutcome::Unverified;
                }
                if (!SetArrayRefElement(api, obj, static_cast<uint32_t>(cb.index), valObj)) {
                    RecordError(outError, InspectorErrorCode::WriteFailed, "Array.SetValue restore failed");
                    return CollectionRestoreOutcome::WriteFailed;
                }
                return CollectionRestoreOutcome::Restored;
            }
            const size_t base = ArrayElemBase(api);
            uint32_t al = 0;
            const int32_t elemSize = api.il2cpp_class_value_size(elemCls, &al);
            if (!base || elemSize <= 0 || static_cast<size_t>(elemSize) != cb.original.rawBytes.size()) {
                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                            "Array element size mismatch during restore");
                return CollectionRestoreOutcome::Unverified;
            }
            const uintptr_t elemAddr = reinterpret_cast<uintptr_t>(obj) + base +
                                       static_cast<size_t>(cb.index) * static_cast<size_t>(elemSize);
            std::vector<uint8_t> curBytes(static_cast<size_t>(elemSize), 0);
            if (!seh::ReadRaw(elemAddr, curBytes.data(), curBytes.size())) {
                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                            "Cannot read current array element during restore verification");
                return CollectionRestoreOutcome::Unverified;
            }
            if (cb.lastWritten.valid) {
                const auto cmp = CompareRawBytes(curBytes, elemCls, cb.lastWritten);
                if (cmp == ValueCompareResult::Unverified) {
                    RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                "Cannot verify current array element bytes during restore");
                    return CollectionRestoreOutcome::Unverified;
                }
                if (cmp == ValueCompareResult::Different) {
                    RecordError(outError, InspectorErrorCode::ArrayRestoreConflict,
                                "Array element was modified by game since edit; restore skipped");
                    return CollectionRestoreOutcome::OwnershipTransferred;
                }
            }
            if (!seh::WriteRaw(elemAddr, cb.original.rawBytes.data(), cb.original.rawBytes.size())) {
                RecordError(outError, InspectorErrorCode::WriteFailed, "Array value restore failed");
                return CollectionRestoreOutcome::WriteFailed;
            }
            return CollectionRestoreOutcome::Restored;
        }
        if (cb.kind == CollectionKind::List) {
            if (!preVerifiedList) {
                const auto verifyOutcome = VerifyListBackupBeforeRestore(api, obj, objId, cb, outError);
                if (verifyOutcome != CollectionRestoreOutcome::Restored) {
                    return verifyOutcome;
                }
            }
            Il2CppObject* valObj = nullptr;
            if (!resolveBoxedOrRef(valObj)) {
                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                            "Original list element is no longer available");
                return CollectionRestoreOutcome::Unverified;
            }
            int32_t idx = cb.index;
            void* sargs[]{&idx, valObj};
            Il2CppObject* dummy = nullptr;
            if (!seh::InvokeVirtual(api, meta.mIListSetItem, obj, sargs, &dummy)) {
                RecordError(outError, InspectorErrorCode::WriteFailed, "IList.set_Item restore threw an exception");
                return CollectionRestoreOutcome::WriteFailed;
            }
            return CollectionRestoreOutcome::Restored;
        }
        // Dictionary (H2/H3/H4/H5): Verify key STILL exists and current value STILL matches lastWritten
        // before restoring; never re-insert a deleted key or overwrite a game-modified value.
        if (!meta.mIDictSetItem) {
            RecordError(outError, InspectorErrorCode::BackupVerificationFailed, "IDictionary.set_Item unavailable");
            return CollectionRestoreOutcome::Unverified;
        }
        Il2CppObject* keyObj = ResolveObject(api, cb.keyObjId);
        if (!keyObj) {
            RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                        "Original dictionary key object is no longer alive");
            return CollectionRestoreOutcome::Unverified;
        }
        bool keyExists = false;
        Il2CppObject* curDictVal = nullptr;
        if (!LookupDictionaryKeyValue(api, obj, keyObj, keyExists, curDictVal, outError, callerDeadline)) {
            if (lastErrorCode == InspectorErrorCode::None) lastErrorCode = InspectorErrorCode::BackupVerificationFailed;
            return CollectionRestoreOutcome::Unverified;
        }
        if (!keyExists) {
            RecordError(outError, InspectorErrorCode::DictRestoreConflict,
                        "Dictionary key was removed since edit; restore skipped to avoid re-inserting");
            return CollectionRestoreOutcome::OwnershipTransferred;
        }
        if (cb.lastWritten.valid) {
            const auto cmp = CompareLosslessValue(api, curDictVal, cb.lastWritten);
            if (cmp == ValueCompareResult::Unverified) {
                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                            "Cannot verify current dictionary value during restore");
                return CollectionRestoreOutcome::Unverified;
            }
            if (cmp == ValueCompareResult::Different) {
                RecordError(outError, InspectorErrorCode::DictRestoreConflict,
                            "Dictionary value was modified by game since edit; restore skipped");
                return CollectionRestoreOutcome::OwnershipTransferred;
            }
        }
        Il2CppObject* valObj = nullptr;
        if (!resolveBoxedOrRef(valObj)) {
            RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                        "Original dictionary value is no longer available");
            return CollectionRestoreOutcome::Unverified;
        }
        void* sargs[]{keyObj, valObj};
        Il2CppObject* dummy = nullptr;
        if (!seh::InvokeVirtual(api, meta.mIDictSetItem, obj, sargs, &dummy)) {
            RecordError(outError, InspectorErrorCode::WriteFailed, "IDictionary.set_Item restore threw an exception");
            return CollectionRestoreOutcome::WriteFailed;
        }
        return CollectionRestoreOutcome::Restored;
    }

    bool RestoreAllEdits(const CabbirdIl2CppApiV2& api, uint64_t objId, uintptr_t staticClassPtr,
                         size_t& outRestoredCount, std::string& outError,
                         size_t* outFailedLiveCount = nullptr,
                         size_t* outSkippedExternalCount = nullptr,
                         std::chrono::steady_clock::time_point callerDeadline = {}) {
        ClearError();
        outRestoredCount = 0;
        outError.clear();
        size_t failedLive = 0;
        size_t skippedExternal = 0;
        InspectorErrorCode firstFailureCode = InspectorErrorCode::None;
        if (outFailedLiveCount) *outFailedLiveCount = 0;
        if (outSkippedExternalCount) *outSkippedExternalCount = 0;
        const bool enforceDeadline = (callerDeadline != std::chrono::steady_clock::time_point{});
        bool budgetExceeded = false;
        auto hitBudget = [&]() -> bool {
            if (!enforceDeadline) return false;
            if (!budgetExceeded && std::chrono::steady_clock::now() >= callerDeadline) {
                budgetExceeded = true;
                if (outError.empty()) {
                    outError = "Restore paused by frame budget; retry to restore remaining edits";
                    firstFailureCode = InspectorErrorCode::RestoreBudgetExceeded;
                }
            }
            return budgetExceeded;
        };

        std::vector<std::tuple<uint64_t, std::string, MemberBackup>> jobs;
        if (objId != 0 || staticClassPtr != 0) {
            auto oit = originalMembers.find(objId);
            if (oit != originalMembers.end()) {
                for (const auto& [mid, bk] : oit->second) {
                    if (objId == 0 && staticClassPtr != 0 && bk.staticClassPtr != staticClassPtr) continue;
                    jobs.emplace_back(objId, mid, bk);
                }
            }
        } else {
            for (const auto& [oid, m] : originalMembers) {
                for (const auto& [mid, bk] : m) {
                    jobs.emplace_back(oid, mid, bk);
                }
            }
        }

        // O-M2: Rotate both category order and per-category starting position on retries after budget
        // exhaustion so a slow/failing item in any category cannot starve restorable backups in another.
        auto rotateStart = [&](auto& vec) {
            if (vec.size() > 1 && restoreRoundRobinOffset > 0) {
                const size_t shift = restoreRoundRobinOffset % vec.size();
                if (shift > 0) std::rotate(vec.begin(), vec.begin() + static_cast<ptrdiff_t>(shift), vec.end());
            }
        };

        std::vector<std::pair<uint64_t, std::string>> colJobs;
        if (objId != 0) {
            if (auto cit = originalCollectionItems.find(objId); cit != originalCollectionItems.end()) {
                for (const auto& [ek, cb] : cit->second) {
                    (void)cb;
                    colJobs.emplace_back(objId, ek);
                }
            }
        } else if (staticClassPtr == 0) {
            for (const auto& [oid, cm] : originalCollectionItems) {
                for (const auto& [ek, cb] : cm) {
                    (void)cb;
                    colJobs.emplace_back(oid, ek);
                }
            }
        }

        std::vector<std::pair<uint64_t, TransformBackup>> tfJobs;
        if (!originalTransforms.empty() && (objId != 0 || staticClassPtr == 0)) {
            if (objId != 0) {
                if (auto it = originalTransforms.find(objId); it != originalTransforms.end()) {
                    tfJobs.emplace_back(it->first, it->second);
                }
            } else {
                tfJobs.assign(originalTransforms.begin(), originalTransforms.end());
            }
        }

        std::vector<std::pair<uint64_t, ActiveBackup>> actJobs;
        if (!originalActiveStates.empty() && (objId != 0 || staticClassPtr == 0)) {
            if (objId != 0) {
                if (auto it = originalActiveStates.find(objId); it != originalActiveStates.end()) {
                    actJobs.emplace_back(it->first, it->second);
                }
            } else {
                actJobs.assign(originalActiveStates.begin(), originalActiveStates.end());
            }
        }

        rotateStart(jobs);
        rotateStart(colJobs);
        rotateStart(tfJobs);
        rotateStart(actJobs);

        auto runMemberJobs = [&]() {
            for (size_t ji = 0; ji < jobs.size(); ++ji) {
                if (hitBudget()) {
                    failedLive += (jobs.size() - ji);
                    break;
                }
                const auto& [oid, mid, bk] = jobs[ji];
                // Skip already-destroyed instance targets cleanly (no longer live in game)
                if (!bk.member.isStatic && oid != 0 && !ResolveObject(api, oid)) {
                    auto oit = originalMembers.find(oid);
                    if (oit != originalMembers.end()) {
                        oit->second.erase(mid);
                        if (oit->second.empty()) originalMembers.erase(oit);
                    }
                    if (bk.refObjId) UnpinBackupRef(bk.refObjId);
                    if (oid) UnpinBackupRef(oid);
                    continue;
                }
                std::string err;
                if (RestoreMemberFromBackup(api, oid, bk.staticClassPtr, bk, err)) {
                    ++outRestoredCount;
                    auto oit = originalMembers.find(oid);
                    if (oit != originalMembers.end()) {
                        oit->second.erase(mid);
                        if (oit->second.empty()) originalMembers.erase(oit);
                    }
                    if (bk.refObjId) UnpinBackupRef(bk.refObjId);
                    if (oid) UnpinBackupRef(oid);
                } else {
                    ++failedLive;
                    if (outError.empty()) {
                        outError = err;
                        firstFailureCode = lastErrorCode;
                    }
                }
            }
        };

        auto runCollectionJobs = [&]() {
            // O-H2 + O-M2: Verify and restore each collection item incrementally; look up the live
            // backup entry on each step so anchor updates from earlier restored IList slots take
            // effect immediately within the same RestoreAllEdits pass.
            for (size_t ci = 0; ci < colJobs.size(); ++ci) {
                if (hitBudget()) {
                    failedLive += (colJobs.size() - ci);
                    break;
                }
                const auto& [oid, ek] = colJobs[ci];
                auto citLive = originalCollectionItems.find(oid);
                if (citLive == originalCollectionItems.end()) continue;
                auto eitLive = citLive->second.find(ek);
                if (eitLive == citLive->second.end()) continue;
                const CollectionEditBackup cb = eitLive->second;
                auto releaseBackupPins = [&]() {
                    auto cit = originalCollectionItems.find(oid);
                    if (cit != originalCollectionItems.end()) {
                        cit->second.erase(ek);
                        if (cit->second.empty()) originalCollectionItems.erase(cit);
                    }
                    UnpinCollectionBackup(oid, cb);
                };
                if (!ResolveObject(api, oid)) {
                    releaseBackupPins();
                    continue;
                }
                std::string err;
                const CollectionRestoreOutcome outcome = RestoreCollectionEntry(
                    api, oid, cb, err, callerDeadline, /*preVerifiedList=*/false);
                switch (outcome) {
                    case CollectionRestoreOutcome::Restored:
                        ++outRestoredCount;
                        releaseBackupPins();
                        if (cb.kind == CollectionKind::List) {
                            UpdateRemainingListAnchorsAfterRestore(oid, cb.index, cb.original);
                        }
                        break;
                    case CollectionRestoreOutcome::TargetDestroyed:
                        releaseBackupPins();
                        break;
                    case CollectionRestoreOutcome::OwnershipTransferred:
                        ++skippedExternal;
                        releaseBackupPins();
                        break;
                    case CollectionRestoreOutcome::Unverified:
                    case CollectionRestoreOutcome::WriteFailed:
                        ++failedLive;
                        if (outError.empty()) {
                            outError = err;
                            firstFailureCode = lastErrorCode;
                        }
                        break;
                }
            }
        };

        auto runTransformJobs = [&]() {
            for (size_t ti = 0; ti < tfJobs.size(); ++ti) {
                if (hitBudget()) {
                    failedLive += (tfJobs.size() - ti);
                    break;
                }
                const auto& [oid, tb] = tfJobs[ti];
                if (!ResolveObject(api, oid)) {
                    originalTransforms.erase(oid);
                    UnpinBackupRef(oid);
                    continue;
                }
                if (WriteTransformWorldPose(api, oid, tb.worldPose, true, true, true, false)) {
                    ++outRestoredCount;
                    originalTransforms.erase(oid);
                    UnpinBackupRef(oid);
                } else {
                    ++failedLive;
                    if (outError.empty()) {
                        RecordError(outError, InspectorErrorCode::WriteFailed, "Failed to restore Transform backup");
                        firstFailureCode = InspectorErrorCode::WriteFailed;
                    }
                }
            }
        };

        auto runActiveJobs = [&]() {
            for (size_t ai = 0; ai < actJobs.size(); ++ai) {
                if (hitBudget()) {
                    failedLive += (actJobs.size() - ai);
                    break;
                }
                const auto& [oid, ab] = actJobs[ai];
                if (!ResolveObject(api, oid)) {
                    originalActiveStates.erase(oid);
                    UnpinBackupRef(oid);
                    continue;
                }
                std::string actErr;
                if (SetActiveOrEnabled(api, oid, ab.originalValue, actErr, false)) {
                    ++outRestoredCount;
                    originalActiveStates.erase(oid);
                    UnpinBackupRef(oid);
                } else {
                    ++failedLive;
                    if (outError.empty()) {
                        outError = actErr;
                        firstFailureCode = (lastErrorCode != InspectorErrorCode::None) ? lastErrorCode : InspectorErrorCode::WriteFailed;
                    }
                }
            }
        };

        const size_t catStart = restoreRoundRobinOffset % 4;
        for (size_t step = 0; step < 4; ++step) {
            switch ((catStart + step) % 4) {
                case 0: runMemberJobs(); break;
                case 1: runCollectionJobs(); break;
                case 2: runTransformJobs(); break;
                case 3: runActiveJobs(); break;
            }
        }
        if (budgetExceeded) ++restoreRoundRobinOffset;
        else if (failedLive == 0) restoreRoundRobinOffset = 0;
        if (outFailedLiveCount) *outFailedLiveCount = failedLive;
        if (outSkippedExternalCount) *outSkippedExternalCount = skippedExternal;
        lastErrorCode = (failedLive > 0) ? firstFailureCode : InspectorErrorCode::None;
        return failedLive == 0;
    }

    // ---------- Single Lazy Property Evaluation ----------

    bool EvalLazyProperty(const CabbirdIl2CppApiV2& api, uint64_t objId, uintptr_t staticClassPtr,
                          std::string_view ownerTitle, MemberEntry& me, std::string& outError) {
        ClearError();
        outError.clear();
        if (!me.isProperty || !me.fieldPtr) {
            RecordError(outError, InspectorErrorCode::PropertyGetterFailed, "Invalid property getter");
            return false;
        }
        const auto* getter = reinterpret_cast<const Il2CppMethod*>(me.fieldPtr);
        Il2CppObject* obj = me.isStatic ? nullptr : ResolveObject(api, objId);
        if (!me.isStatic && !obj) {
            RecordError(outError, InspectorErrorCode::ObjectDead, "Target object is no longer alive");
            return false;
        }

        const Il2CppType* pType = api.v1.il2cpp_method_get_return_type(getter);
        Il2CppClass* pCls = pType ? api.il2cpp_class_from_type(pType) : nullptr;
        Il2CppObject* res = nullptr;
        if (!seh::InvokeVirtual(api, getter, obj, nullptr, &res)) {
            RecordError(outError, InspectorErrorCode::PropertyGetterFailed, "Property getter threw an exception");
            me.displayValue = "<exception>";
            me.isLazy = false;
            return false;
        }
        me.isLazy = false;
        if (pCls && api.il2cpp_class_is_valuetype(pCls)) {
            if (res && !IsBlittableValueType(api, pCls)) {
                DecodeValueIntoMember(api, pCls, nullptr, 0, false, res, me);
            } else {
                uint32_t al = 0;
                const int32_t sz = api.il2cpp_class_value_size(pCls, &al);
                if (res && sz > 0 && sz <= kMaxValueTypeSize) {
                    std::vector<uint8_t> buf(static_cast<size_t>(sz));
                    if (seh::UnboxCopy(api, res, buf.data(), buf.size())) {
                        DecodeValueIntoMember(api, pCls, buf.data(), buf.size(), false, res, me);
                    }
                } else {
                    me.displayValue = "<value>";
                }
            }
        } else {
            DecodeValueIntoMember(api, pCls, nullptr, 0, true, res, me);
        }
        if (me.isBoxedValueType && me.refObjId != 0 && me.canWrite) {
            std::string path;
            path.reserve(ownerTitle.size() + 1 + me.name.size());
            path.append(ownerTitle);
            path.push_back('.');
            path.append(me.name);
            structParents[me.refObjId] = {objId, staticClassPtr, me, std::move(path)};
        }
        return true;
    }

    // ---------- Array / IList Element Write (H8 reversible backup + B3 managed barrier) ----------

    bool CaptureBoxedObjectAsLossless(const CabbirdIl2CppApiV2& api, Il2CppObject* cur, LosslessValue& outVal) {
        outVal = {};
        if (!cur) {
            outVal.isRef = true;
            outVal.isNullRef = true;
            outVal.valid = true;
            return true;
        }
        auto* cCls = seh::ObjectGetClass(api, cur);
        if (cCls && api.il2cpp_class_is_valuetype(cCls)) {
            if (IsBlittableValueType(api, cCls)) {
                uint32_t al = 0;
                const int32_t sz = api.il2cpp_class_value_size(cCls, &al);
                if (sz <= 0 || sz > kMaxValueTypeSize) return false;
                outVal.rawBytes.assign(static_cast<size_t>(sz), 0);
                if (!seh::UnboxCopy(api, cur, outVal.rawBytes.data(), outVal.rawBytes.size())) return false;
                outVal.valueCls = cCls;
                outVal.valid = true;
                return true;
            }
            outVal.isBoxedValueType = true;
            outVal.valueCls = cCls;
            outVal.refObjId = TrackObject(api, cur, false);
            outVal.valid = (outVal.refObjId != 0);
            return outVal.valid;
        }
        outVal.isRef = true;
        outVal.refObjId = TrackObject(api, cur, false);
        outVal.valid = (outVal.refObjId != 0);
        return outVal.valid;
    }

    bool WriteArrayElement(const CabbirdIl2CppApiV2& api, uint64_t objId, int32_t index,
                           std::string_view newText, std::string& outError, bool recordBackup = true,
                           const ExpectedArrayElement* expected = nullptr) {
        ClearError();
        outError.clear();
        Il2CppObject* obj = ResolveObject(api, objId);
        if (!obj) {
            RecordError(outError, InspectorErrorCode::ObjectDead, "Target collection is no longer alive");
            return false;
        }
        auto* cls = seh::ObjectGetClass(api, obj);
        if (!cls) { outError = "Invalid object class"; return false; }

        const bool verifyExpected = (expected != nullptr && expected->enabled);
        auto failTargetChanged = [&]() -> bool {
            RecordError(outError, InspectorErrorCode::CollectionTargetChanged,
                        "Target collection element changed since snapshot; refresh before editing");
            return false;
        };
        auto checkExpectedObject = [&](Il2CppObject* curObj) -> bool {
            if (!verifyExpected) return true;
            if (expected->expectedStringObjId != 0) {
                Il2CppObject* expStr = ResolveObject(api, expected->expectedStringObjId);
                if (!expStr || !curObj) return false;
                if (curObj == expStr) return true;
                auto* expCls = seh::ObjectGetClass(api, expStr);
                auto* curCls = seh::ObjectGetClass(api, curObj);
                if (!expCls || !curCls || expCls != meta.clsString || curCls != meta.clsString) return false;
                return CompareIl2CppStringsExact(api, curObj, expStr) == ValueCompareResult::Match;
            }
            if (expected->expectedRefObjId != 0) {
                Il2CppObject* expObj = ResolveObject(api, expected->expectedRefObjId);
                if (!expObj || !curObj) return false;
                if (curObj == expObj) return true;
                auto* expCls = seh::ObjectGetClass(api, expObj);
                auto* curCls = seh::ObjectGetClass(api, curObj);
                if (!expCls || !curCls || expCls != curCls) return false;
                if (expCls == meta.clsString) {
                    return CompareIl2CppStringsExact(api, curObj, expObj) == ValueCompareResult::Match;
                }
                if (!api.il2cpp_class_is_valuetype(expCls)) return false;
                if (meta.mObjEquals) return CompareManagedObjects(api, curObj, expObj) == ValueCompareResult::Match;
                if (IsBlittableValueType(api, expCls)) {
                    uint32_t al = 0;
                    const int32_t sz = api.il2cpp_class_value_size(expCls, &al);
                    if (sz <= 0 || sz > kMaxValueTypeSize) return false;
                    std::vector<uint8_t> ba(static_cast<size_t>(sz), 0), bb(static_cast<size_t>(sz), 0);
                    return seh::UnboxCopy(api, curObj, ba.data(), ba.size()) &&
                           seh::UnboxCopy(api, expObj, bb.data(), bb.size()) &&
                           std::memcmp(ba.data(), bb.data(), ba.size()) == 0;
                }
                return false;
            }
            if (expected->expectNullRef) return curObj == nullptr;
            if (expected->hasExpectedValue) {
                if (!curObj) return false;
                auto* cCls = seh::ObjectGetClass(api, curObj);
                if (!cCls) return false;
                // H2: Never compare strings using truncated display text (2048 chars);
                // always use exact full-length UTF-16 comparison (handles >2048 chars, embedded NUL, and read errors).
                if (cCls == meta.clsString) {
                    return CompareIl2CppStringToUtf8Exact(api, curObj, expected->expectedEditText) == ValueCompareResult::Match;
                }
                MemberEntry tmp{};
                if (api.il2cpp_class_is_valuetype(cCls)) {
                    if (!IsBlittableValueType(api, cCls)) {
                        DecodeValueIntoMember(api, cCls, nullptr, 0, false, curObj, tmp);
                    } else {
                        uint32_t al = 0;
                        const int32_t sz = api.il2cpp_class_value_size(cCls, &al);
                        if (sz <= 0 || sz > kMaxValueTypeSize) return false;
                        std::vector<uint8_t> buf(static_cast<size_t>(sz), 0);
                        if (!seh::UnboxCopy(api, curObj, buf.data(), buf.size())) return false;
                        DecodeValueIntoMember(api, cCls, buf.data(), buf.size(), false, curObj, tmp);
                    }
                } else {
                    DecodeValueIntoMember(api, cCls, nullptr, 0, true, curObj, tmp);
                }
                return tmp.editText == expected->expectedEditText;
            }
            return true;
        };

        const std::string entryKey = "[" + std::to_string(index) + "]";
        CollectionEditBackup* existingBackup = nullptr;
        if (recordBackup) {
            if (auto cit = originalCollectionItems.find(objId); cit != originalCollectionItems.end()) {
                if (auto eit = cit->second.find(entryKey); eit != cit->second.end()) {
                    existingBackup = &eit->second;
                }
            }
        }

        auto commitBackup = [&](CollectionKind kind, LosslessValue curVal, LosslessValue writtenVal,
                                bool stillOwnedByPlugin, int32_t listCount = -1,
                                std::vector<ListAnchor> listAnchors = {}) {
            if (!recordBackup) return;
            if (!existingBackup) {
                CollectionEditBackup cb{};
                cb.kind = kind;
                cb.index = index;
                cb.original = std::move(curVal);
                cb.lastWritten = std::move(writtenVal);
                cb.expectedListCount = listCount;
                cb.listAnchors = std::move(listAnchors);
                if (cb.original.refObjId) PinBackupRef(cb.original.refObjId);
                if (cb.lastWritten.refObjId) PinBackupRef(cb.lastWritten.refObjId);
                PinListAnchors(cb.listAnchors);
                PinBackupRef(objId);
                originalCollectionItems[objId].emplace(entryKey, std::move(cb));
            } else if (stillOwnedByPlugin) {
                const uint64_t oldWrittenRef = existingBackup->lastWritten.refObjId;
                const auto oldAnchors = std::move(existingBackup->listAnchors);
                existingBackup->lastWritten = std::move(writtenVal);
                existingBackup->expectedListCount = listCount;
                existingBackup->listAnchors = std::move(listAnchors);
                if (existingBackup->lastWritten.refObjId) PinBackupRef(existingBackup->lastWritten.refObjId);
                PinListAnchors(existingBackup->listAnchors);
                if (oldWrittenRef) UnpinBackupRef(oldWrittenRef);
                UnpinListAnchors(oldAnchors);
            } else {
                // H1/H2: Game externally shifted/modified this slot since our last write.
                // Re-baseline backup to the live game value so restore never reverts to stale pre-shift data.
                const uint64_t oldOrigRef = existingBackup->original.refObjId;
                const uint64_t oldWrittenRef = existingBackup->lastWritten.refObjId;
                const auto oldAnchors = std::move(existingBackup->listAnchors);
                existingBackup->kind = kind;
                existingBackup->index = index;
                existingBackup->original = std::move(curVal);
                existingBackup->lastWritten = std::move(writtenVal);
                existingBackup->expectedListCount = listCount;
                existingBackup->listAnchors = std::move(listAnchors);
                if (existingBackup->original.refObjId) PinBackupRef(existingBackup->original.refObjId);
                if (existingBackup->lastWritten.refObjId) PinBackupRef(existingBackup->lastWritten.refObjId);
                PinListAnchors(existingBackup->listAnchors);
                if (oldOrigRef) UnpinBackupRef(oldOrigRef);
                if (oldWrittenRef) UnpinBackupRef(oldWrittenRef);
                UnpinListAnchors(oldAnchors);
            }
        };

        // Native C# Array
        if (api.il2cpp_class_get_element_class(cls) != nullptr &&
            api.v1.il2cpp_class_get_parent(cls) &&
            std::strcmp(api.il2cpp_class_get_name(api.v1.il2cpp_class_get_parent(cls)), "Array") == 0) {
            const uint32_t alen = api.v1.il2cpp_array_length(obj);
            if (verifyExpected && expected->expectedListCount >= 0 &&
                static_cast<int32_t>(alen) != expected->expectedListCount) {
                return failTargetChanged();
            }
            if (index < 0 || static_cast<uint32_t>(index) >= alen) {
                outError = "Array index out of range";
                return false;
            }
            auto* elemCls = api.il2cpp_class_get_element_class(cls);
            std::vector<uint8_t> raw;
            Il2CppObject* refVal = nullptr;
            bool isRef = false;
            if (!ParseValueBuffer(api, elemCls, newText, raw, refVal, isRef)) {
                RecordError(outError, InspectorErrorCode::InvalidValueFormat,
                            "Invalid value format for " + ClassFullName(api, elemCls));
                return false;
            }

            // H2: Always read current array element before mutating so we verify snapshot target
            // identity, capture a lossless original, and verify ownership via 3-way compare on repeat edits.
            LosslessValue curVal{};
            LosslessValue writtenVal{};
            bool stillOwnedByPlugin = false;
            if (recordBackup || verifyExpected) {
                if (isRef) {
                    Il2CppObject* curRef = nullptr;
                    if (!ArrayReadRef(api, obj, static_cast<uint32_t>(index), &curRef)) {
                        RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                                    "Cannot read original array element for backup");
                        return false;
                    }
                    if (!checkExpectedObject(curRef)) return failTargetChanged();
                    if (recordBackup) {
                        if (existingBackup) {
                            const auto cmp = existingBackup->lastWritten.valid
                                ? CompareLosslessValue(api, curRef, existingBackup->lastWritten)
                                : ValueCompareResult::Unverified;
                            if (cmp == ValueCompareResult::Unverified) {
                                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                            "Cannot verify existing array backup before repeat edit");
                                return false;
                            }
                            stillOwnedByPlugin = (cmp == ValueCompareResult::Match);
                        }
                        if (!existingBackup || !stillOwnedByPlugin) {
                            curVal.isRef = true;
                            curVal.isNullRef = (curRef == nullptr);
                            curVal.refObjId = curRef ? TrackObject(api, curRef, false) : 0;
                            curVal.valid = (curRef == nullptr || curVal.refObjId != 0);
                        }
                        writtenVal.isRef = true;
                        writtenVal.isNullRef = (refVal == nullptr);
                        writtenVal.refObjId = refVal ? TrackObject(api, refVal, false) : 0;
                        writtenVal.valid = (refVal == nullptr || writtenVal.refObjId != 0);
                    }
                } else if (IsBlittableValueType(api, elemCls)) {
                    const size_t base = ArrayElemBase(api);
                    uint32_t al = 0;
                    const int32_t elemSize = api.il2cpp_class_value_size(elemCls, &al);
                    if (!base || elemSize <= 0 || elemSize > kMaxValueTypeSize ||
                        static_cast<size_t>(elemSize) != raw.size()) {
                        RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                                    "Cannot determine array element layout for backup");
                        return false;
                    }
                    std::vector<uint8_t> curBytes(static_cast<size_t>(elemSize), 0);
                    if (!seh::ReadRaw(reinterpret_cast<uintptr_t>(obj) + base +
                                      static_cast<size_t>(index) * static_cast<size_t>(elemSize),
                                      curBytes.data(), curBytes.size())) {
                        RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                                    "Cannot read original array element for backup");
                        return false;
                    }
                    if (verifyExpected) {
                        if (expected->expectedRefObjId != 0 || expected->expectedStringObjId != 0 || expected->expectNullRef) return failTargetChanged();
                        if (expected->hasExpectedValue) {
                            MemberEntry tmp{};
                            DecodeValueIntoMember(api, elemCls, curBytes.data(), curBytes.size(), false, nullptr, tmp);
                            if (tmp.editText != expected->expectedEditText) return failTargetChanged();
                        }
                    }
                    if (recordBackup) {
                        if (existingBackup) {
                            const auto cmp = existingBackup->lastWritten.valid
                                ? CompareRawBytes(curBytes, elemCls, existingBackup->lastWritten)
                                : ValueCompareResult::Unverified;
                            if (cmp == ValueCompareResult::Unverified) {
                                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                            "Cannot verify existing array backup before repeat edit");
                                return false;
                            }
                            stillOwnedByPlugin = (cmp == ValueCompareResult::Match);
                        }
                        if (!existingBackup || !stillOwnedByPlugin) {
                            curVal.rawBytes = std::move(curBytes);
                            curVal.valueCls = elemCls;
                            curVal.valid = true;
                        }
                        writtenVal.rawBytes = raw;
                        writtenVal.valueCls = elemCls;
                        writtenVal.valid = true;
                    }
                } else {
                    // B3/H2: Non-blittable value-type array — read via managed Array.GetValue so inner refs stay GC-rooted
                    Il2CppObject* curBoxed = nullptr;
                    int32_t idxArg = index;
                    void* gargs[]{&idxArg};
                    if (!meta.mArrayGetValue || !seh::InvokeVirtual(api, meta.mArrayGetValue, obj, gargs, &curBoxed) || !curBoxed) {
                        RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                                    "Cannot capture non-blittable array element for backup");
                        return false;
                    }
                    if (!checkExpectedObject(curBoxed)) return failTargetChanged();
                    if (recordBackup) {
                        if (existingBackup) {
                            const auto cmp = existingBackup->lastWritten.valid
                                ? CompareLosslessValue(api, curBoxed, existingBackup->lastWritten)
                                : ValueCompareResult::Unverified;
                            if (cmp == ValueCompareResult::Unverified) {
                                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                            "Cannot verify existing non-blittable array backup before repeat edit");
                                return false;
                            }
                            stillOwnedByPlugin = (cmp == ValueCompareResult::Match);
                        }
                        if (!existingBackup || !stillOwnedByPlugin) {
                            if (!CaptureBoxedObjectAsLossless(api, curBoxed, curVal)) {
                                RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                                            "Cannot capture non-blittable array element for backup");
                                return false;
                            }
                        }
                        if (!refVal || !CaptureBoxedObjectAsLossless(api, refVal, writtenVal)) {
                            RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                                        "Cannot capture written non-blittable array element for verification");
                            return false;
                        }
                    }
                }
                if (recordBackup) {
                    if ((!existingBackup || !stillOwnedByPlugin) && !curVal.valid) {
                        RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                                    "Cannot capture original array element for backup");
                        return false;
                    }
                    if (!writtenVal.valid) {
                        RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                                    "Cannot capture written array element for verification");
                        return false;
                    }
                }
            }

            if (isRef) {
                if (!SetArrayRefElement(api, obj, static_cast<uint32_t>(index), refVal)) {
                    RecordError(outError, InspectorErrorCode::WriteFailed, "Array reference write failed");
                    return false;
                }
            } else if (!IsBlittableValueType(api, elemCls)) {
                // B3/H7: Never use raw memcpy or seh::BoxValue on value-type arrays containing managed references!
                Il2CppObject* boxedArg = refVal;
                if (!boxedArg) {
                    RecordError(outError, InspectorErrorCode::WriteFailed, "Non-blittable struct array element requires a boxed #<objId> value");
                    return false;
                }
                if (!SetArrayRefElement(api, obj, static_cast<uint32_t>(index), boxedArg)) {
                    RecordError(outError, InspectorErrorCode::WriteFailed, "Managed Array.SetValue failed for non-blittable struct array");
                    return false;
                }
            } else {
                const size_t base = ArrayElemBase(api);
                uint32_t al = 0;
                const int32_t elemSize = api.il2cpp_class_value_size(elemCls, &al);
                if (!base || elemSize <= 0 || static_cast<size_t>(elemSize) != raw.size()) {
                    RecordError(outError, InspectorErrorCode::WriteFailed, "Array element storage size mismatch");
                    return false;
                }
                if (!seh::WriteRaw(reinterpret_cast<uintptr_t>(obj) + base +
                                   static_cast<size_t>(index) * static_cast<size_t>(elemSize),
                                   raw.data(), raw.size())) {
                    RecordError(outError, InspectorErrorCode::WriteFailed, "Array value write failed");
                    return false;
                }
            }

            commitBackup(CollectionKind::Array, std::move(curVal), std::move(writtenVal), stillOwnedByPlugin);
            return true;
        }

        // IList (List<T>, etc.)
        if (meta.clsIList && meta.mIListGetItem && meta.mIListSetItem &&
            api.v1.il2cpp_class_is_assignable_from(meta.clsIList, cls)) {
            if (verifyExpected && expected->expectedListCount >= 0 &&
                meta.clsICollection && meta.mICollectionGetCount &&
                api.v1.il2cpp_class_is_assignable_from(meta.clsICollection, cls)) {
                int32_t liveCnt = -1;
                Il2CppObject* cntBox = nullptr;
                if (!seh::InvokeVirtual(api, meta.mICollectionGetCount, obj, nullptr, &cntBox) ||
                    !cntBox || !seh::UnboxCopy(api, cntBox, &liveCnt, sizeof(liveCnt)) ||
                    liveCnt != expected->expectedListCount) {
                    return failTargetChanged();
                }
            }
            void* gargs[]{&index};
            Il2CppObject* cur = nullptr;
            const bool readOk = seh::InvokeVirtual(api, meta.mIListGetItem, obj, gargs, &cur);
            if (!readOk) {
                RecordError(outError, InspectorErrorCode::CollectionReadFailed,
                            "IList.get_Item failed (index may be out of range)");
                return false;
            }
            if (!checkExpectedObject(cur)) return failTargetChanged();
            // H1: On repeat edit, ALWAYS verify structural context regardless of whether cur matches
            // lastWritten. If the list structurally shifted, refuse the repeat edit so the original
            // unresolved shift backup is never overwritten or silently lost.
            bool stillOwnedByPlugin = false;
            if (existingBackup) {
                const auto valCmp = existingBackup->lastWritten.valid
                    ? CompareLosslessValue(api, cur, existingBackup->lastWritten)
                    : ValueCompareResult::Unverified;
                if (valCmp == ValueCompareResult::Unverified) {
                    RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                "Cannot verify existing list backup before repeat edit");
                    return false;
                }
                const bool hasStructProof =
                    existingBackup->expectedListCount >= 0 || !existingBackup->listAnchors.empty();
                const auto structCmp = hasStructProof
                    ? VerifyListStructuralSnapshot(api, obj, objId, *existingBackup)
                    : ValueCompareResult::Unverified;
                if (structCmp == ValueCompareResult::Unverified) {
                    RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                "Cannot verify list structure before repeat edit");
                    return false;
                }
                if (structCmp == ValueCompareResult::Different) {
                    RecordError(outError, InspectorErrorCode::ListRestoreConflict,
                                "Cannot re-edit list index while an unresolved shift conflict backup exists");
                    return false;
                }
                stillOwnedByPlugin = (valCmp == ValueCompareResult::Match);
            }
            LosslessValue curVal{};
            if (recordBackup && (!existingBackup || !stillOwnedByPlugin)) {
                if (!CaptureBoxedObjectAsLossless(api, cur, curVal) || !curVal.valid) {
                    RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                                "Cannot capture original list element for backup");
                    return false;
                }
            }
            int32_t listCount = -1;
            std::vector<ListAnchor> listAnchors;
            if (recordBackup) {
                if (!CaptureListStructuralSnapshot(api, obj, index, listCount, listAnchors)) {
                    RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                                "Cannot capture list structural context for backup verification");
                    return false;
                }
            }
            Il2CppClass* elemCls = cur ? seh::ObjectGetClass(api, cur) : meta.clsObject;
            if (!elemCls) elemCls = meta.clsObject;
            std::vector<uint8_t> raw;
            Il2CppObject* refVal = nullptr;
            bool isRef = false;
            if (!ParseValueBuffer(api, elemCls, newText, raw, refVal, isRef)) {
                RecordError(outError, InspectorErrorCode::InvalidValueFormat,
                            "Invalid value format for list element");
                return false;
            }
            Il2CppObject* argObj = refVal;
            if (!isRef && !argObj) {
                if (raw.empty() || !IsBlittableValueType(api, elemCls) ||
                    !seh::BoxValue(api, elemCls, raw.data(), raw.size(), &argObj) || !argObj) {
                    outError = "Failed to box value for IList.set_Item";
                    return false;
                }
            }
            // H1: Capture the exact value we are about to write so restore can verify element identity.
            LosslessValue writtenVal{};
            if (recordBackup && (!CaptureBoxedObjectAsLossless(api, argObj, writtenVal) || !writtenVal.valid)) {
                RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                            "Cannot capture written list element for conflict verification");
                return false;
            }
            void* sargs[]{&index, argObj};
            Il2CppObject* dummy = nullptr;
            if (!seh::InvokeVirtual(api, meta.mIListSetItem, obj, sargs, &dummy)) {
                RecordError(outError, InspectorErrorCode::WriteFailed, "IList.set_Item threw an exception");
                return false;
            }
            commitBackup(CollectionKind::List, std::move(curVal), std::move(writtenVal),
                         stillOwnedByPlugin, listCount, std::move(listAnchors));
            return true;
        }

        // M3: Reject index-based writes on IDictionary; require explicit key identity.
        if (meta.clsIDictionary && api.v1.il2cpp_class_is_assignable_from(meta.clsIDictionary, cls)) {
            RecordError(outError, InspectorErrorCode::DictIndexUnsupported,
                        "IDictionary requires explicit key identity (use key:<key> instead of [index])");
            return false;
        }
        outError = "Object is not a writable Array or IList";
        return false;
    }

    ValueCompareResult CompareManagedObjects(const CabbirdIl2CppApiV2& api, Il2CppObject* a, Il2CppObject* b) const {
        if (a == b) return ValueCompareResult::Match;
        if (!a || !b) return ValueCompareResult::Different;
        if (!meta.mObjEquals) return ValueCompareResult::Unverified;
        void* args[]{b};
        Il2CppObject* res = nullptr;
        uint8_t eq = 0;
        if (!seh::InvokeVirtual(api, meta.mObjEquals, a, args, &res) || !res) return ValueCompareResult::Unverified;
        if (!seh::UnboxCopy(api, res, &eq, 1)) return ValueCompareResult::Unverified;
        return eq != 0 ? ValueCompareResult::Match : ValueCompareResult::Different;
    }

    // H2/H3: 3-way exact dictionary key identity comparison.
    // Reference types MUST match by exact object identity (pointer equality) so distinct reference
    // instances with overriding Object.Equals never collide. Boxed value types compare by exact class
    // + managed equality (or exact unboxed bytes when Object.Equals is unavailable).
    ValueCompareResult CompareDictionaryKeys(const CabbirdIl2CppApiV2& api, Il2CppObject* a, Il2CppObject* b) const {
        if (a == b) return ValueCompareResult::Match;
        if (!a || !b) return ValueCompareResult::Different;
        auto* clsA = seh::ObjectGetClass(api, a);
        auto* clsB = seh::ObjectGetClass(api, b);
        if (!clsA || !clsB) return ValueCompareResult::Unverified;
        if (clsA != clsB) return ValueCompareResult::Different;
        if (!api.il2cpp_class_is_valuetype(clsA)) return ValueCompareResult::Different;
        if (meta.mObjEquals) return CompareManagedObjects(api, a, b);
        if (IsBlittableValueType(api, clsA)) {
            uint32_t al = 0;
            const int32_t sz = api.il2cpp_class_value_size(clsA, &al);
            if (sz <= 0 || sz > kMaxValueTypeSize) return ValueCompareResult::Unverified;
            std::vector<uint8_t> ba(static_cast<size_t>(sz), 0);
            std::vector<uint8_t> bb(static_cast<size_t>(sz), 0);
            if (!seh::UnboxCopy(api, a, ba.data(), ba.size()) || !seh::UnboxCopy(api, b, bb.data(), bb.size())) {
                return ValueCompareResult::Unverified;
            }
            return std::memcmp(ba.data(), bb.data(), ba.size()) == 0
                ? ValueCompareResult::Match
                : ValueCompareResult::Different;
        }
        return ValueCompareResult::Unverified;
    }

    static ValueCompareResult CompareRawBytes(const std::vector<uint8_t>& curBytes, Il2CppClass* elemCls,
                                              const LosslessValue& expected) noexcept {
        if (!expected.valid || expected.isRef || expected.isBoxedValueType) return ValueCompareResult::Unverified;
        if (!elemCls || expected.valueCls != elemCls || expected.rawBytes.size() != curBytes.size()) {
            return ValueCompareResult::Unverified;
        }
        return (curBytes.empty() || std::memcmp(curBytes.data(), expected.rawBytes.data(), curBytes.size()) == 0)
            ? ValueCompareResult::Match
            : ValueCompareResult::Different;
    }

    // H2/H4: 3-way lossless value comparison — distinguishes Match, confirmed Different, and Unverified.
    ValueCompareResult CompareLosslessValue(const CabbirdIl2CppApiV2& api, Il2CppObject* cur, const LosslessValue& expected) const {
        if (!expected.valid) return ValueCompareResult::Unverified;
        if (expected.isNullRef) return cur == nullptr ? ValueCompareResult::Match : ValueCompareResult::Different;
        if (!cur) return ValueCompareResult::Different;
        if (expected.isRef) {
            Il2CppObject* expObj = ResolveObject(api, expected.refObjId);
            if (!expObj) return ValueCompareResult::Unverified;
            if (cur == expObj) return ValueCompareResult::Match;
            auto* curCls = seh::ObjectGetClass(api, cur);
            auto* expCls = seh::ObjectGetClass(api, expObj);
            if (!curCls || !expCls) return ValueCompareResult::Unverified;
            if (curCls == meta.clsString && expCls == meta.clsString) {
                return CompareIl2CppStringsExact(api, cur, expObj);
            }
            return ValueCompareResult::Different;
        }
        if (expected.isBoxedValueType) {
            Il2CppObject* expObj = ResolveObject(api, expected.refObjId);
            if (!expObj) return ValueCompareResult::Unverified;
            auto* curCls = seh::ObjectGetClass(api, cur);
            if (!curCls) return ValueCompareResult::Unverified;
            if (expected.valueCls && curCls != expected.valueCls) return ValueCompareResult::Different;
            if (cur == expObj) return ValueCompareResult::Match;
            return CompareManagedObjects(api, cur, expObj);
        }
        if (!expected.valueCls || expected.rawBytes.empty()) return ValueCompareResult::Unverified;
        auto* curCls = seh::ObjectGetClass(api, cur);
        if (!curCls) return ValueCompareResult::Unverified;
        if (curCls != expected.valueCls) return ValueCompareResult::Different;
        std::vector<uint8_t> curBytes(expected.rawBytes.size(), 0);
        if (!seh::UnboxCopy(api, cur, curBytes.data(), curBytes.size())) return ValueCompareResult::Unverified;
        return std::memcmp(curBytes.data(), expected.rawBytes.data(), curBytes.size()) == 0
            ? ValueCompareResult::Match
            : ValueCompareResult::Different;
    }

    bool LookupDictionaryKeyValue(const CabbirdIl2CppApiV2& api, Il2CppObject* dictObj, Il2CppObject* keyObj,
                                  bool& outFound, Il2CppObject*& outVal, std::string& outError,
                                  std::chrono::steady_clock::time_point callerDeadline = {}) const {
        outFound = false;
        outVal = nullptr;
        if (!dictObj || !keyObj) { outError = "Invalid dictionary lookup target"; return false; }
        if (meta.mIDictContains && meta.mIDictGetItem) {
            void* cargs[]{keyObj};
            Il2CppObject* cRes = nullptr;
            uint8_t has = 0;
            if (!seh::InvokeVirtual(api, meta.mIDictContains, dictObj, cargs, &cRes) || !cRes ||
                !seh::UnboxCopy(api, cRes, &has, 1)) {
                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                            "IDictionary.Contains failed during restore verification");
                return false;
            }
            if (!has) {
                outFound = false;
                return true;
            }
            Il2CppObject* valRes = nullptr;
            if (!seh::InvokeVirtual(api, meta.mIDictGetItem, dictObj, cargs, &valRes)) {
                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                            "IDictionary.get_Item failed during restore verification");
                return false;
            }
            outFound = true;
            outVal = valRes;
            return true;
        }
        if (!meta.mIDictGetEnumerator || !meta.mIEnumMoveNext || !meta.mIDictEnumGetKey || !meta.mIDictEnumGetValue) {
            RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                        "IDictionary enumeration unavailable for restore verification");
            return false;
        }
        Il2CppObject* dictEnum = nullptr;
        if (!seh::InvokeVirtual(api, meta.mIDictGetEnumerator, dictObj, nullptr, &dictEnum) || !dictEnum) {
            RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                        "IDictionary.GetEnumerator failed during restore verification");
            return false;
        }
        const auto deadline = ComputeBoundedDeadline(callerDeadline, std::chrono::milliseconds(10));
        int matchCount = 0;
        Il2CppObject* matchedVal = nullptr;
        for (int32_t step = 0; step < 32768; ++step) {
            if ((step & 63) == 0 && std::chrono::steady_clock::now() >= deadline) {
                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                            "Dictionary enumeration timed out during restore verification");
                return false;
            }
            uint8_t moved = 0;
            Il2CppObject* mb = nullptr;
            if (!seh::InvokeVirtual(api, meta.mIEnumMoveNext, dictEnum, nullptr, &mb) || !mb ||
                !seh::UnboxCopy(api, mb, &moved, 1)) {
                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                            "IDictionaryEnumerator.MoveNext failed during restore verification");
                return false;
            }
            if (!moved) {
                if (matchCount > 1) {
                    RecordError(outError, InspectorErrorCode::DictKeyAmbiguous,
                                "Ambiguous dictionary key during restore verification");
                    return false;
                }
                outFound = (matchCount == 1);
                outVal = matchedVal;
                return true;
            }
            Il2CppObject* kObj = nullptr;
            Il2CppObject* vObj = nullptr;
            if (!seh::InvokeVirtual(api, meta.mIDictEnumGetKey, dictEnum, nullptr, &kObj)) {
                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                            "IDictionaryEnumerator.get_Key failed during restore verification");
                return false;
            }
            if (!kObj) continue;
            const auto keyCmp = CompareDictionaryKeys(api, kObj, keyObj);
            if (keyCmp == ValueCompareResult::Unverified) {
                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                            "Cannot verify dictionary key equality during restore verification");
                return false;
            }
            if (keyCmp == ValueCompareResult::Match) {
                if (!seh::InvokeVirtual(api, meta.mIDictEnumGetValue, dictEnum, nullptr, &vObj)) {
                    RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                "IDictionaryEnumerator.get_Value failed during restore verification");
                    return false;
                }
                ++matchCount;
                matchedVal = vObj;
                if (kObj == keyObj) {
                    outFound = true;
                    outVal = vObj;
                    return true;
                }
            }
        }
        RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                    "Dictionary size exceeded verification scan limit");
        return false;
    }

    bool WriteDictionaryEntry(const CabbirdIl2CppApiV2& api, uint64_t objId, int32_t entryIndex,
                              std::string_view keyText, std::string_view newText, std::string& outError,
                              uint64_t expectedKeyObjId = 0, bool hasKeyText = false,
                              bool recordBackup = true,
                              std::chrono::steady_clock::time_point callerDeadline = {}) {
        (void)entryIndex;
        ClearError();
        outError.clear();
        Il2CppObject* obj = ResolveObject(api, objId);
        if (!obj) {
            RecordError(outError, InspectorErrorCode::ObjectDead, "Target dictionary is no longer alive");
            return false;
        }
        auto* cls = seh::ObjectGetClass(api, obj);
        if (!cls || !meta.clsIDictionary || !meta.mIDictGetEnumerator || !meta.mIEnumMoveNext ||
            !meta.mIDictEnumGetKey || !meta.mIDictEnumGetValue || !meta.mIDictSetItem ||
            !api.v1.il2cpp_class_is_assignable_from(meta.clsIDictionary, cls)) {
            outError = "Object is not a writable IDictionary";
            return false;
        }
        // M3: Require explicit key identity (expectedKeyObjId OR hasKeyText, allowing empty string "").
        if (expectedKeyObjId == 0 && !hasKeyText) {
            RecordError(outError, InspectorErrorCode::DictIndexUnsupported,
                        "Dictionary write requires explicit key identity");
            return false;
        }
        Il2CppObject* expectedKeyObj = expectedKeyObjId ? ResolveObject(api, expectedKeyObjId) : nullptr;
        if (expectedKeyObjId != 0 && !expectedKeyObj) {
            RecordError(outError, InspectorErrorCode::ObjectDead, "Dictionary key object is no longer alive");
            return false;
        }
        // M2/H5: Do NOT preemptively fail or treat "#123" as exclusively an object ID when a dictionary
        // may hold literal string key "#123"; text-only lookup always enumerates all entries so ambiguity
        // is reported deterministically regardless of enumeration order.
        bool hasRefSyntax = false;
        uint64_t refSyntaxId = 0;
        Il2CppObject* explicitRefKey = nullptr;
        if (!expectedKeyObj && hasKeyText && !keyText.empty() && keyText[0] == '#') {
            const auto r = std::from_chars(keyText.data() + 1, keyText.data() + keyText.size(), refSyntaxId);
            if (r.ec == std::errc{} && r.ptr == keyText.data() + keyText.size() && refSyntaxId > 0) {
                hasRefSyntax = true;
                explicitRefKey = ResolveObject(api, refSyntaxId);
            }
        }

        const auto dictDeadline = ComputeBoundedDeadline(callerDeadline, std::chrono::milliseconds(10));
        Il2CppObject* dictEnum = nullptr;
        if (!seh::InvokeVirtual(api, meta.mIDictGetEnumerator, obj, nullptr, &dictEnum) || !dictEnum) {
            RecordError(outError, InspectorErrorCode::CollectionReadFailed,
                        "IDictionary.GetEnumerator failed");
            return false;
        }
        Il2CppObject* foundKey = nullptr;
        Il2CppObject* foundVal = nullptr;
        int matchCount = 0;
        bool enumCompleted = false;

        for (int32_t step = 0; step < 32768; ++step) {
            if ((step & 63) == 0 && std::chrono::steady_clock::now() >= dictDeadline) break;
            uint8_t moved = 0;
            Il2CppObject* mb = nullptr;
            if (!seh::InvokeVirtual(api, meta.mIEnumMoveNext, dictEnum, nullptr, &mb) || !mb ||
                !seh::UnboxCopy(api, mb, &moved, 1)) {
                RecordError(outError, InspectorErrorCode::CollectionReadFailed,
                            "IDictionaryEnumerator.MoveNext failed");
                return false;
            }
            if (!moved) {
                enumCompleted = true;
                break;
            }
            Il2CppObject* kObj = nullptr;
            // H3: Always check get_Key return status instead of ignoring failures.
            if (!seh::InvokeVirtual(api, meta.mIDictEnumGetKey, dictEnum, nullptr, &kObj)) {
                RecordError(outError, InspectorErrorCode::CollectionReadFailed,
                            "IDictionaryEnumerator.get_Key failed");
                return false;
            }
            if (!kObj) continue;

            bool matched = false;
            bool exactPointerMatch = false;
            if (expectedKeyObj) {
                // H3: Caller supplied explicit expectedKeyObjId — exact pointer match may exit early.
                const auto cmp = CompareDictionaryKeys(api, kObj, expectedKeyObj);
                if (cmp == ValueCompareResult::Unverified) {
                    RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                "Cannot verify dictionary key identity during lookup");
                    return false;
                }
                matched = (cmp == ValueCompareResult::Match);
                exactPointerMatch = (kObj == expectedKeyObj);
            } else if (hasKeyText) {
                auto* kCls = seh::ObjectGetClass(api, kObj);
                if (!kCls) {
                    RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                "Cannot read dictionary key class during lookup");
                    return false;
                }
                if (kCls == meta.clsString) {
                    // H4: Exact UTF-16 length + content match (never collapses >2048 strings or read errors to "").
                    const auto cmp = CompareIl2CppStringToUtf8Exact(api, kObj, keyText);
                    if (cmp == ValueCompareResult::Unverified) {
                        RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                    "Cannot read dictionary string key during lookup");
                        return false;
                    }
                    matched = (cmp == ValueCompareResult::Match);
                } else if (api.il2cpp_class_is_valuetype(kCls)) {
                    // M3: Typed value-key match (parse keyText as exact key type and compare losslessly)
                    std::vector<uint8_t> kRaw;
                    Il2CppObject* kRef = nullptr;
                    bool kIsRef = false;
                    if (ParseValueBuffer(api, kCls, keyText, kRaw, kRef, kIsRef)) {
                        Il2CppObject* boxedKey = kRef;
                        if (!boxedKey && !kRaw.empty() && IsBlittableValueType(api, kCls)) {
                            seh::BoxValue(api, kCls, kRaw.data(), kRaw.size(), &boxedKey);
                        }
                        if (boxedKey) {
                            const auto cmp = CompareDictionaryKeys(api, kObj, boxedKey);
                            if (cmp == ValueCompareResult::Unverified) {
                                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                            "Cannot verify boxed dictionary key equality during lookup");
                                return false;
                            }
                            matched = (cmp == ValueCompareResult::Match);
                        }
                    }
                } else if (explicitRefKey) {
                    // H5: Text-only "#<id>" lookup NEVER early-breaks so a colliding literal "#<id>"
                    // string key is always detected regardless of dictionary enumeration order.
                    const auto cmp = CompareDictionaryKeys(api, kObj, explicitRefKey);
                    if (cmp == ValueCompareResult::Unverified) {
                        RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                    "Cannot verify reference dictionary key during lookup");
                        return false;
                    }
                    matched = (cmp == ValueCompareResult::Match);
                }
            }
            if (matched) {
                Il2CppObject* vObj = nullptr;
                // H3: Never treat get_Value exception as a genuine null value!
                if (!seh::InvokeVirtual(api, meta.mIDictEnumGetValue, dictEnum, nullptr, &vObj)) {
                    RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                                "Failed to read original dictionary value for backup");
                    return false;
                }
                foundKey = kObj;
                foundVal = vObj;
                ++matchCount;
                if (exactPointerMatch) {
                    enumCompleted = true;
                    break;
                }
            }
        }
        // M2: Refuse ambiguous/unverified match when enumeration stopped early due to budget/limit.
        if (!enumCompleted) {
            RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                        (matchCount == 0)
                            ? "Dictionary enumeration did not complete before finding key"
                            : "Dictionary enumeration did not complete; cannot verify unique key match");
            return false;
        }
        if (matchCount == 0 || !foundKey) {
            if (hasRefSyntax && !explicitRefKey) {
                RecordError(outError, InspectorErrorCode::DictKeyNotFound,
                            "Dictionary key not found (and #" + std::to_string(refSyntaxId) + " is not a live object)");
            } else {
                RecordError(outError, InspectorErrorCode::DictKeyNotFound, "Dictionary key not found");
            }
            return false;
        }
        if (matchCount > 1) {
            RecordError(outError, InspectorErrorCode::DictKeyAmbiguous,
                        "Ambiguous dictionary key; pass expectedKeyObjId for exact identity");
            return false;
        }

        // H3/H4: Capture lossless original dictionary key & value before mutating.
        const uint64_t keyObjId = TrackObject(api, foundKey, false);
        if (recordBackup && keyObjId == 0) {
            RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                        "Failed to acquire backup handle for dictionary key");
            return false;
        }
        std::string existingEntryKey;
        CollectionEditBackup* existingBackup = nullptr;
        if (recordBackup) {
            if (auto cit = originalCollectionItems.find(objId); cit != originalCollectionItems.end()) {
                for (auto& [ek, existing] : cit->second) {
                    if (existing.kind == CollectionKind::Dictionary) {
                        Il2CppObject* existingKey = ResolveObject(api, existing.keyObjId);
                        if (!existingKey) continue;
                        const auto kcmp = CompareDictionaryKeys(api, existingKey, foundKey);
                        if (kcmp == ValueCompareResult::Unverified) {
                            RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                                        "Cannot verify existing dictionary backup key before repeat edit");
                            return false;
                        }
                        if (kcmp == ValueCompareResult::Match) {
                            existingEntryKey = ek;
                            existingBackup = &existing;
                            break;
                        }
                    }
                }
            }
        }
        // H2/H4: On repeat edit, 3-way verify current dictionary value still matches lastWritten before
        // keeping the old backup's original; refuse on Unverified, re-baseline on confirmed Different.
        bool stillOwnedByPlugin = false;
        if (existingBackup) {
            const auto vcmp = existingBackup->lastWritten.valid
                ? CompareLosslessValue(api, foundVal, existingBackup->lastWritten)
                : ValueCompareResult::Unverified;
            if (vcmp == ValueCompareResult::Unverified) {
                RecordError(outError, InspectorErrorCode::BackupVerificationFailed,
                            "Cannot verify existing dictionary backup value before repeat edit");
                return false;
            }
            stillOwnedByPlugin = (vcmp == ValueCompareResult::Match);
        }
        const std::string entryKey = existingEntryKey.empty() ? ("K#" + std::to_string(keyObjId)) : existingEntryKey;
        LosslessValue curVal{};
        if (recordBackup && (!existingBackup || !stillOwnedByPlugin)) {
            if (!CaptureBoxedObjectAsLossless(api, foundVal, curVal) || !curVal.valid) {
                RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                            "Cannot capture original dictionary value for backup");
                return false;
            }
        }

        Il2CppClass* valCls = foundVal ? seh::ObjectGetClass(api, foundVal) : meta.clsObject;
        if (!valCls) valCls = meta.clsObject;
        std::vector<uint8_t> raw;
        Il2CppObject* refVal = nullptr;
        bool isRef = false;
        if (!ParseValueBuffer(api, valCls, newText, raw, refVal, isRef)) {
            if (valCls == meta.clsObject && newText != "null") {
                refVal = api.v1.il2cpp_string_new(std::string(newText).c_str());
                isRef = true;
            } else {
                RecordError(outError, InspectorErrorCode::InvalidValueFormat,
                            "Invalid value format for dictionary entry");
                return false;
            }
        }
        Il2CppObject* argObj = refVal;
        if (!isRef && !argObj) {
            if (raw.empty() || !IsBlittableValueType(api, valCls) ||
                !seh::BoxValue(api, valCls, raw.data(), raw.size(), &argObj) || !argObj) {
                outError = "Failed to box value for IDictionary.set_Item";
                return false;
            }
        }
        // H4: Capture written value before mutating so restore/repeat-edit can verify ownership.
        LosslessValue writtenVal{};
        if (recordBackup && (!CaptureBoxedObjectAsLossless(api, argObj, writtenVal) || !writtenVal.valid)) {
            RecordError(outError, InspectorErrorCode::BackupCaptureFailed,
                        "Cannot capture written dictionary value for restore verification");
            return false;
        }
        void* sargs[]{foundKey, argObj};
        Il2CppObject* dummy = nullptr;
        if (!seh::InvokeVirtual(api, meta.mIDictSetItem, obj, sargs, &dummy)) {
            RecordError(outError, InspectorErrorCode::WriteFailed, "IDictionary.set_Item threw an exception");
            return false;
        }
        if (recordBackup) {
            if (!existingBackup) {
                CollectionEditBackup cb{};
                cb.kind = CollectionKind::Dictionary;
                cb.keyObjId = keyObjId;
                cb.original = std::move(curVal);
                cb.lastWritten = std::move(writtenVal);
                PinBackupRef(cb.keyObjId);
                if (cb.original.refObjId) PinBackupRef(cb.original.refObjId);
                if (cb.lastWritten.refObjId) PinBackupRef(cb.lastWritten.refObjId);
                PinBackupRef(objId);
                originalCollectionItems[objId].emplace(entryKey, std::move(cb));
            } else if (stillOwnedByPlugin) {
                const uint64_t oldWrittenRef = existingBackup->lastWritten.refObjId;
                existingBackup->lastWritten = std::move(writtenVal);
                if (existingBackup->lastWritten.refObjId) PinBackupRef(existingBackup->lastWritten.refObjId);
                if (oldWrittenRef) UnpinBackupRef(oldWrittenRef);
            } else {
                // H4: Game modified this dictionary entry externally -> re-baseline backup cleanly.
                const uint64_t oldOrigRef = existingBackup->original.refObjId;
                const uint64_t oldWrittenRef = existingBackup->lastWritten.refObjId;
                existingBackup->original = std::move(curVal);
                existingBackup->lastWritten = std::move(writtenVal);
                if (existingBackup->original.refObjId) PinBackupRef(existingBackup->original.refObjId);
                if (existingBackup->lastWritten.refObjId) PinBackupRef(existingBackup->lastWritten.refObjId);
                if (oldOrigRef) UnpinBackupRef(oldOrigRef);
                if (oldWrittenRef) UnpinBackupRef(oldWrittenRef);
            }
        }
        return true;
    }

    // ---------- Interactive Method / Constructor / Generic Invocation ----------

    bool InvokeMethod(const CabbirdIl2CppApiV2& api, uint64_t objId, uintptr_t methodPtr,
                      const std::vector<std::string>& argStrings,
                      std::string& outDisplay, uint64_t& outObjId, std::string& outObjLabel,
                      std::string& outError,
                      const MethodEntry* metaHint = nullptr,
                      const std::vector<std::string>& genericArgs = {}) {
        ClearError();
        outDisplay.clear();
        outObjId = 0;
        outObjLabel.clear();
        outError.clear();

        // 1. Synthetic parameterless struct constructor: default(T)
        if (metaHint && metaHint->isSyntheticDefaultCtor) {
            auto* declCls = reinterpret_cast<Il2CppClass*>(metaHint->declaringClassPtr);
            if (!declCls) { outError = "Invalid struct class"; return false; }
            Il2CppObject* created = nullptr;
            if (!seh::ObjectNew(api, declCls, &created) || !created) {
                outError = "Failed to allocate struct instance";
                return false;
            }
            outObjId = TrackObject(api, created, false);
            outObjLabel = ClassFullName(api, declCls);
            outDisplay = "new " + outObjLabel + "() [#" + std::to_string(outObjId) + "]";
            return true;
        }

        const auto* method = reinterpret_cast<const Il2CppMethod*>(methodPtr);
        if (!method) { outError = "Invalid method handle"; return false; }

        const char* mnC = api.v1.il2cpp_method_get_name(method);
        const std::string methodNameStr = mnC ? std::string(mnC) : (metaHint ? metaHint->name : std::string{});
        const bool isCtor = (metaHint && metaHint->isConstructor) || (methodNameStr == ".ctor");
        const uint32_t mFlags = api.v1.il2cpp_method_get_flags(method, nullptr);
        const bool isStatic = (mFlags & kMethodStatic) != 0;
        const uint32_t rawParamCount = api.v1.il2cpp_method_get_param_count(method);
        Il2CppClass* methodDeclCls = api.il2cpp_method_get_class(method);
        const std::string declTypeName = methodDeclCls ? ClassFullName(api, methodDeclCls)
                                                       : (metaHint ? metaHint->declaringType : std::string{});
        if (metaHint && !metaHint->canInvoke) {
            outError = "Method is not invokable";
            return false;
        }
        if (!declTypeName.empty() && !methodNameStr.empty() && IsBlacklistedMember(declTypeName, methodNameStr)) {
            outError = "Method is blacklisted for safety: " + declTypeName + "." + methodNameStr;
            return false;
        }
        if (rawParamCount > 10) {
            outError = "Method has more than 10 parameters";
            return false;
        }

        // 2. Open generic method instantiation via System.Reflection.MethodInfo.MakeGenericMethod
        if (metaHint && metaHint->isGeneric && !genericArgs.empty()) {
            if (!meta.mTypeGetMethods || !meta.mMethodMakeGeneric || !meta.mMethodInvoke || !meta.clsType || !meta.clsObject) {
                outError = "Managed reflection MakeGenericMethod unavailable";
                return false;
            }
            auto* declCls = reinterpret_cast<Il2CppClass*>(metaHint->declaringClassPtr);
            if (!declCls) declCls = methodDeclCls;
            Il2CppObject* sysType = declCls ? api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(declCls)) : nullptr;
            if (!sysType) { outError = "Cannot resolve declaring System.Type"; return false; }

            Il2CppObject* instance = isStatic ? nullptr : ResolveObject(api, objId);
            if (!isStatic && !instance) { outError = "Target instance is no longer alive"; return false; }

            // Build Type[] for generic arguments
            Il2CppObject* typeArr = api.il2cpp_array_new(meta.clsType, genericArgs.size());
            if (!typeArr) { outError = "Failed to allocate generic Type[]"; return false; }
            for (size_t g = 0; g < genericArgs.size(); ++g) {
                Il2CppClass* gCls = ResolveClassByFullName(api, genericArgs[g]);
                if (!gCls && genericArgs[g].find('.') == std::string::npos) {
                    const std::string& gn = genericArgs[g];
                    if (!gCls) gCls = FindClassAny(api, "UnityEngine", gn.c_str());
                    if (!gCls) gCls = FindClassAny(api, "UnityEngine.UI", gn.c_str());
                    if (!gCls) gCls = FindClassAny(api, "System", gn.c_str());
                }
                if (!gCls) { outError = "Generic type not found: " + genericArgs[g]; return false; }
                Il2CppObject* gTypeObj = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(gCls));
                if (!gTypeObj || !SetArrayRefElement(api, typeArr, static_cast<uint32_t>(g), gTypeObj)) {
                    outError = "Failed to populate generic Type[]";
                    return false;
                }
            }

            // Find matching managed MethodInfo on declaring type with strict overload & arity checks
            uint32_t flags = kBindingAllDeclared;
            void* margs[]{&flags};
            Il2CppObject* methodsArr = nullptr;
            if (!seh::InvokeVirtual(api, meta.mTypeGetMethods, sysType, margs, &methodsArr) || !methodsArr) {
                outError = "Type.GetMethods failed";
                return false;
            }
            Il2CppObject* targetMi = nullptr;
            int genericMatches = 0;
            const uint32_t mlen = api.v1.il2cpp_array_length(methodsArr);
            const uint32_t expectedPCount = rawParamCount;
            std::vector<std::string> expectedParamTypes;
            expectedParamTypes.reserve(expectedPCount);
            for (uint32_t pi = 0; pi < expectedPCount; ++pi) {
                expectedParamTypes.push_back(TypeName(api, api.v1.il2cpp_method_get_param(method, pi)));
            }
            for (uint32_t i = 0; i < mlen && i < 1024; ++i) {
                Il2CppObject* mi = nullptr;
                if (!ArrayReadRef(api, methodsArr, i, &mi) || !mi) continue;
                Il2CppObject* no = nullptr;
                if (!seh::InvokeVirtual(api, meta.mMemberGetName, mi, nullptr, &no) || !no) continue;
                if (ReadString(api, no) != metaHint->name) continue;
                uint8_t isGen = 0;
                Il2CppObject* gb = nullptr;
                if (!meta.mMethodIsGenericDef || !seh::InvokeVirtual(api, meta.mMethodIsGenericDef, mi, nullptr, &gb) || !gb ||
                    !seh::UnboxCopy(api, gb, &isGen, 1) || !isGen) continue;
                if (meta.mMethodGetIsStatic) {
                    uint8_t miStatic = 0;
                    Il2CppObject* sb = nullptr;
                    if (!seh::InvokeVirtual(api, meta.mMethodGetIsStatic, mi, nullptr, &sb) || !sb ||
                        !seh::UnboxCopy(api, sb, &miStatic, 1) || (miStatic != 0) != isStatic) continue;
                }
                if (meta.mMethodGetGenericArgs) {
                    Il2CppObject* ga = nullptr;
                    if (!seh::InvokeVirtual(api, meta.mMethodGetGenericArgs, mi, nullptr, &ga) || !ga ||
                        api.v1.il2cpp_array_length(ga) != genericArgs.size()) continue;
                }
                Il2CppObject* pa = nullptr;
                if (!meta.mMethodGetParams || !seh::InvokeVirtual(api, meta.mMethodGetParams, mi, nullptr, &pa) || !pa ||
                    api.v1.il2cpp_array_length(pa) != expectedPCount) continue;
                bool paramsMatch = true;
                if (expectedPCount > 0 && meta.mParamGetType && meta.mTypeGetFullName) {
                    for (uint32_t pi = 0; pi < expectedPCount; ++pi) {
                        Il2CppObject* pInfo = nullptr;
                        Il2CppObject* pTypeObj = nullptr;
                        Il2CppObject* pNameObj = nullptr;
                        if (!ArrayReadRef(api, pa, pi, &pInfo) || !pInfo ||
                            !seh::InvokeVirtual(api, meta.mParamGetType, pInfo, nullptr, &pTypeObj) || !pTypeObj) {
                            paramsMatch = false;
                            break;
                        }
                        if (seh::InvokeVirtual(api, meta.mTypeGetFullName, pTypeObj, nullptr, &pNameObj) && pNameObj) {
                            const std::string actualPt = ReadString(api, pNameObj);
                            if (!actualPt.empty() && !expectedParamTypes[pi].empty() && actualPt != expectedParamTypes[pi]) {
                                paramsMatch = false;
                                break;
                            }
                        }
                    }
                }
                if (!paramsMatch) continue;
                targetMi = mi;
                ++genericMatches;
            }
            if (genericMatches == 0 || !targetMi) { outError = "Managed generic MethodInfo not found"; return false; }
            if (genericMatches > 1) { outError = "Ambiguous generic method overload"; return false; }

            void* mkArgs[]{typeArr};
            Il2CppObject* closedMi = nullptr;
            Il2CppObject* mkExc = nullptr;
            if (!seh::InvokeVirtual(api, meta.mMethodMakeGeneric, targetMi, mkArgs, &closedMi, &mkExc) || !closedMi) {
                if (mkExc && meta.mObjToString) {
                    Il2CppObject* s = nullptr;
                    if (seh::InvokeVirtual(api, meta.mObjToString, mkExc, nullptr, &s) && s) {
                        outError = "MakeGenericMethod: " + ReadString(api, s, 512);
                        return false;
                    }
                }
                outError = "MakeGenericMethod failed (IL2CPP AOT may not have compiled this type instantiation)";
                return false;
            }

            // Build object[] parameters for MethodBase.Invoke
            Il2CppObject* objArgsArr = api.il2cpp_array_new(meta.clsObject, expectedPCount);
            Il2CppObject* closedParamsArr = nullptr;
            if (expectedPCount > 0 && meta.mMethodGetParams) {
                seh::InvokeVirtual(api, meta.mMethodGetParams, closedMi, nullptr, &closedParamsArr);
            }
            for (uint32_t i = 0; i < expectedPCount; ++i) {
                std::string_view argTxt = (i < argStrings.size()) ? std::string_view(argStrings[i]) : std::string_view{};
                if (argTxt.empty() && metaHint && i < metaHint->params.size() &&
                    metaHint->params[i].isOptional && !metaHint->params[i].defaultValue.empty()) {
                    argTxt = metaHint->params[i].defaultValue;
                }
                Il2CppClass* pCls = nullptr;
                if (closedParamsArr && meta.mParamGetType && meta.mTypeGetFullName) {
                    Il2CppObject* pi = nullptr;
                    if (ArrayReadRef(api, closedParamsArr, i, &pi) && pi) {
                        Il2CppObject* pto = nullptr;
                        if (seh::InvokeVirtual(api, meta.mParamGetType, pi, nullptr, &pto) && pto) {
                            Il2CppObject* tno = nullptr;
                            if (seh::InvokeVirtual(api, meta.mTypeGetFullName, pto, nullptr, &tno) && tno) {
                                std::string fn = ReadString(api, tno);
                                if (!fn.empty() && fn.back() == '&') fn.pop_back();
                                pCls = ResolveClassByFullName(api, fn);
                            }
                        }
                    }
                }
                if (!pCls) {
                    const Il2CppType* pt = api.v1.il2cpp_method_get_param(method, i);
                    pCls = pt ? api.il2cpp_class_from_type(pt) : meta.clsObject;
                }
                std::vector<uint8_t> raw;
                Il2CppObject* refObj = nullptr;
                bool isRef = false;
                if (!ParseValueBuffer(api, pCls, argTxt, raw, refObj, isRef)) {
                    outError = "Invalid generic method argument #" + std::to_string(i);
                    return false;
                }
                Il2CppObject* boxedArg = refObj;
                if (!isRef && !boxedArg) {
                    if (!pCls || raw.empty() || !IsBlittableValueType(api, pCls) ||
                        !seh::BoxValue(api, pCls, raw.data(), raw.size(), &boxedArg) || !boxedArg) {
                        outError = "Failed to box generic method argument #" + std::to_string(i);
                        return false;
                    }
                }
                if (!SetArrayRefElement(api, objArgsArr, i, boxedArg)) {
                    outError = "Failed to populate generic method argument #" + std::to_string(i);
                    return false;
                }
            }

            void* invArgs[]{instance, objArgsArr};
            Il2CppObject* ret = nullptr;
            Il2CppObject* invExc = nullptr;
            if (!seh::InvokeVirtual(api, meta.mMethodInvoke, closedMi, invArgs, &ret, &invExc)) {
                if (invExc && meta.mObjToString) {
                    Il2CppObject* s = nullptr;
                    if (seh::InvokeVirtual(api, meta.mObjToString, invExc, nullptr, &s) && s) {
                        outError = "Exception: " + ReadString(api, s, 512);
                        return false;
                    }
                }
                outError = "Generic method invocation failed (may lack AOT code in IL2CPP)";
                return false;
            }
            if (!ret) {
                outDisplay = "null / void (OK)";
            } else {
                auto* rCls = seh::ObjectGetClass(api, ret);
                MemberEntry decoded{};
                if (rCls && api.il2cpp_class_is_valuetype(rCls)) {
                    if (!IsBlittableValueType(api, rCls)) {
                        DecodeValueIntoMember(api, rCls, nullptr, 0, false, ret, decoded);
                    } else {
                        uint32_t al = 0;
                        const int32_t sz = api.il2cpp_class_value_size(rCls, &al);
                        if (sz > 0 && sz <= kMaxValueTypeSize) {
                            std::vector<uint8_t> buf(static_cast<size_t>(sz));
                            if (seh::UnboxCopy(api, ret, buf.data(), buf.size()))
                                DecodeValueIntoMember(api, rCls, buf.data(), buf.size(), false, ret, decoded);
                        }
                    }
                } else {
                    DecodeValueIntoMember(api, rCls, nullptr, 0, true, ret, decoded);
                }
                outDisplay = decoded.displayValue;
                outObjId = decoded.refObjId;
                outObjLabel = decoded.refLabel;
            }
            return true;
        }

        // 3. Normal method or .ctor
        Il2CppObject* instance = nullptr;
        if (isCtor) {
            auto* declCls = (metaHint && metaHint->declaringClassPtr)
                ? reinterpret_cast<Il2CppClass*>(metaHint->declaringClassPtr)
                : api.il2cpp_method_get_class(method);
            if (!declCls || IsClassAbstract(api, declCls)) {
                outError = "Cannot construct abstract or unresolved class";
                return false;
            }
            if (!seh::ObjectNew(api, declCls, &instance) || !instance) {
                outError = "Failed to allocate new instance";
                return false;
            }
        } else if (!isStatic) {
            instance = ResolveObject(api, objId);
            if (!instance) { outError = "Target instance is no longer alive"; return false; }
        }

        const uint32_t pCount = api.v1.il2cpp_method_get_param_count(method);
        if (pCount > kMaxInvokeParams) { outError = "Methods with more than 10 parameters are not supported"; return false; }

        std::vector<std::vector<uint8_t>> rawStorage(pCount);
        std::vector<Il2CppObject*> refSlots(pCount, nullptr);
        std::vector<Il2CppClass*> paramClasses(pCount, nullptr);
        std::vector<bool> paramByRef(pCount, false);
        std::vector<bool> paramIsRefType(pCount, false);
        std::vector<void*> invokeArgs(pCount, nullptr);

        for (uint32_t i = 0; i < pCount; ++i) {
            const Il2CppType* pt = api.v1.il2cpp_method_get_param(method, i);
            if (!pt) { outError = "Invalid parameter type #" + std::to_string(i); return false; }
            const bool byRef = api.il2cpp_type_is_byref(pt);
            Il2CppClass* pCls = api.il2cpp_class_from_type(pt);
            if (!pCls) { outError = "Unresolved parameter class #" + std::to_string(i); return false; }
            paramByRef[i] = byRef;
            paramClasses[i] = pCls;
            const bool isValType = api.il2cpp_class_is_valuetype(pCls);
            paramIsRefType[i] = !isValType;

            std::string_view argTxt = (i < argStrings.size()) ? std::string_view(argStrings[i]) : std::string_view{};
            if (argTxt.empty() && metaHint && i < metaHint->params.size() &&
                metaHint->params[i].isOptional && !metaHint->params[i].defaultValue.empty()) {
                argTxt = metaHint->params[i].defaultValue;
            }

            if (byRef) {
                if (isValType) {
                    // H7: Refuse by-ref non-blittable value types instead of raw stack copying unrooted GC refs.
                    if (!IsBlittableValueType(api, pCls)) {
                        outError = "By-ref non-blittable struct parameter #" + std::to_string(i) + " is not supported";
                        return false;
                    }
                    uint32_t al = 0;
                    const int32_t sz = api.il2cpp_class_value_size(pCls, &al);
                    if (sz <= 0 || sz > 512) {
                        outError = "Unsupported by-ref value size #" + std::to_string(i);
                        return false;
                    }
                    rawStorage[i].assign(static_cast<size_t>(sz), 0);
                    if (!argTxt.empty() && argTxt != "null") {
                        Il2CppObject* dummyRef = nullptr;
                        bool dummyIsRef = false;
                        std::vector<uint8_t> parsed;
                        if (!ParseValueBuffer(api, pCls, argTxt, parsed, dummyRef, dummyIsRef) ||
                            parsed.size() != rawStorage[i].size()) {
                            outError = "Invalid ref argument #" + std::to_string(i) + " (" + TypeName(api, pt) + ")";
                            return false;
                        }
                        rawStorage[i] = std::move(parsed);
                    }
                    invokeArgs[i] = rawStorage[i].data();
                } else {
                    if (!argTxt.empty() && argTxt != "null") {
                        bool dummyIsRef = true;
                        if (!ParseValueBuffer(api, pCls, argTxt, rawStorage[i], refSlots[i], dummyIsRef)) {
                            outError = "Invalid ref argument #" + std::to_string(i) + " (" + TypeName(api, pt) + ")";
                            return false;
                        }
                    }
                    invokeArgs[i] = &refSlots[i];
                }
            } else {
                Il2CppObject* refObj = nullptr;
                bool isRef = false;
                if (!ParseValueBuffer(api, pCls, argTxt, rawStorage[i], refObj, isRef)) {
                    outError = "Invalid argument #" + std::to_string(i) + " (" + TypeName(api, pt) + ")";
                    return false;
                }
                if (isRef) {
                    refSlots[i] = refObj;
                    invokeArgs[i] = static_cast<void*>(refObj);
                } else if (!rawStorage[i].empty()) {
                    invokeArgs[i] = static_cast<void*>(rawStorage[i].data());
                } else if (refObj) {
                    // B3: Non-blittable boxed value type passed via #<objId>
                    refSlots[i] = refObj;
                    invokeArgs[i] = api.v1.il2cpp_object_unbox(refObj);
                } else {
                    outError = "Invalid value argument #" + std::to_string(i) + " (" + TypeName(api, pt) + ")";
                    return false;
                }
            }
        }

        Il2CppObject* ret = nullptr;
        Il2CppObject* exc = nullptr;
        if (!seh::InvokeVirtual(api, method, instance, pCount ? invokeArgs.data() : nullptr, &ret, &exc)) {
            if (exc && meta.mObjToString) {
                Il2CppObject* s = nullptr;
                if (seh::InvokeVirtual(api, meta.mObjToString, exc, nullptr, &s) && s) {
                    RecordError(outError, InspectorErrorCode::InvokeFailed, "Exception: " + ReadString(api, s, 512));
                    return false;
                }
            }
            RecordError(outError, InspectorErrorCode::InvokeFailed, "Method invocation failed or threw an exception");
            return false;
        }

        if (isCtor) {
            outObjId = TrackObject(api, instance, false);
            outObjLabel = ObjectShortLabel(api, instance);
            outDisplay = "new " + outObjLabel + " [#" + std::to_string(outObjId) + "]";
        } else {
            const Il2CppType* rt = api.v1.il2cpp_method_get_return_type(method);
            const std::string retTypeName = TypeName(api, rt);
            if (retTypeName == "System.Void") {
                outDisplay = "void (OK)";
            } else {
                Il2CppClass* rCls = rt ? api.il2cpp_class_from_type(rt) : nullptr;
                MemberEntry decoded{};
                if (rCls && api.il2cpp_class_is_valuetype(rCls)) {
                    if (ret && !IsBlittableValueType(api, rCls)) {
                        DecodeValueIntoMember(api, rCls, nullptr, 0, false, ret, decoded);
                    } else {
                        uint32_t al = 0;
                        const int32_t sz = api.il2cpp_class_value_size(rCls, &al);
                        if (ret && sz > 0 && sz <= kMaxValueTypeSize) {
                            std::vector<uint8_t> buf(static_cast<size_t>(sz));
                            if (seh::UnboxCopy(api, ret, buf.data(), buf.size())) {
                                DecodeValueIntoMember(api, rCls, buf.data(), buf.size(), false, ret, decoded);
                            }
                        } else {
                            decoded.displayValue = "<value>";
                        }
                    }
                } else {
                    DecodeValueIntoMember(api, rCls, nullptr, 0, true, ret, decoded);
                }
                outDisplay = decoded.displayValue;
                outObjId = decoded.refObjId;
                outObjLabel = decoded.refLabel;
            }
        }

        // Append any ref / out parameter write-back values
        for (uint32_t i = 0; i < pCount; ++i) {
            if (!paramByRef[i]) continue;
            MemberEntry outDec{};
            if (paramIsRefType[i]) {
                DecodeValueIntoMember(api, paramClasses[i], nullptr, 0, true, refSlots[i], outDec);
            } else {
                DecodeValueIntoMember(api, paramClasses[i], rawStorage[i].data(), rawStorage[i].size(), false, nullptr, outDec);
            }
            outDisplay += " | out#" + std::to_string(i) + "=" + outDec.displayValue;
            if (outObjId == 0 && outDec.refObjId != 0) {
                outObjId = outDec.refObjId;
                outObjLabel = outDec.refLabel;
            }
        }
        return true;
    }

    // ---------- Quick Shortcuts ----------

    uint64_t ResolveQuickTarget(const CabbirdIl2CppApiV2& api, std::string_view kind,
                                const CabbirdUnityPlayerServiceV1* playerSvc) {
        if (kind == "camera") {
            if (Il2CppObject* cam = GetActiveCamera(api)) {
                return TrackObject(api, GetGameObjectOf(api, cam), false);
            }
        } else if (kind == "eventsystem") {
            if (meta.mEventSystemGetCurrent) {
                Il2CppObject* es = nullptr;
                if (seh::Invoke(api, meta.mEventSystemGetCurrent, nullptr, nullptr, &es) && es && IsAlive(api, es)) {
                    return TrackObject(api, GetGameObjectOf(api, es), false);
                }
            }
        } else if (kind == "player") {
            // Find GameObject closest to player snapshot position (via CharacterController / Animator / Camera proximity)
            Vec3 playerPos{};
            bool hasPlayer = false;
            if (playerSvc && playerSvc->snapshot) {
                CabbirdUnityPlayerSnapshotV1 ps{sizeof(ps)};
                if (cabbird::sdk::Succeeded(playerSvc->snapshot(playerSvc->user, &ps)) &&
                    (ps.flags & CABBIRD_UNITY_PLAYER_V1_VALID) != 0) {
                    playerPos = {ps.position[0], ps.position[1], ps.position[2]};
                    hasPlayer = true;
                }
            }
            if (hasPlayer && meta.mResourcesFindAll && meta.clsSkinnedMeshRenderer) {
                Il2CppObject* sType = api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(meta.clsSkinnedMeshRenderer));
                void* args[]{sType};
                Il2CppObject* arr = nullptr;
                if (sType && seh::Invoke(api, meta.mResourcesFindAll, nullptr, args, &arr) && arr) {
                    Il2CppObject* bestGo = nullptr;
                    double bestD2 = 9.0; // within 3m of player position
                    const uint32_t len = api.v1.il2cpp_array_length(arr);
                    for (uint32_t i = 0; i < len && i < 4096; ++i) {
                        Il2CppObject* smr = nullptr;
                        if (!ArrayReadRef(api, arr, i, &smr) || !smr || !IsAlive(api, smr)) continue;
                        Il2CppObject* tf = GetTransformOf(api, smr);
                        if (!tf) continue;
                        // Walk up to root character transform within 3m
                        Il2CppObject* cur = tf;
                        for (int up = 0; up < 5 && cur; ++up) {
                            UnityVec3 p{};
                            if (InvokeVal(api, meta.mTfGetPos, cur, nullptr, p)) {
                                const double d2 = (FromUnity(p) - playerPos).LengthSq();
                                if (d2 < bestD2) {
                                    bestD2 = d2;
                                    bestGo = GetGameObjectOf(api, cur);
                                }
                            }
                            Il2CppObject* parent = nullptr;
                            if (!meta.mTfGetParent || !seh::Invoke(api, meta.mTfGetParent, cur, nullptr, &parent)) break;
                            cur = parent;
                        }
                    }
                    if (bestGo) return TrackObject(api, bestGo, false);
                }
            }
        }
        return 0;
    }
};

} // namespace object_inspector
