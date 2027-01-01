#pragma once

#include "cabbird/sdk/il2cpp.hpp"

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

// Adapted from plugins/KiboSkillAuto/lua_bridge.hpp (AGPL-3.0-only).
namespace starcodex {

using cabbird::sdk::il2cpp::Context;
using cabbird::sdk::il2cpp::Il2CppClass;
using cabbird::sdk::il2cpp::Il2CppObject;
using cabbird::sdk::il2cpp::MethodInfo;

struct LuaCallResult {
    bool ok{false};
    std::string value;
    std::string error;
};

class LuaBridge final {
public:
    static constexpr std::size_t kMaxStringUtf16 = 512u * 1024u;
    static constexpr std::uint32_t kMethodAttrStatic = 0x0010u;

    LuaBridge() noexcept = default;

    void Reset() noexcept {
        bound_ = false;
        klass_ = nullptr;
        is_started_ = nullptr;
        is_started_static_ = false;
        do_string_ = nullptr;
        do_string_static_ = false;
        do_string_argc_ = 0;
        last_error_.clear();
    }

    const std::string& LastError() const noexcept { return last_error_; }

    bool EnsureBound(const CabbirdIl2CppApiV2& api) {
        if (bound_ && klass_ && is_started_ && do_string_) return true;
        Reset();
        const Context ctx(api.v1);
        klass_ = ctx.FindClass("Assembly-CSharp", "Lens.Framework.Managers", "LuaManager");
        if (!klass_) {
            klass_ = ctx.FindClass("Assembly-CSharp.dll", "Lens.Framework.Managers", "LuaManager");
        }
        if (!klass_) {
            klass_ = ctx.FindClassAnyImage("Lens.Framework.Managers", "LuaManager");
        }
        if (!klass_) {
            last_error_ = "LuaManager class not loaded";
            return false;
        }

        is_started_ = ctx.FindMethodBySignature(klass_, "IsLuaStarted", {});
        if (!is_started_) {
            is_started_ = ctx.FindMethod(klass_, "IsLuaStarted", 0);
        }
        if (!is_started_) {
            last_error_ = "LuaManager.IsLuaStarted() not found";
            return false;
        }
        is_started_static_ = IsStaticMethod(api.v1, is_started_);

        // Prefer 1-arg DoString(string), fallback to 2-arg and 3-arg xLua overloads.
        if (auto* m1 = ctx.FindMethodBySignature(klass_, "DoString", {"System.String"})) {
            do_string_ = m1;
            do_string_argc_ = 1;
        } else if (auto* m2 = ctx.FindMethodBySignature(klass_, "DoString", {"System.String", "System.String"})) {
            do_string_ = m2;
            do_string_argc_ = 2;
        } else if (auto* m3 = ctx.FindMethodBySignature(
                       klass_, "DoString", {"System.String", "System.String", "XLua.LuaTable"})) {
            do_string_ = m3;
            do_string_argc_ = 3;
        } else if (auto* mf = ctx.FindMethod(klass_, "DoString", 1)) {
            do_string_ = mf;
            do_string_argc_ = 1;
        } else if (auto* mf2 = ctx.FindMethod(klass_, "DoString", 2)) {
            do_string_ = mf2;
            do_string_argc_ = 2;
        } else if (auto* mf3 = ctx.FindMethod(klass_, "DoString", 3)) {
            do_string_ = mf3;
            do_string_argc_ = 3;
        }

        if (!do_string_) {
            last_error_ = "LuaManager.DoString(...) not found";
            return false;
        }
        do_string_static_ = IsStaticMethod(api.v1, do_string_);
        bound_ = true;
        return true;
    }

