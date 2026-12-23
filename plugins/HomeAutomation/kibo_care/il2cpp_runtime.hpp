#pragma once

#include "cabbird/plugin_support/native_runtime.hpp"

#include <array>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace kibo_care::rt {

using namespace cabbird::plugins::native;

// Kibo Care only needs five small helpers that the shared native runtime does
// not expose. Keep the adapter here instead of copying the whole runtime.
class Runtime final : public cabbird::plugins::native::Runtime {
public:
    using cabbird::plugins::native::Runtime::Runtime;

    [[nodiscard]] ClassInfo* ClassOf(Object* object) const noexcept {
        return object ? Api().v1.il2cpp_object_get_class(object) : nullptr;
    }

    ClassInfo* TryClass(std::string_view full) {
        try { return Class(full); } catch (...) { return nullptr; }
    }

    std::optional<std::int32_t> TryEnum(std::string_view type, std::string_view name) {
        auto* cls = TryClass(type);
        if (!cls || !Matches(Api().v1.il2cpp_class_get_type(cls), "@enum32")) return std::nullopt;
        auto* field = TryField(cls, name, type, true);
        if (!field) return std::nullopt;
        return Static<std::int32_t>(field);
    }

    Object* GetProperty(Object* object, std::string_view name, std::string_view type) {
        Require(object != nullptr, "Managed property receiver is null");
        return Invoke(Method(ClassOf(object), "get_" + std::string(name), type), object);
    }

    template<class T>
    T PropertyValue(Object* object, std::string_view name, std::string_view type = ScalarName<T>()) {
        return Value<T>(GetProperty(object, name, type), type);
    }

    std::vector<std::uint64_t> UInt64s(Object* collection, std::size_t maximum = 100000u) {
        std::vector<std::uint64_t> result;
        for (auto* value : Items(collection, maximum)) {
            if (value) result.push_back(Value<std::uint64_t>(value));
        }
        return result;
    }
};

struct Reply {
    std::int32_t code{};
    Object* payload{};
};

// Managed delegate inbox backed by ConcurrentDictionary<int, object>.set_Item.
// Network callbacks never invoke C++ directly, making hot reload safe.
class ReplyInbox final {
public:
    ReplyInbox() = default;
    ReplyInbox(const ReplyInbox&) = delete;
    ReplyInbox& operator=(const ReplyInbox&) = delete;
    ReplyInbox(ReplyInbox&& other) noexcept
        : dictionary_(std::exchange(other.dictionary_, nullptr)),
          callback_(std::exchange(other.callback_, nullptr)) {}
    ReplyInbox& operator=(ReplyInbox&&) = delete;

    [[nodiscard]] bool Active() const noexcept { return dictionary_ != nullptr; }

    void Create(Runtime& runtime, std::string_view callback_type = "Azur.Gameplay.Core.Net.OnNetMsgCallback") {
        Require(!Active() && !callback_, "Reply inbox already active");
        const auto& api = runtime.Api();
        auto* callback_class = runtime.Class(callback_type);
        runtime.Method(callback_class, "Invoke", "System.Void", {"System.Int32", "System.Object"});
        auto* callback_type_obj =
            runtime.Keep(api.v1.il2cpp_type_get_object(api.v1.il2cpp_class_get_type(callback_class)));
        Require(callback_type_obj != nullptr, "Managed callback type object unavailable");

        auto* dict = runtime.NewGeneric("System.Collections.Concurrent.ConcurrentDictionary`2, mscorlib",
                                        {"System.Int32", "System.Object"});
        Require(dict != nullptr, "Managed reply dictionary allocation failed");
        auto* dict_class = api.v1.il2cpp_object_get_class(dict);
        runtime.Method(dict_class, "set_Item", "System.Void", {"System.Int32", "System.Object"});
        auto* delegate = runtime.Invoke(
            runtime.Method("System.Delegate", "CreateDelegate", "System.Delegate",
                           {"System.Type", "System.Object", "System.String"}, true),
            nullptr, {callback_type_obj, dict, runtime.String("set_Item")});
        Require(runtime.Is(delegate, callback_class), "Managed reply delegate creation failed");

        const auto dict_handle = api.v1.il2cpp_gchandle_new(dict, false);
        Require(dict_handle != nullptr, "Reply dictionary GC handle unavailable");
        const auto cb_handle = api.v1.il2cpp_gchandle_new(delegate, false);
        if (!cb_handle) {
            api.v1.il2cpp_gchandle_free(dict_handle);
            throw std::runtime_error("Reply callback GC handle unavailable");
        }
        dictionary_ = dict_handle;
        callback_ = cb_handle;
    }

    Object* Callback(Runtime& runtime) const {
        Require(callback_ != nullptr, "Reply callback not created");
        auto* target = runtime.Api().v1.il2cpp_gchandle_get_target(callback_);
        Require(target != nullptr, "Reply callback target was released");
        return target;
    }

    std::optional<Reply> Poll(Runtime& runtime) const {
        if (!dictionary_) return std::nullopt;
        auto* dict = runtime.Api().v1.il2cpp_gchandle_get_target(dictionary_);
        Require(dict != nullptr, "Reply dictionary target was released");
        auto* cls = runtime.ClassOf(dict);
        const auto count =
            runtime.Value<std::int32_t>(runtime.Invoke(runtime.Method(cls, "get_Count", "System.Int32"), dict));
        if (count == 0) return std::nullopt;
        const auto keys = runtime.Keys(dict, 4u);
        if (keys.empty()) return std::nullopt;
        const auto code = runtime.Value<std::int32_t>(keys.front());
        auto key = code;
        auto* value = runtime.Invoke(runtime.Method(cls, "get_Item", "System.Object", {"System.Int32"}), dict,
                                     {&key});
        return Reply{code, value};
    }

    void Reset(Runtime& runtime) noexcept {
        const auto& api = runtime.Api().v1;
        if (callback_) api.il2cpp_gchandle_free(std::exchange(callback_, nullptr));
        if (dictionary_) api.il2cpp_gchandle_free(std::exchange(dictionary_, nullptr));
    }

    bool Release(const CabbirdIl2CppServiceV2* service) noexcept {
        std::array<CabbirdIl2CppGCHandleV1, 2> handles{};
        std::size_t count{};
        if (callback_) handles[count++] = callback_;
        if (dictionary_) handles[count++] = dictionary_;
        if (count == 0u) return true;
        if (!service || !service->release_handles ||
            !cabbird::sdk::Succeeded(service->release_handles(service->user, handles.data(), count))) {
            return false;
        }
        callback_ = nullptr;
        dictionary_ = nullptr;
        return true;
    }

private:
    CabbirdIl2CppGCHandleV1 dictionary_{};
    CabbirdIl2CppGCHandleV1 callback_{};
};

} // namespace kibo_care::rt
