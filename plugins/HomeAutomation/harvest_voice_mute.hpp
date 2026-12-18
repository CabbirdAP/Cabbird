#pragma once

// Silences the harvest sounds of requests sent by HomeAutomation without changing their results.
// OnHarvest plays AK.Wwise.AudioManager.Play("Play_SFX_CHAR_Home_Ripe") and checks the crop
// voice "Home_HarvestPerfect"; collecting buildings checks "Home_GatheringComplete".
// The mutes are only active while a plugin request can be receiving its reply.
#include "cabbird/plugin_support/native_runtime.hpp"
#include "cabbird/sdk/cpp.hpp"
#include "cabbird/sdk/services/unity_method_hook.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace cabbird::plugins::home {
// Voice and reward popups have separate leases: releasing either hook set must not cancel the other.
class VoiceMuteWindow final {
public:
    struct Token {
        std::uint32_t generation{};
        bool valid{};
        explicit operator bool() const noexcept { return valid; }
    };

    static Token Capture() noexcept {
        return {static_cast<std::uint32_t>(state_.load(std::memory_order_acquire) >> 32), true};
    }
    // A request may only open the window in the generation it was authorized in. Closing
    // advances the generation, so an in-flight Claim cannot reopen it after the user opts out.
    static bool Claim(Token token) noexcept {
        if (!token.valid) return false;
        const auto now = Now() & kMask;
        for (;;) {
            auto current = state_.load(std::memory_order_acquire);
            if (static_cast<std::uint32_t>(current >> 32) != token.generation) return false;
            const std::uint64_t desired = (static_cast<std::uint64_t>(token.generation) << 32) |
                kActiveBit | static_cast<std::uint64_t>((now + kClaimMs) & kMask);
            if (state_.compare_exchange_weak(current, desired, std::memory_order_acq_rel, std::memory_order_acquire))
                return true;
        }
    }
    static void Close() noexcept {
        for (;;) {
            auto current = state_.load(std::memory_order_acquire);
            const std::uint64_t next = static_cast<std::uint64_t>(
                static_cast<std::uint32_t>(current >> 32) + 1u) << 32;
            if (state_.compare_exchange_weak(current, next, std::memory_order_acq_rel, std::memory_order_acquire))
                return;
        }
    }
    static bool Active() noexcept {
        const auto state = state_.load(std::memory_order_acquire);
        if (!(state & kActiveBit)) return false;
        const auto now = Now() & kMask;
        const auto remaining = ((state & kMask) - now) & kMask;
        return remaining != 0 && remaining < kHalfRange;
    }
private:
    static constexpr std::uint64_t kClaimMs{6000};
    static constexpr std::uint64_t kMask{0x7fffffffu};
    static constexpr std::uint64_t kActiveBit{0x80000000u};
    static constexpr std::uint64_t kHalfRange{0x40000000u};
    static std::uint64_t Now() noexcept {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    // High 32 bits: generation. Low 32 bits: active flag and a wrapping 31-bit millisecond deadline.
    inline static std::atomic<std::uint64_t> state_{};
};

namespace voice_detail {
struct StringProbe {
    CabbirdIl2CppObjectV1* value;
    std::u16string_view expected;
    bool matches;
};

CabbirdStatusV1 CABBIRD_CALL ProbeString(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& probe = *static_cast<StringProbe*>(raw);
    if (!api || !probe.value || api->v1.il2cpp_string_length(probe.value) != static_cast<std::int32_t>(probe.expected.size())) {
        return sdk::Ok();
    }
    const auto* chars = api->v1.il2cpp_string_chars(probe.value);
    if (!chars) return sdk::Ok();
    for (std::size_t i{}; i < probe.expected.size(); ++i) {
        if (chars[i] != static_cast<std::uint16_t>(probe.expected[i])) return sdk::Ok();
    }
    probe.matches = true;
    return sdk::Ok();
}

bool IsString(const CabbirdUnityMethodHookServiceV1* service, CabbirdGenerationHandleV1 lease,
              CabbirdIl2CppObjectV1* value, std::u16string_view expected) noexcept {
    if (!service || !service->with_runtime || !value) return false;
    try {
        StringProbe probe{value, expected, false};
        return sdk::Succeeded(service->with_runtime(service->user, lease, ProbeString, &probe)) && probe.matches;
    } catch (...) { return false; }
}
} // namespace voice_detail

// AudioManager.Play returns the 16-byte AK.Wwise.AudioSourceWrap by hidden pointer (RCX)
// and returns that pointer in RAX. The detour keeps the native ABI: on a match it writes
// an empty wrapper and returns its pointer, as the game does when a sound cannot start.
class HarvestSoundMute final {
    using SoundResult = std::array<std::byte, 16>;
    static_assert(sizeof(SoundResult) == 16);
    using Original = void*(CABBIRD_CALL*)(void*, CabbirdIl2CppObjectV1*, CabbirdIl2CppObjectV1*,
        CabbirdIl2CppObjectV1*, bool, bool, const CabbirdMethodInfoV1*);
    static constexpr const char* kType = "AK.Wwise.AudioManager";
    static constexpr const char* kMethod = "Play";
    static constexpr const char* kReturn = "AK.Wwise.AudioSourceWrap";
    static constexpr std::array<std::string_view, 5> kParams{
        "System.String", "UnityEngine.GameObject", "AK.Wwise.EventCallback", "System.Boolean", "System.Boolean"};
    static constexpr std::u16string_view kEvent = u"Play_SFX_CHAR_Home_Ripe";
    static constexpr const char* kLabel = "cabbird.home.harvest-sound";
public:
    void Install(native::Runtime& r, const CabbirdUnityMethodHookServiceV1* service) {
        service_ = service;
        if (info_.handle.id) {
            if (!needsRelease_) {
                bool refreshed{};
                try { refreshed = sdk::Succeeded(service_->refresh(service_->user, info_.handle)); } catch (...) {}
                if (refreshed) {
                    enabled_.store(true, std::memory_order_release);
                    return;
                }
                // A failed host refresh permanently retires this hook. Release it before another is made.
                needsRelease_ = true;
            }
            native::Require(Stop(), "Cannot release the outdated harvest sound hook");
        }
        auto* resultClass = r.Class(kReturn);
        std::uint32_t alignment{};
        native::Require(resultClass && r.Api().il2cpp_class_is_valuetype(resultClass) &&
            r.Api().il2cpp_class_value_size(resultClass, &alignment) == static_cast<std::int32_t>(sizeof(SoundResult)),
            "Unexpected AK.Wwise.AudioSourceWrap layout");
        method_ = r.Method(kType, kMethod, kReturn, {kParams[0], kParams[1], kParams[2], kParams[3], kParams[4]}, true);
        CabbirdStringViewV1 params[kParams.size()]{};
        for (std::size_t i{}; i < kParams.size(); ++i) params[i] = sdk::StringView(kParams[i]);
        CabbirdUnityMethodHookRequestV1 request{sizeof(request)};
        request.method = {sizeof(request.method), CABBIRD_UNITY_METHOD_V1_STATIC, sdk::StringView("GameAssembly.dll"),
            sdk::StringView(kType), sdk::StringView(kMethod), sdk::StringView(kReturn), params, std::size(params)};
        request.detour = reinterpret_cast<void*>(Detour);
        request.passthrough = &passthrough_;
        request.label = sdk::StringView(kLabel);
        active_.store(this, std::memory_order_release);
        const auto status = service_->create(service_->user, &request, &info_);
        if (!sdk::Succeeded(status)) {
            enabled_.store(false, std::memory_order_release);
            if (status.code != CABBIRD_STATUS_V1_FAILED || !info_.handle.id) {
                info_ = {sizeof(info_)};
                active_.store(nullptr, std::memory_order_release);
            } else {
                needsRelease_ = true;
            }
            throw std::runtime_error("Cannot hook AudioManager.Play");
        }
        needsRelease_ = false;
        enabled_.store(true, std::memory_order_release);
    }
    bool Live() const noexcept { return info_.handle.id != 0; }
    bool Ready() const noexcept { return info_.handle.id != 0 && !needsRelease_; }
    void Enable() noexcept { enabled_.store(true, std::memory_order_release); }
    void Disable() noexcept {
        enabled_.store(false, std::memory_order_release);
        VoiceMuteWindow::Close();
    }
    bool Stop() noexcept {
        enabled_.store(false, std::memory_order_release);
        VoiceMuteWindow::Close();
        if (!info_.handle.id) return true;
        needsRelease_ = true;
        try {
            const auto status = service_->release(service_->user, info_.handle);
            if (!sdk::Succeeded(status) && status.code != CABBIRD_STATUS_V1_NOT_FOUND) return false;
            info_ = {sizeof(info_)};
            active_.store(nullptr, std::memory_order_release);
            needsRelease_ = false;
            return true;
        } catch (...) { return false; }
    }
private:
    static void* CABBIRD_CALL CallOriginal(Original original, void* result, CabbirdIl2CppObjectV1* eventName,
                                           CabbirdIl2CppObjectV1* target, CabbirdIl2CppObjectV1* callback,
                                           bool loadAsync, bool flag, const CabbirdMethodInfoV1* method) noexcept {
        if (original) {
            try { return original(result, eventName, target, callback, loadAsync, flag, method); }
            catch (...) {}
        }
        if (result) std::memset(result, 0, sizeof(SoundResult));
        return result;
    }
    static void* CABBIRD_CALL Detour(void* result, CabbirdIl2CppObjectV1* eventName, CabbirdIl2CppObjectV1* target,
                                     CabbirdIl2CppObjectV1* callback, bool loadAsync, bool flag,
                                     const CabbirdMethodInfoV1* method) noexcept {
        auto* owner = active_.load(std::memory_order_acquire);
        const auto original = reinterpret_cast<Original>(
            std::atomic_ref<std::uintptr_t>(passthrough_).load(std::memory_order_acquire));
        try {
            if (!owner || !owner->service_ || !original) {
                return CallOriginal(original, result, eventName, target, callback, loadAsync, flag, method);
            }
            CabbirdGenerationHandleV1 lease{};
            if (!sdk::Succeeded(owner->service_->begin_callback(owner->service_->user, owner->info_.handle, &lease))) {
                return CallOriginal(original, result, eventName, target, callback, loadAsync, flag, method);
            }
            struct End {
                const CabbirdUnityMethodHookServiceV1* service;
                CabbirdGenerationHandleV1 lease;
                ~End() { try { static_cast<void>(service->end_callback(service->user, lease)); } catch (...) {} }
            } end{owner->service_, lease};
            const bool interpreted = owner->info_.flags & CABBIRD_UNITY_METHOD_HOOK_V1_INTERPRETED;
            if (owner->enabled_.load(std::memory_order_acquire) && VoiceMuteWindow::Active() &&
                (!interpreted || method == owner->method_) &&
                voice_detail::IsString(owner->service_, lease, eventName, kEvent)) {
                if (result) std::memset(result, 0, sizeof(SoundResult));
                return result;
            }
            return CallOriginal(original, result, eventName, target, callback, loadAsync, flag, method);
        } catch (...) {
            return CallOriginal(original, result, eventName, target, callback, loadAsync, flag, method);
        }
    }
    inline static std::atomic<HarvestSoundMute*> active_{};
    std::atomic_bool enabled_{};
    alignas(std::atomic_ref<std::uintptr_t>::required_alignment) inline static std::uintptr_t passthrough_{};
    const CabbirdUnityMethodHookServiceV1* service_{};
    CabbirdUnityMethodHookInfoV1 info_{sizeof(info_)};
    const CabbirdMethodInfoV1* method_{};
    bool needsRelease_{};
};

// Returns false only for the two harvest hero voices, before AliveVoiceManager plays them
// or arms their block timer. Every other voice keeps its original result and side effects.
class HeroHarvestVoiceMute final {
    using Original = bool(CABBIRD_CALL*)(CabbirdIl2CppObjectV1*, bool, const CabbirdMethodInfoV1*);
    static constexpr const char* kType = "Lens.Gameplay.Modules.BigWorld.AliveVoiceManager";
    static constexpr const char* kMethod = "CheckPlay";
    static constexpr std::array<std::string_view, 2> kParams{"System.String", "System.Boolean"};
    static constexpr std::u16string_view kVoice = u"Home_HarvestPerfect";
    static constexpr std::u16string_view kCollectVoice = u"Home_GatheringComplete";
    static constexpr const char* kLabel = "cabbird.home.harvest-voice";
public:
    void Install(native::Runtime& r, const CabbirdUnityMethodHookServiceV1* service) {
        service_ = service;
        if (info_.handle.id) {
            if (!needsRelease_) {
                bool refreshed{};
                try { refreshed = sdk::Succeeded(service_->refresh(service_->user, info_.handle)); } catch (...) {}
                if (refreshed) {
                    enabled_.store(true, std::memory_order_release);
                    return;
                }
                needsRelease_ = true;
            }
            native::Require(Stop(), "Cannot release the outdated harvest voice hook");
        }
        method_ = r.Method(kType, kMethod, "System.Boolean", {kParams[0], kParams[1]}, true);
        CabbirdStringViewV1 params[kParams.size()]{sdk::StringView(kParams[0]), sdk::StringView(kParams[1])};
        CabbirdUnityMethodHookRequestV1 request{sizeof(request)};
        request.method = {sizeof(request.method), CABBIRD_UNITY_METHOD_V1_STATIC, sdk::StringView("GameAssembly.dll"),
            sdk::StringView(kType), sdk::StringView(kMethod), sdk::StringView("System.Boolean"), params, std::size(params)};
        request.detour = reinterpret_cast<void*>(Detour);
        request.passthrough = &passthrough_;
        request.label = sdk::StringView(kLabel);
        active_.store(this, std::memory_order_release);
        const auto status = service_->create(service_->user, &request, &info_);
        if (!sdk::Succeeded(status)) {
            enabled_.store(false, std::memory_order_release);
            if (status.code != CABBIRD_STATUS_V1_FAILED || !info_.handle.id) {
                info_ = {sizeof(info_)};
                active_.store(nullptr, std::memory_order_release);
            } else {
                needsRelease_ = true;
            }
            throw std::runtime_error("Cannot hook AliveVoiceManager.CheckPlay");
        }
        needsRelease_ = false;
        enabled_.store(true, std::memory_order_release);
    }
    bool Live() const noexcept { return info_.handle.id != 0; }
    bool Ready() const noexcept { return info_.handle.id != 0 && !needsRelease_; }
    void Enable() noexcept { enabled_.store(true, std::memory_order_release); }
    void Disable() noexcept {
        enabled_.store(false, std::memory_order_release);
        VoiceMuteWindow::Close();
    }
    bool Stop() noexcept {
        enabled_.store(false, std::memory_order_release);
        VoiceMuteWindow::Close();
        if (!info_.handle.id) return true;
        needsRelease_ = true;
        try {
            const auto status = service_->release(service_->user, info_.handle);
            if (!sdk::Succeeded(status) && status.code != CABBIRD_STATUS_V1_NOT_FOUND) return false;
            info_ = {sizeof(info_)};
            active_.store(nullptr, std::memory_order_release);
            needsRelease_ = false;
            return true;
        } catch (...) { return false; }
    }
private:
    static bool CABBIRD_CALL CallOriginal(Original original, CabbirdIl2CppObjectV1* voiceKey, bool timerControl,
                                          const CabbirdMethodInfoV1* method) noexcept {
        if (original) {
            try { return original(voiceKey, timerControl, method); }
            catch (...) {}
        }
        return true;
    }
    static bool CABBIRD_CALL Detour(CabbirdIl2CppObjectV1* voiceKey, bool timerControl,
                                    const CabbirdMethodInfoV1* method) noexcept {
        auto* owner = active_.load(std::memory_order_acquire);
        const auto original = reinterpret_cast<Original>(
            std::atomic_ref<std::uintptr_t>(passthrough_).load(std::memory_order_acquire));
        try {
            if (!owner || !owner->service_ || !original) return CallOriginal(original, voiceKey, timerControl, method);
            CabbirdGenerationHandleV1 lease{};
            if (!sdk::Succeeded(owner->service_->begin_callback(owner->service_->user, owner->info_.handle, &lease))) {
                return CallOriginal(original, voiceKey, timerControl, method);
            }
            struct End {
                const CabbirdUnityMethodHookServiceV1* service;
                CabbirdGenerationHandleV1 lease;
                ~End() { try { static_cast<void>(service->end_callback(service->user, lease)); } catch (...) {} }
            } end{owner->service_, lease};
            const bool interpreted = owner->info_.flags & CABBIRD_UNITY_METHOD_HOOK_V1_INTERPRETED;
            if (owner->enabled_.load(std::memory_order_acquire) && VoiceMuteWindow::Active() &&
                (!interpreted || method == owner->method_) &&
                (voice_detail::IsString(owner->service_, lease, voiceKey, kVoice) ||
                 voice_detail::IsString(owner->service_, lease, voiceKey, kCollectVoice))) {
                return false;
            }
            return CallOriginal(original, voiceKey, timerControl, method);
        } catch (...) {
            return CallOriginal(original, voiceKey, timerControl, method);
        }
    }
    inline static std::atomic<HeroHarvestVoiceMute*> active_{};
    std::atomic_bool enabled_{};
    alignas(std::atomic_ref<std::uintptr_t>::required_alignment) inline static std::uintptr_t passthrough_{};
    const CabbirdUnityMethodHookServiceV1* service_{};
    CabbirdUnityMethodHookInfoV1 info_{sizeof(info_)};
    const CabbirdMethodInfoV1* method_{};
    bool needsRelease_{};
};

class HarvestVoiceMute final {
public:
    void Bind(const CabbirdUnityMethodHookServiceV1* service) noexcept { service_ = service; }
    void Install(native::Runtime& r) {
        native::Require(service_ && service_->create && service_->refresh && service_->release &&
            service_->begin_callback && service_->end_callback && service_->with_runtime,
            "The method hook service is unavailable");
        std::exception_ptr failure;
        const auto install = [&](auto& hook) {
            try { hook.Install(r, service_); } catch (...) { if (!failure) failure = std::current_exception(); }
        };
        install(sound_);
        install(voice_);
        if (failure) {
            // A failed install is not a usable mute. Disable and release any half that did
            // install instead of leaving its detours active until the retry or unload.
            static_cast<void>(Stop());
            std::rethrow_exception(failure);
        }
    }
    bool Live() const noexcept { return sound_.Live() || voice_.Live(); }
    bool Ready() const noexcept { return sound_.Ready() && voice_.Ready(); }
    void Enable() noexcept { sound_.Enable(); voice_.Enable(); }
    void Disable() noexcept { sound_.Disable(); voice_.Disable(); }
    bool Stop() noexcept {
        const bool sound = sound_.Stop(), voice = voice_.Stop();
        return sound && voice;
    }
private:
    const CabbirdUnityMethodHookServiceV1* service_{};
    HarvestSoundMute sound_;
    HeroHarvestVoiceMute voice_;
};
} // namespace cabbird::plugins::home