    bool IsLuaStarted(const CabbirdIl2CppApiV2& api) {
        if (!EnsureBound(api)) return false;
        const Context ctx(api.v1);
        Il2CppObject* inst = nullptr;
        if (!is_started_static_) {
            inst = FindSingletonInstance(api, ctx, klass_);
            if (!inst) {
                last_error_ = "LuaManager instance is null";
                return false;
            }
        }
        Il2CppObject* res = nullptr;
        Il2CppObject* exc = nullptr;
        if (!ctx.Invoke(is_started_, inst, nullptr, &res, &exc) || !res) {
            last_error_ = exc ? "IsLuaStarted threw exception" : "IsLuaStarted returned null";
            return false;
        }
        void* raw = api.v1.il2cpp_object_unbox(res);
        if (!raw) {
            last_error_ = "IsLuaStarted unbox failed";
            return false;
        }
        return (*static_cast<const std::uint8_t*>(raw)) != 0;
    }

    LuaCallResult DoString(const CabbirdIl2CppApiV2& api, std::string_view lua_code,
                           std::string_view chunk_name = "kibo_skill_auto") {
        LuaCallResult out{};
        if (!EnsureBound(api)) {
            out.error = last_error_;
            return out;
        }
        if (lua_code.find('\0') != std::string_view::npos) {
            out.error = "Lua source contains NUL byte";
            return out;
        }
        const Context ctx(api.v1);
        Il2CppObject* inst = nullptr;
        if (!do_string_static_) {
            inst = FindSingletonInstance(api, ctx, klass_);
            if (!inst) {
                out.error = "LuaManager instance is null";
                last_error_ = out.error;
                return out;
            }
        }

        Il2CppObject* code_str = NewIl2CppString(api, lua_code);
        if (!code_str) {
            out.error = "Failed to allocate IL2CPP string for Lua code";
            return out;
        }
        Il2CppObject* chunk_str = (do_string_argc_ >= 2) ? NewIl2CppString(api, chunk_name) : nullptr;
        void* args[3]{code_str, chunk_str, nullptr};

        Il2CppObject* ret = nullptr;
        Il2CppObject* exc = nullptr;
        if (!ctx.Invoke(do_string_, inst, args, &ret, &exc)) {
            out.error = exc ? "DoString threw managed exception" : "DoString invocation failed";
            if (exc) {
                auto msg = ReadExceptionMessage(api, ctx, exc);
                if (!msg.empty()) {
                    out.error.append(": ");
                    out.error.append(msg);
                }
            }
            last_error_ = out.error;
            return out;
        }

        if (!ret) {
            out.ok = true;
            return out;
        }

        // xLua DoString returns System.Object[]; verify array API and runtime type before indexing.
        if (!api.v1.il2cpp_array_length || !api.v1.il2cpp_object_get_class || !api.v1.il2cpp_class_get_type) {
            out.error = "IL2CPP array inspection API unavailable";
            return out;
        }
        auto* ret_cls = api.v1.il2cpp_object_get_class(ret);
        const std::string ret_type = ret_cls ? ctx.TypeName(api.v1.il2cpp_class_get_type(ret_cls)) : std::string{};
        if (ret_type.size() < 2 || ret_type.compare(ret_type.size() - 2, 2, "[]") != 0) {
            out.ok = true;
            return out;
        }
        const auto len = api.v1.il2cpp_array_length(ret);
        if (len == 0) {
            out.ok = true;
            return out;
        }
        Il2CppObject* elem = nullptr;
        if (!ctx.ArrayReferenceAt(ret, 0, &elem)) {
            out.error = "DoString result[0] unreadable";
            return out;
        }
        if (!elem) {
            out.ok = true;
            return out;
        }

        auto* elem_cls = api.v1.il2cpp_object_get_class(elem);
        if (elem_cls) {
            const std::string cname = ctx.TypeName(api.v1.il2cpp_class_get_type(elem_cls));
            if (cname == "System.String") {
                if (auto s = ctx.ReadString(elem, kMaxStringUtf16)) {
                    out.value = std::move(*s);
                    out.ok = true;
                    return out;
                }
                out.error = "Failed to read returned System.String";
                return out;
            }
            if (cname == "System.Boolean") {
                const void* p = api.v1.il2cpp_object_unbox(elem);
                out.value = (p && *static_cast<const std::uint8_t*>(p) != 0) ? "true" : "false";
                out.ok = true;
                return out;
            }
            if (cname == "System.Int64" || cname == "System.Int32") {
                const void* p = api.v1.il2cpp_object_unbox(elem);
                if (p) {
                    const std::int64_t val = (cname == "System.Int64")
                        ? *static_cast<const std::int64_t*>(p)
                        : static_cast<std::int64_t>(*static_cast<const std::int32_t*>(p));
                    out.value = std::to_string(val);
                    out.ok = true;
                    return out;
                }
            }
        }
        // Fallback: call ToString() if present
        if (elem_cls) {
            if (const auto* ts = ctx.FindMethod(elem_cls, "ToString", 0)) {
                Il2CppObject* s_obj = nullptr;
                if (ctx.Invoke(ts, elem, nullptr, &s_obj) && s_obj) {
                    if (auto s = ctx.ReadString(s_obj, kMaxStringUtf16)) {
                        out.value = std::move(*s);
                        out.ok = true;
                        return out;
                    }
                }
            }
        }
        out.ok = true;
        return out;
    }

private:
    static bool IsStaticMethod(const CabbirdIl2CppApiV1& api, const MethodInfo* method) noexcept {
        if (!method || !api.il2cpp_method_get_flags) return false;
        std::uint32_t impl_flags = 0;
        const std::uint32_t flags = api.il2cpp_method_get_flags(method, &impl_flags);
        return (flags & kMethodAttrStatic) != 0;
    }

