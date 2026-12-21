#pragma once
#include "cabbird/sdk/cpp.hpp"
#include "cabbird/sdk/services/unity_method_hook.h"
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>

namespace cabbird::plugins::home {

// Read-only observer: logs the real arguments from the game's own sell UI and
// always calls the original method. It never sends or changes any request.
class SellHook final {
public:
    void Bind(const CabbirdUnityMethodHookServiceV1* service, const CabbirdCoreServiceV1* core) noexcept { service_ = service; core_ = core; }
    void Install() noexcept {
        if (installed_.exchange(true)) return;
        if (!service_) { Log("HomeAutomation: SELLHOOK unavailable: service missing"); return; }
        active_.store(this, std::memory_order_release);
        add_ = InstallOne("ReqAddExchangeBoxItem", "System.Void",
            {"System.Int32", "System.Int32", "System.Int32", "System.Action"},
            reinterpret_cast<void*>(DetourAdd), &passthroughAdd_);
        settle_ = InstallOne("ReqSettleImmediately", "System.Void", {"System.Action"},
            reinterpret_cast<void*>(DetourSettle), &passthroughSettle_);
        Log(std::string("HomeAutomation: SELLHOOK installed add=") + (add_ ? "1" : "0") + " settle=" + (settle_ ? "1" : "0"));
    }
    void Stop() noexcept {
        if (service_) {
            try { if (add_) service_->release(service_->user, addInfo_.handle); } catch (...) {}
            try { if (settle_) service_->release(service_->user, settleInfo_.handle); } catch (...) {}
        }
        add_ = settle_ = false;
        info_ = {sizeof(info_)}; addInfo_ = {sizeof(addInfo_)}; settleInfo_ = {sizeof(settleInfo_)};
        active_.store(nullptr, std::memory_order_release);
        installed_.store(false);
    }
private:
    using AddOriginal = void(CABBIRD_CALL*)(CabbirdIl2CppObjectV1*, int, int, int, CabbirdIl2CppObjectV1*, const CabbirdMethodInfoV1*);
    using SettleOriginal = void(CABBIRD_CALL*)(CabbirdIl2CppObjectV1*, CabbirdIl2CppObjectV1*, const CabbirdMethodInfoV1*);
    void Log(const std::string& message) noexcept {
        try { if (core_ && core_->log) core_->log(core_->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, cabbird::sdk::StringView(message)); } catch (...) {}
    }
    bool InstallOne(const char* name, const char* result, std::initializer_list<std::string_view> params, void* detour, std::uintptr_t* passthrough) noexcept {
        try {
            CabbirdStringViewV1 views[4]{};
            std::size_t n{};
            for (auto type : params) views[n++] = cabbird::sdk::StringView(type);
            CabbirdUnityMethodHookRequestV1 request{sizeof(request)};
            request.method = {sizeof(request.method), CABBIRD_UNITY_METHOD_V1_INSTANCE, cabbird::sdk::StringView("GameAssembly.dll"),
                cabbird::sdk::StringView("Lens.Gameplay.UI.Home.HomeStoreModule_Exchange"), cabbird::sdk::StringView(name),
                cabbird::sdk::StringView(result), views, n};
            request.detour = detour;
            request.passthrough = passthrough;
            request.label = cabbird::sdk::StringView("cabbird.home.sell-hook");
            auto& info = std::string_view(name) == "ReqAddExchangeBoxItem" ? addInfo_ : settleInfo_;
            const auto status = service_->create(service_->user, &request, &info);
            return cabbird::sdk::Succeeded(status) && info.handle.id != 0;
        } catch (...) { return false; }
    }
    static void CABBIRD_CALL DetourAdd(CabbirdIl2CppObjectV1* self, int id, int num, int guid,
        CabbirdIl2CppObjectV1* cb, const CabbirdMethodInfoV1* method) noexcept {
        auto* owner = active_.load(std::memory_order_acquire);
        auto original = reinterpret_cast<AddOriginal>(std::atomic_ref<std::uintptr_t>(passthroughAdd_).load(std::memory_order_acquire));
        if (!owner || !original) { if (original) original(self, id, num, guid, cb, method); return; }
        CabbirdGenerationHandleV1 lease{};
        const bool ok = cabbird::sdk::Succeeded(owner->service_->begin_callback(owner->service_->user, owner->addInfo_.handle, &lease));
        if (ok) {
            if (cb) lastAdd_.store(cb, std::memory_order_release);
            owner->Log("HomeAutomation: SELLHOOK ReqAdd id=" + std::to_string(id) + " num=" + std::to_string(num) +
                " guid=" + std::to_string(guid) + " cb=" + (cb ? "nonnull" : "null"));
            try { static_cast<void>(owner->service_->end_callback(owner->service_->user, lease)); } catch (...) {}
        }
        original(self, id, num, guid, cb, method);
    }
    static void CABBIRD_CALL DetourSettle(CabbirdIl2CppObjectV1* self, CabbirdIl2CppObjectV1* cb, const CabbirdMethodInfoV1* method) noexcept {
        auto* owner = active_.load(std::memory_order_acquire);
        auto original = reinterpret_cast<SettleOriginal>(std::atomic_ref<std::uintptr_t>(passthroughSettle_).load(std::memory_order_acquire));
        if (!owner || !original) { if (original) original(self, cb, method); return; }
        CabbirdGenerationHandleV1 lease{};
        const bool ok = cabbird::sdk::Succeeded(owner->service_->begin_callback(owner->service_->user, owner->settleInfo_.handle, &lease));
        if (ok) {
            owner->Log(std::string("HomeAutomation: SELLHOOK ReqSettle cb=") + (cb ? "nonnull" : "null"));
            try { static_cast<void>(owner->service_->end_callback(owner->service_->user, lease)); } catch (...) {}
        }
        original(self, cb, method);
    }
public:
    static CabbirdIl2CppObjectV1* LastCallback() noexcept { return lastAdd_.load(std::memory_order_acquire); }
    inline static std::atomic<CabbirdIl2CppObjectV1*> lastAdd_{};
    const CabbirdUnityMethodHookServiceV1* service_{};
    const CabbirdCoreServiceV1* core_{};
    std::atomic_bool installed_{};
    bool add_{}, settle_{};
    CabbirdUnityMethodHookInfoV1 info_{sizeof(info_)}, addInfo_{sizeof(addInfo_)}, settleInfo_{sizeof(settleInfo_)};
    inline static std::atomic<SellHook*> active_{};
    alignas(std::atomic_ref<std::uintptr_t>::required_alignment) inline static std::uintptr_t passthroughAdd_{};
    alignas(std::atomic_ref<std::uintptr_t>::required_alignment) inline static std::uintptr_t passthroughSettle_{};
};
}
