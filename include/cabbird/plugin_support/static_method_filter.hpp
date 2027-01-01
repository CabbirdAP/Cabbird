#pragma once

#include "cabbird/sdk/hook.hpp"
#include <atomic>

namespace cabbird::plugins {

// One static void method per owner type and plugin generation. The first
// argument is a managed reference. The other arguments are passed through.
template<class Owner, class... Tail>
class StaticMethodFilter final {
    using Object = CabbirdIl2CppObjectV1;
    using Method = CabbirdMethodInfoV1;
    using Hook = sdk::UnityMethodHook<void(Object*, Tail..., const Method*)>;
public:
    bool Bind(const sdk::Host& host) noexcept {
        service_ = host.QuerySized<CabbirdUnityMethodHookServiceV2>(
            CABBIRD_UNITY_METHOD_HOOK_SERVICE_V2_ID, sizeof(CabbirdUnityMethodHookServiceV2),
            CABBIRD_UNITY_METHOD_HOOK_SERVICE_V2_VERSION);
        return service_ && service_->create_v2 &&
            service_->enable && service_->disable && service_->release && service_->refresh &&
            service_->begin_callback && service_->end_callback && service_->with_runtime;
    }

    CabbirdStatusV1 Install(Owner& owner, CabbirdUnityMethodRequestV1 method,
                            std::string_view label, std::int32_t priority = CABBIRD_HOOK_PRIORITY_V2_NORMAL) {
        CabbirdUnityMethodHookSpecV2 spec{sizeof(spec)};
        spec.method = method;
        spec.label = sdk::StringView(label);
        spec.priority = priority;
        spec.detour = reinterpret_cast<void*>(&Invoke);
        auto status = hook_.Reset(service_, spec);
        if (!sdk::Succeeded(status)) return status;
        owner_ = &owner;
        next_.store(hook_.OriginalDisposeSafe(), std::memory_order_release);
        active_.store(this, std::memory_order_release);
        status = hook_.Enable();
        if (!sdk::Succeeded(status)) Release();
        return status;
    }

    bool Installed() const noexcept { return hook_.IsCreated(); }
    CabbirdStatusV1 Refresh() noexcept {
        return hook_.IsEnabled() ? hook_.Refresh() : CabbirdStatusV1{CABBIRD_STATUS_V1_UNAVAILABLE, 0, {}};
    }
    CabbirdStatusV1 Release() noexcept {
        if (!Installed()) return sdk::Ok();
        const auto status = hook_.Release();
        if (!sdk::Succeeded(status) && status.code != CABBIRD_STATUS_V1_NOT_FOUND) return status;
        active_.store(nullptr, std::memory_order_release);
        next_.store(nullptr, std::memory_order_release);
        owner_ = nullptr;
        return sdk::Ok();
    }

private:
    static void CABBIRD_CALL Invoke(Object* object, Tail... tail, const Method* method) noexcept {
        auto* self = active_.load(std::memory_order_acquire);
        const auto next = next_.load(std::memory_order_acquire);
        const auto forward = [&] { if (next) next(object, tail..., method); };
        try {
            if (!self) return forward();
            auto guard = self->hook_.EnterCallback();
            if (!guard || !self->hook_.MatchesMethod(method)) return forward();
            // WithRuntime is synchronous and may decline non-Game callbacks.
            // Once entered, only the owner decides whether to call the next link.
            struct Call {
                Owner* owner;
                Object* object;
                decltype(forward)& invokeNext;
                bool entered{};
            } call{self->owner_, object, forward};
            self->hook_.WithRuntime(guard, [](void* raw, const CabbirdIl2CppApiV2* api) noexcept {
                auto& current = *static_cast<Call*>(raw);
                current.entered = true;
                try {
                    current.owner->OnCall(*api, current.object, current.invokeNext);
                    return sdk::Ok();
                } catch (...) { return CabbirdStatusV1{CABBIRD_STATUS_V1_FAILED, 0, {}}; }
            }, &call);
            if (!call.entered) forward();
        } catch (...) {}
    }

    const CabbirdUnityMethodHookServiceV2* service_{};
    Hook hook_;
    Owner* owner_{};
    inline static std::atomic<StaticMethodFilter*> active_{};
    inline static std::atomic<typename Hook::Function> next_{};
};
} // namespace cabbird::plugins