    static Il2CppObject* NewIl2CppString(const CabbirdIl2CppApiV2& api, std::string_view sv) noexcept {
        if (sv.empty()) return api.v1.il2cpp_string_new("");
        if (api.il2cpp_string_new_len) {
            return api.il2cpp_string_new_len(sv.data(), static_cast<std::uint32_t>(sv.size()));
        }
        std::string owned(sv);
        return api.v1.il2cpp_string_new(owned.c_str());
    }

    static Il2CppObject* FindSingletonInstance(const CabbirdIl2CppApiV2& api, const Context& ctx,
                                               Il2CppClass* klass) noexcept {
        static constexpr const char* kGetters[] = {"get_Instance", "get_instance", "get__instance", "GetInstance"};
        static constexpr const char* kFields[] = {"Instance", "instance", "_instance", "m_instance", "s_instance"};
        for (Il2CppClass* c = klass; c; c = api.v1.il2cpp_class_get_parent(c)) {
            for (const char* name : kGetters) {
                if (const auto* m = ctx.FindMethod(c, name, 0)) {
                    if (!IsStaticMethod(api.v1, m)) continue;
                    Il2CppObject* obj = nullptr;
                    if (ctx.Invoke(m, nullptr, nullptr, &obj) && obj) return obj;
                }
            }
            if (api.v1.il2cpp_field_static_get_value && api.v1.il2cpp_field_get_flags) {
                for (const char* fname : kFields) {
                    if (auto* f = api.v1.il2cpp_class_get_field_from_name(c, fname)) {
                        if ((api.v1.il2cpp_field_get_flags(f) & kMethodAttrStatic) == 0) continue;
                        Il2CppObject* obj = nullptr;
                        api.v1.il2cpp_field_static_get_value(f, &obj);
                        if (obj) return obj;
                    }
                }
            }
        }
        return nullptr;
    }

    static std::string ReadExceptionMessage(const CabbirdIl2CppApiV2& api, const Context& ctx,
                                            Il2CppObject* exc) {
        if (!exc) return {};
        auto* ec = api.v1.il2cpp_object_get_class(exc);
        if (!ec) return {};
        if (const auto* gm = ctx.FindMethod(ec, "get_Message", 0)) {
            Il2CppObject* s_obj = nullptr;
            if (ctx.Invoke(gm, exc, nullptr, &s_obj) && s_obj) {
                if (auto s = ctx.ReadString(s_obj, 2048)) return *s;
            }
        }
        return {};
    }

    bool bound_{false};
    Il2CppClass* klass_{nullptr};
    const MethodInfo* is_started_{nullptr};
    bool is_started_static_{false};
    const MethodInfo* do_string_{nullptr};
    bool do_string_static_{false};
    int do_string_argc_{0};
    std::string last_error_;
};

} // namespace starcodex
