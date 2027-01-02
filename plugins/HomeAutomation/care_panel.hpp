#pragma once

// Embedded from the Kibo Care plugin (io.github.yufermion.kibo-care 1.0.0,
// AGPL-3.0-only, author YuFermion) so HomeAutomation can offer the care UI in its
// own tab instead of registering a second window/plugin.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "kibo_care/care_engine.hpp"
#include "kibo_care/settings.hpp"

#include <cabbird/sdk/cpp.hpp>
#include <cabbird/sdk/localization.hpp>
#include <cabbird/sdk/services/game_lifecycle.h>
#include <cabbird/sdk/services/unity_method_hook.h>

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kibo_care_embed {

using cabbird::sdk::Ok;
using cabbird::sdk::StringView;
using cabbird::sdk::Succeeded;
using namespace kibo_care;

CabbirdStatusV1 MakeStatus(std::uint32_t code) noexcept {
    return {code, 0u, {nullptr, 0u}};
}

#define HAS_UI_FIELD(table, field) \
    ((table) != nullptr && \
     (table)->struct_size >= offsetof(CabbirdUiServiceV1, field) + sizeof((table)->field) && \
     (table)->field != nullptr)

struct MethodHookSlot {
    CabbirdUnityMethodHookInfoV1 info{sizeof(info)};
    std::atomic<std::uintptr_t> passthrough{};
    const CabbirdMethodInfoV1* method{};
    bool attempted{};
};

struct MethodHookLease final {
    const CabbirdUnityMethodHookServiceV1* service{};
    CabbirdGenerationHandleV1 lease{};

    MethodHookLease(const CabbirdUnityMethodHookServiceV1* hooks, CabbirdGenerationHandleV1 hookHandle) noexcept
        : service(hooks) {
        if (service && service->begin_callback && hookHandle.id != 0u) {
            if (!Succeeded(service->begin_callback(service->user, hookHandle, &lease))) {
                lease = {};
            }
        }
    }
    MethodHookLease(const MethodHookLease&) = delete;
    MethodHookLease& operator=(const MethodHookLease&) = delete;
    ~MethodHookLease() {
        if (service && service->end_callback && lease.id != 0u) {
            static_cast<void>(service->end_callback(service->user, lease));
        }
    }
    [[nodiscard]] explicit operator bool() const noexcept { return lease.id != 0u; }
};

struct Context {
    explicit Context(const CabbirdHostApiV1* host) : text(host) {}

    cabbird::sdk::Localizer text;
    SettingsStore store;
    Settings settings{};
    std::mutex settingsMutex;

    const CabbirdCoreServiceV1* core{};
    const CabbirdUiServiceV1* ui{};
    const CabbirdWindowServiceV1* windows{};
    const CabbirdInputServiceV1* input{};
    const CabbirdIl2CppServiceV2* il2cpp{};
    const CabbirdUnityPlayerServiceV1* player{};
    const CabbirdGameLifecycleServiceV1* lifecycle{};
    const CabbirdUnityMethodHookServiceV1* methodHooks{};

    CabbirdGenerationHandleV1 window{};
    CabbirdGenerationHandleV1 stopCleanup{};
    CabbirdGenerationHandleV1 hotkeyPrimary{};
    CabbirdGenerationHandleV1 hotkeyShift{};
    MethodHookSlot caressHook{};

    CareEngine engine;

    std::atomic<bool> running{};
    std::atomic<bool> capturingKey{};
    std::atomic<DWORD> gameThreadId{};

    std::atomic<std::uint32_t> pendingHotkeyPresses{};
    std::atomic<bool> pendingManualTrigger{};
    std::atomic<bool> pendingStopRequest{};
    std::atomic<std::uint64_t> lastHotkeySequence{};
    std::atomic<std::uint64_t> suppressKeySequence{};
    std::atomic<bool> hotkeyConflict{};
    std::atomic<bool> hotkeyUnavailable{};
    std::atomic<bool> hotkeysDirty{true};
    std::uint32_t registeredHotkeyKey{};
    bool hotkeysSynced{};

    std::mutex interceptMutex;
    std::vector<InterceptedCaress> interceptedQueue;

    bool prevKeyDown{};
    std::uint64_t lastInputSequence{};
    std::uint64_t captureStartSequence{};

    std::mutex logMutex;
    std::string lastWarning;
};

std::atomic<Context*> g_active{};

void LogWarningOnce(Context& c, std::string_view message) noexcept {
    if (message.empty() || !c.core || !c.core->log) return;
    try {
        std::scoped_lock lock(c.logMutex);
        if (c.lastWarning == message) return;
        c.lastWarning = std::string(message);
        const std::string line = "Kibo Care: " + c.lastWarning;
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(line));
    } catch (...) {}
}

bool KeyDownInSnapshot(const CabbirdInputSnapshotV1& sample, std::uint32_t vk) noexcept {
    if (vk == 0u || vk > 254u) return false;
    if (vk == 0x04u) return (sample.mouse_buttons & (1u << 2u)) != 0u;
    if (vk == 0x05u || vk == 0x06u) return (sample.mouse_buttons & (1u << (vk - 2u))) != 0u;
    return (sample.keys[vk / 8u] & (1u << (vk % 8u))) != 0u;
}

std::string FormatKeyName(const cabbird::sdk::Localizer& text, std::uint32_t vk) {
    if (vk == 0u) return text.Text("settings.key_unbound", "Unbound");
    if (vk == 0x04u || vk == 0x05u || vk == 0x06u) {
        const auto num = std::to_string(vk - 1u);
        const std::string_view args[]{num};
        return text.Format("key.mouse", "Mouse {0}", args);
    }
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) {
        return std::string(1u, static_cast<char>(vk));
    }
    if (vk >= 0x70u && vk <= 0x87u) {
        return "F" + std::to_string(vk - 0x70u + 1u);
    }
    const auto num = std::to_string(vk);
    const std::string_view args[]{num};
    return text.Format("key.code", "Key {0}", args);
}

void CABBIRD_CALL OnCareHotkeyPressed(void* raw, CabbirdGenerationHandleV1,
                                      const CabbirdInputSnapshotV1* sample) noexcept {
    auto* c = static_cast<Context*>(raw);
    if (!c || !sample) return;
    if (!c->running.load(std::memory_order_acquire) || c->capturingKey.load(std::memory_order_acquire)) {
        return;
    }
    const auto seq = sample->sequence;
    if (seq != 0u && seq == c->suppressKeySequence.load(std::memory_order_acquire)) {
        return;
    }
    auto prev = c->lastHotkeySequence.load(std::memory_order_acquire);
    while (seq == 0u || seq > prev) {
        if (seq == 0u || c->lastHotkeySequence.compare_exchange_weak(prev, seq, std::memory_order_acq_rel)) {
            c->pendingHotkeyPresses.fetch_add(1u, std::memory_order_acq_rel);
            return;
        }
    }
}

bool ReleaseHotkeyHandle(const CabbirdInputServiceV1* input, CabbirdGenerationHandleV1& handle,
                         CabbirdStatusV1* outError = nullptr) noexcept {
    if (handle.id == 0u) return true;
    if (!input || !input->release_hotkey) {
        handle = {};
        return true;
    }
    const auto status = input->release_hotkey(input->user, handle);
    if (Succeeded(status) || status.code == CABBIRD_STATUS_V1_NOT_FOUND) {
        handle = {};
        return true;
    }
    if (outError) *outError = status;
    return false;
}

bool ReleaseHotkeys(Context& c, CabbirdStatusV1* outError = nullptr) noexcept {
    const bool okPrimary = ReleaseHotkeyHandle(c.input, c.hotkeyPrimary, outError);
    const bool okShift = ReleaseHotkeyHandle(c.input, c.hotkeyShift, outError);
    return okPrimary && okShift;
}

void SyncHotkeys(Context& c, const Settings& settings) noexcept {
    const std::uint32_t desiredKey = (settings.enabled != 0) ? settings.careKey : 0u;
    const bool dirty = c.hotkeysDirty.exchange(false, std::memory_order_acq_rel);
    if (!dirty && c.hotkeysSynced && c.registeredHotkeyKey == desiredKey) {
        return;
    }

    if (!ReleaseHotkeys(c)) {
        c.hotkeysDirty.store(true, std::memory_order_release);
        return;
    }

    c.registeredHotkeyKey = desiredKey;
    c.hotkeysSynced = true;
    c.hotkeyConflict.store(false, std::memory_order_release);
    c.hotkeyUnavailable.store(false, std::memory_order_release);
    c.pendingHotkeyPresses.store(0u, std::memory_order_release);

    if (desiredKey == 0u) return;

    if (!c.input || c.input->struct_size < sizeof(CabbirdInputServiceV1) || !c.input->register_hotkey ||
        !c.input->release_hotkey) {
        c.hotkeyUnavailable.store(true, std::memory_order_release);
        return;
    }

    CabbirdHotkeySpecV1 primarySpec{
        sizeof(primarySpec), CABBIRD_INPUT_MODIFIER_V1_NONE, desiredKey, CABBIRD_HOTKEY_V1_NONE,
        StringView("kibo-care.trigger")};
    CabbirdGenerationHandleV1 primaryHandle{};
    const auto status =
        c.input->register_hotkey(c.input->user, &primarySpec, OnCareHotkeyPressed, &c, &primaryHandle);
    if (Succeeded(status) && primaryHandle.id != 0u) {
        c.hotkeyPrimary = primaryHandle;

        // Best-effort Shift companion so pressing the hotkey while sprinting also triggers.
        CabbirdHotkeySpecV1 shiftSpec{
            sizeof(shiftSpec), CABBIRD_INPUT_MODIFIER_V1_SHIFT, desiredKey, CABBIRD_HOTKEY_V1_NONE,
            StringView("kibo-care.trigger.shift")};
        CabbirdGenerationHandleV1 shiftHandle{};
        if (Succeeded(c.input->register_hotkey(c.input->user, &shiftSpec, OnCareHotkeyPressed, &c, &shiftHandle)) &&
            shiftHandle.id != 0u) {
            c.hotkeyShift = shiftHandle;
        }
        return;
    }

    if (status.code == CABBIRD_STATUS_V1_UNAVAILABLE) {
        c.hotkeyUnavailable.store(true, std::memory_order_release);
        return;
    }

    // Per cabbird.input contract, do not bypass a registration conflict with polling.
    c.hotkeyConflict.store(true, std::memory_order_release);
    LogWarningOnce(c, "Care hotkey conflicts with another binding; rebind the hotkey in settings");
}

struct CaressInspectPayload {
    Context* context{};
    rt::Object* caressModule{};
    rt::Object* kiboAliveEntity{};
    Settings settings{};
    CaressInspection result{};
};

CabbirdStatusV1 CABBIRD_CALL InspectStartCaressRuntime(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& payload = *static_cast<CaressInspectPayload*>(raw);
    if (!api || !payload.context) return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);
    payload.result = payload.context->engine.InspectStartCaress(
        *api, payload.caressModule, payload.kiboAliveEntity, payload.settings);
    return Ok();
}

using StartCaressFn = void(CABBIRD_CALL*)(rt::Object*, rt::Object*, rt::Object*, const CabbirdMethodInfoV1*);

void CABBIRD_CALL StartCaressDetour(rt::Object* self, rt::Object* heroEntity, rt::Object* kiboAliveEntity,
                                    const CabbirdMethodInfoV1* method) noexcept {
    auto* c = g_active.load(std::memory_order_acquire);
    if (!c) return;
    const auto original = reinterpret_cast<StartCaressFn>(
        c->caressHook.passthrough.load(std::memory_order_acquire));
    if (!original) return;

    const MethodHookLease lease(c->methodHooks, c->caressHook.info.handle);
    if (!lease) {
        original(self, heroEntity, kiboAliveEntity, method);
        return;
    }

    const bool matchesMethod =
        (c->caressHook.info.flags & CABBIRD_UNITY_METHOD_HOOK_V1_INTERPRETED) == 0u ||
        (method != nullptr && method == c->caressHook.method);
    if (!matchesMethod || !c->running.load(std::memory_order_acquire) ||
        GetCurrentThreadId() != c->gameThreadId.load(std::memory_order_acquire)) {
        original(self, heroEntity, kiboAliveEntity, method);
        return;
    }

    Settings snapshot{};
    {
        std::scoped_lock lock(c->settingsMutex);
        snapshot = c->settings;
    }
    if (!snapshot.enabled || !snapshot.interceptNativeCaress) {
        original(self, heroEntity, kiboAliveEntity, method);
        return;
    }

    CaressInspectPayload payload{c, self, kiboAliveEntity, snapshot, {}};
    if (c->methodHooks->with_runtime &&
        Succeeded(
            c->methodHooks->with_runtime(c->methodHooks->user, lease.lease, InspectStartCaressRuntime, &payload))) {
        if (payload.result.decision == CaressDecision::Intercept) {
            try {
                std::scoped_lock lock(c->interceptMutex);
                if (c->interceptedQueue.size() < 8u) {
                    c->interceptedQueue.push_back({payload.result.petGuid, snapshot.interceptPetsAll != 0});
                }
            } catch (...) {}
            return;
        }
    }

    original(self, heroEntity, kiboAliveEntity, method);
}

void ReleaseMethodHook(Context& c) noexcept {
    if (c.methodHooks && c.methodHooks->release && c.caressHook.info.handle.id != 0u) {
        static_cast<void>(c.methodHooks->release(c.methodHooks->user, c.caressHook.info.handle));
    }
    c.caressHook.info = {sizeof(c.caressHook.info)};
    c.caressHook.passthrough.store(0u, std::memory_order_release);
    c.caressHook.method = nullptr;
}

void SyncMethodHook(Context& c, const CabbirdIl2CppApiV2& api, const Settings& settings) noexcept {
    if (!c.methodHooks || !c.methodHooks->create || !c.methodHooks->release || !c.methodHooks->begin_callback ||
        !c.methodHooks->end_callback || !c.methodHooks->with_runtime) {
        return;
    }
    const bool wantHook = settings.enabled != 0 && settings.interceptNativeCaress != 0;
    if (!wantHook) {
        if (c.caressHook.info.handle.id != 0u) ReleaseMethodHook(c);
        c.caressHook.attempted = false;
        return;
    }
    if (c.caressHook.info.handle.id != 0u) {
        if (c.methodHooks->refresh &&
            !Succeeded(c.methodHooks->refresh(c.methodHooks->user, c.caressHook.info.handle))) {
            ReleaseMethodHook(c);
            c.caressHook.attempted = true;
            LogWarningOnce(c, "HomeModule_Caress.StartCaress hook ownership changed; using hotkey and window triggers");
        }
        return;
    }
    if (c.caressHook.attempted) return;
    c.caressHook.attempted = true;

    try {
        rt::Runtime r(api);
        const auto* method = r.TryMethod(
            CareEngine::kHomeModuleCaress, "StartCaress", "System.Void",
            {CareEngine::kEntityHandle, CareEngine::kEntityHandle}, false);
        if (!method) {
            LogWarningOnce(c, "HomeModule_Caress.StartCaress unavailable; using hotkey and window triggers");
            return;
        }
        const CabbirdStringViewV1 paramTypes[]{
            StringView(CareEngine::kEntityHandle), StringView(CareEngine::kEntityHandle)};
        CabbirdUnityMethodHookRequestV1 req{sizeof(req)};
        req.method = {sizeof(req.method), CABBIRD_UNITY_METHOD_V1_INSTANCE, StringView("GameAssembly.dll"),
                      StringView(CareEngine::kHomeModuleCaress), StringView("StartCaress"),
                      StringView("System.Void"), paramTypes, 2u};
        req.detour = reinterpret_cast<void*>(&StartCaressDetour);
        req.passthrough = reinterpret_cast<std::uintptr_t*>(&c.caressHook.passthrough);
        req.label = StringView("io.github.yufermion.kibo-care.start-caress");
        c.caressHook.method = method;

        const auto status = c.methodHooks->create(c.methodHooks->user, &req, &c.caressHook.info);
        if (!Succeeded(status) || c.caressHook.info.handle.id == 0u || c.caressHook.passthrough.load(std::memory_order_acquire) == 0u) {
            c.caressHook.info = {sizeof(c.caressHook.info)};
            c.caressHook.passthrough.store(0u, std::memory_order_release);
            c.caressHook.method = nullptr;
            LogWarningOnce(c, "HomeModule_Caress.StartCaress hook unavailable on this build; using hotkey and window triggers");
        }
    } catch (...) {
        c.caressHook.info = {sizeof(c.caressHook.info)};
        c.caressHook.passthrough.store(0u, std::memory_order_release);
        c.caressHook.method = nullptr;
    }
}

struct TickPayload {
    Context* context{};
    Settings settings{};
    CabbirdUnityPlayerSnapshotV1 player{sizeof(player)};
    bool hotkeyPressed{};
    bool manualTrigger{};
    bool stopRequested{};
    std::vector<InterceptedCaress> intercepted;
};

CabbirdStatusV1 CABBIRD_CALL RunGameTick(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& payload = *static_cast<TickPayload*>(raw);
    auto& c = *payload.context;
    try {
        if (!api || api->struct_size < sizeof(*api) || api->api_version != 2u) {
            return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);
        }
        SyncMethodHook(c, *api, payload.settings);

        std::string warning, limitsLog, capLog;
        c.engine.Tick(*api, payload.player, payload.settings, payload.hotkeyPressed, payload.manualTrigger,
                      payload.stopRequested, payload.intercepted, warning, limitsLog, capLog);
        if (!limitsLog.empty() && c.core && c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(limitsLog));
        if (!capLog.empty() && c.core && c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(capLog));
        if (!warning.empty()) LogWarningOnce(c, warning);
        return Ok();
    } catch (const std::exception& e) {
        LogWarningOnce(c, e.what());
        return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);
    } catch (...) {
        LogWarningOnce(c, "Unexpected game runtime failure");
        return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);
    }
}

CabbirdStatusV1 CABBIRD_CALL RunCleanupGame(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(raw);
    if (api && api->struct_size >= sizeof(*api) && api->api_version == 2u) {
        c.engine.CleanupGame(*api);
    }
    return Ok();
}

CabbirdStatusV1 CABBIRD_CALL OnGameStopCleanup(void* raw) noexcept {
    auto& c = *static_cast<Context*>(raw);
    c.running.store(false, std::memory_order_release);
    if (c.il2cpp && c.il2cpp->with_runtime_v2) {
        static_cast<void>(c.il2cpp->with_runtime_v2(c.il2cpp->user, RunCleanupGame, &c));
    }
    return Ok();
}

// Fallback only when cabbird.input register_hotkey is unavailable on the host.
bool PollCareKeyRisingEdge(Context& c, std::uint32_t careKey) noexcept {
    if (careKey == 0u || !c.input || !c.input->snapshot || c.capturingKey.load(std::memory_order_acquire)) {
        c.prevKeyDown = false;
        return false;
    }
    CabbirdInputSnapshotV1 sample{sizeof(sample)};
    if (!Succeeded(c.input->snapshot(c.input->user, &sample))) {
        c.prevKeyDown = false;
        return false;
    }
    if (sample.sequence == c.lastInputSequence) return false;
    c.lastInputSequence = sample.sequence;

    if (sample.sequence != 0u && sample.sequence == c.suppressKeySequence.load(std::memory_order_acquire)) {
        c.prevKeyDown = KeyDownInSnapshot(sample, careKey);
        return false;
    }

    const std::uint32_t captureMask =
        (careKey >= 4u && careKey <= 6u)
            ? CABBIRD_INPUT_CAPTURE_V1_MOUSE
            : (CABBIRD_INPUT_CAPTURE_V1_KEYBOARD | CABBIRD_INPUT_CAPTURE_V1_TEXT);
    if ((sample.capture_flags & captureMask) != 0u) {
        c.prevKeyDown = false;
        return false;
    }

    const bool allowedMods =
        (sample.modifiers == CABBIRD_INPUT_MODIFIER_V1_NONE) ||
        (sample.modifiers == CABBIRD_INPUT_MODIFIER_V1_SHIFT);
    bool wasPressed = false;
    if (allowedMods && c.input->was_pressed) {
        std::int32_t edge{};
        if (Succeeded(c.input->was_pressed(c.input->user, careKey, &edge)) && edge != 0) {
            wasPressed = true;
        }
    }
    const bool down = allowedMods && KeyDownInSnapshot(sample, careKey);
    const bool pressed = wasPressed || (down && !c.prevKeyDown);
    c.prevKeyDown = down;
    return pressed;
}

void HandleKeyCapture(Context& c, Settings& settings) noexcept {
    if (!c.capturingKey.load(std::memory_order_acquire) || !c.input || !c.input->snapshot ||
        !c.input->was_pressed) {
        return;
    }
    CabbirdInputSnapshotV1 sample{sizeof(sample)};
    if (!Succeeded(c.input->snapshot(c.input->user, &sample)) || sample.sequence == c.captureStartSequence) {
        return;
    }
    for (std::uint32_t vk = 4u; vk <= 254u; ++vk) {
        if (vk == 7u) continue;
        std::int32_t pressed{};
        if (!Succeeded(c.input->was_pressed(c.input->user, vk, &pressed)) || pressed == 0) continue;
        c.suppressKeySequence.store(sample.sequence, std::memory_order_release);
        if (vk == 0x1Bu) {
            c.capturingKey.store(false, std::memory_order_release);
            return;
        }
        if (vk == 0x08u || vk == 0x2Eu) {
            settings.careKey = 0u;
            c.hotkeysDirty.store(true, std::memory_order_release);
            c.capturingKey.store(false, std::memory_order_release);
            return;
        }
        if (IsValidBindKey(vk)) {
            settings.careKey = vk;
            c.hotkeysDirty.store(true, std::memory_order_release);
            c.capturingKey.store(false, std::memory_order_release);
            return;
        }
    }
    c.captureStartSequence = sample.sequence;
}

CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output) return MakeStatus(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        const cabbird::sdk::Host services(host);
        c->core = services.Query<CabbirdCoreServiceV1>(CABBIRD_CORE_SERVICE_V1_ID).get();
        c->ui = services.Query<CabbirdUiServiceV1>(CABBIRD_UI_SERVICE_V1_ID).get();
        c->windows = services.Query<CabbirdWindowServiceV1>(CABBIRD_WINDOW_SERVICE_V1_ID).get();
        c->input = services.Query<CabbirdInputServiceV1>(CABBIRD_INPUT_SERVICE_V1_ID).get();
        c->il2cpp = services.Query<CabbirdIl2CppServiceV2>(CABBIRD_IL2CPP_SERVICE_V2_ID, 2u).get();
        c->player = services.Query<CabbirdUnityPlayerServiceV1>(CABBIRD_UNITY_PLAYER_SERVICE_V1_ID).get();
        c->lifecycle = services.Query<CabbirdGameLifecycleServiceV1>(CABBIRD_GAME_LIFECYCLE_SERVICE_V1_ID).get();
        c->methodHooks =
            services.Query<CabbirdUnityMethodHookServiceV1>(CABBIRD_UNITY_METHOD_HOOK_SERVICE_V1_ID).get();

        if (!c->core || !c->ui || !c->windows || !c->windows->register_window || !c->windows->release_window ||
            !c->windows->state || !c->windows->begin || !c->windows->end || !c->input || !c->input->snapshot ||
            !c->il2cpp || c->il2cpp->struct_size < sizeof(CabbirdIl2CppServiceV2) || !c->il2cpp->with_runtime_v2 ||
            !c->player || !c->player->snapshot || !c->lifecycle || !c->lifecycle->register_stop_cleanup ||
            !c->lifecycle->unregister_stop_cleanup) {
            return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);
        }

        c->store.Bind(host, c->settings);
        const auto reg = c->lifecycle->register_stop_cleanup(c->lifecycle->user, OnGameStopCleanup, c.get(),
                                                             &c->stopCleanup);
        if (!Succeeded(reg)) return reg;

        *output = c.release();
        return Ok();
    } catch (...) {
        return MakeStatus(CABBIRD_STATUS_V1_FAILED);
    }
}

CabbirdStatusV1 CABBIRD_CALL Start(void* raw) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        c.hotkeysDirty.store(true, std::memory_order_release);
        g_active.store(&c, std::memory_order_release);
        c.running.store(true, std::memory_order_release);
        return Ok();
    } catch (...) {
        return MakeStatus(CABBIRD_STATUS_V1_FAILED);
    }
}

CabbirdStatusV1 CABBIRD_CALL Stop(void* raw, std::uint32_t) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        c.running.store(false, std::memory_order_release);
        c.capturingKey.store(false, std::memory_order_release);

        ReleaseMethodHook(c);

        CabbirdStatusV1 result = Ok();
        if (!ReleaseHotkeys(c, &result)) {
            LogWarningOnce(c, "Failed to release care hotkey on stop");
        }
        c.hotkeysSynced = false;
        c.registeredHotkeyKey = 0u;

        if (c.stopCleanup.id != 0u) {
            const auto released = c.lifecycle->unregister_stop_cleanup(c.lifecycle->user, c.stopCleanup);
            if (Succeeded(released) || released.code == CABBIRD_STATUS_V1_NOT_FOUND) c.stopCleanup = {};
            else result = released;
        }

        if (!c.engine.ReleaseHandlesLifecycle(c.il2cpp)) {
            result = MakeStatus(CABBIRD_STATUS_V1_FAILED);
        }
        if (!c.store.Stop()) {
            LogWarningOnce(c, "Failed to flush settings on stop");
        }
        if (c.window.id != 0u) {
            const auto released = c.windows->release_window(c.windows->user, c.window);
            if (Succeeded(released) || released.code == CABBIRD_STATUS_V1_NOT_FOUND) c.window = {};
            else result = released;
        }
        return result;
    } catch (...) {
        return MakeStatus(CABBIRD_STATUS_V1_FAILED);
    }
}

void CABBIRD_CALL Unload(void* raw) noexcept {
    g_active.store(nullptr, std::memory_order_release);
    try {
        delete static_cast<Context*>(raw);
    } catch (...) {}
}

void CABBIRD_CALL Update(void* raw, double) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        if (!c.running.load(std::memory_order_acquire)) return;
        c.gameThreadId.store(GetCurrentThreadId(), std::memory_order_release);

        Settings settings{};
        {
            std::scoped_lock lock(c.settingsMutex);
            settings = c.settings;
        }

        SyncHotkeys(c, settings);

        bool hotkeyPressed = false;
        if (!settings.enabled) {
            static_cast<void>(c.pendingHotkeyPresses.exchange(0u, std::memory_order_acq_rel));
            c.prevKeyDown = false;
        } else if (c.hotkeyUnavailable.load(std::memory_order_acquire)) {
            hotkeyPressed = PollCareKeyRisingEdge(c, settings.careKey);
        } else {
            hotkeyPressed = c.pendingHotkeyPresses.exchange(0u, std::memory_order_acq_rel) > 0u;
        }

        const bool manualTrigger = c.pendingManualTrigger.exchange(false, std::memory_order_acq_rel);
        const bool stopRequested = c.pendingStopRequest.exchange(false, std::memory_order_acq_rel);

        std::vector<InterceptedCaress> intercepted;
        {
            std::scoped_lock lock(c.interceptMutex);
            intercepted.swap(c.interceptedQueue);
        }

        CabbirdUnityPlayerSnapshotV1 playerSnap{sizeof(playerSnap)};
        if (!Succeeded(c.player->snapshot(c.player->user, &playerSnap)) ||
            (playerSnap.flags & CABBIRD_UNITY_PLAYER_V1_VALID) == 0u) {
            c.engine.NotifyPlayerUnavailable();
            return;
        }

        TickPayload payload{};
        payload.context = &c;
        payload.settings = settings;
        payload.player = playerSnap;
        payload.hotkeyPressed = hotkeyPressed;
        payload.manualTrigger = manualTrigger;
        payload.stopRequested = stopRequested;
        payload.intercepted = std::move(intercepted);

        static_cast<void>(c.il2cpp->with_runtime_v2(c.il2cpp->user, RunGameTick, &payload));
    } catch (...) {}
}

void DrawTab(Context& c, const CabbirdUiServiceV1* ui) noexcept {
    try {
        if (!ui || !HAS_UI_FIELD(ui, text) || !HAS_UI_FIELD(ui, checkbox) || !HAS_UI_FIELD(ui, button) ||
            !HAS_UI_FIELD(ui, separator)) {
            return;
        }

        const EngineStatus status = c.engine.SnapshotStatus();

        std::scoped_lock lock(c.settingsMutex);
        const Settings before = c.settings;

        // Live status summary.
        if (!status.worldReady) {
            ui->text(ui->user, StringView(c.text.Text("status.world_not_ready", "Status: Waiting to enter world")));
        } else if (status.sweepActive) {
            const auto doneStr = std::to_string(status.completedCount);
            const auto queueStr = std::to_string(status.queuedCount);
            const auto roundStr = std::to_string(status.currentRound);
            const std::string_view args[]{doneStr, queueStr, roundStr};
            ui->text(ui->user,
                     StringView(c.text.Format("status.running", "Petting: {0} done, {1} queued (round {2})", args)));
        } else if (!status.inHome && c.settings.onlyInHome != 0) {
            ui->text(ui->user, StringView(c.text.Text("status.not_in_home", "Status: Not in homestead")));
        } else {
            const auto eligibleStr = std::to_string(status.eligibleCount);
            const auto totalStr = std::to_string(status.totalScopeCount);
            const std::string_view args[]{eligibleStr, totalStr};
            ui->text(ui->user, StringView(c.text.Format("status.ready", "Homestead pettable Kibos: {0} / {1}", args)));
        }

        if (status.worldReady && status.speciesSkipped) {
            const auto count = std::to_string(status.speciesSkipped);
            const std::string_view args[]{count};
            ui->text(ui->user, StringView(c.text.Format("status.species_skipped", "Same species skipped: {0}", args)));
        }
        if (status.hasLastResult) {
            if (status.lastPetCount > 0u) {
                const auto petStr = std::to_string(status.lastPetCount);
                const auto expStr = std::to_string(status.lastFavorExp);
                const auto lvStr = std::to_string(status.lastFavorLv);
                const std::string_view args[]{petStr, expStr, lvStr};
                ui->text(
                    ui->user,
                    StringView(c.text.Format("status.last_result",
                                             "Last result: {0} pets, +{1} favor, {2} level-ups", args)));
            } else {
                ui->text(ui->user,
                         StringView(c.text.Text("status.last_none", "Last result: No Kibos currently need petting")));
            }
        }

        // Primary action button.
        if (status.sweepActive) {
            if (ui->button(ui->user, StringView(c.text.Label("action.stop", "Stop current petting", "kc.stop")), 0.0f,
                           0.0f) != 0) {
                c.pendingStopRequest.store(true, std::memory_order_release);
            }
        } else {
            if (ui->button(ui->user,
                           StringView(c.text.Label("action.pet_now", "Pet all homestead Kibos now", "kc.petnow")),
                           0.0f, 0.0f) != 0) {
                if (c.settings.enabled != 0) {
                    c.pendingManualTrigger.store(true, std::memory_order_release);
                }
            }
        }

        ui->separator(ui->user);

        ui->checkbox(ui->user, StringView(c.text.Label("settings.enabled", "Enable Kibo Care", "kc.enabled")),
                     &c.settings.enabled);

        // Keybind row.
        ui->text(ui->user, StringView(c.text.Text("settings.care_key", "Care hotkey")));
        if (HAS_UI_FIELD(ui, same_line)) {
            ui->same_line(ui->user, 0.0f, -1.0f);
        }
        const bool listening = c.capturingKey.load(std::memory_order_acquire);
        const std::string keyBtn =
            (listening ? c.text.Text("settings.key_listening", "Press a key (Esc cancels)")
                       : FormatKeyName(c.text, c.settings.careKey)) +
            "###kc.bind";
        if (ui->button(ui->user, StringView(keyBtn), 0.0f, 0.0f) != 0) {
            if (listening) {
                c.capturingKey.store(false, std::memory_order_release);
            } else {
                CabbirdInputSnapshotV1 sample{sizeof(sample)};
                if (Succeeded(c.input->snapshot(c.input->user, &sample))) {
                    c.captureStartSequence = sample.sequence;
                    c.capturingKey.store(true, std::memory_order_release);
                }
            }
        }
        if (HAS_UI_FIELD(ui, same_line)) {
            ui->same_line(ui->user, 0.0f, -1.0f);
        }
        if (ui->button(ui->user, StringView(c.text.Label("settings.key_reset", "Reset F8", "kc.reset")), 0.0f,
                       0.0f) != 0) {
            c.capturingKey.store(false, std::memory_order_release);
            c.settings.careKey = kDefaultCareKey;
            c.hotkeysDirty.store(true, std::memory_order_release);
        }
        HandleKeyCapture(c, c.settings);

        if (c.settings.enabled != 0 && c.settings.careKey != 0u &&
            c.hotkeyConflict.load(std::memory_order_acquire)) {
            ui->text(ui->user,
                     StringView(c.text.Text("settings.key_conflict",
                                            "Hotkey conflicts with another binding; please rebind")));
        }

        ui->separator(ui->user);
        ui->text(ui->user, StringView(c.text.Text("settings.section_targets", "Target Kibo scope")));
        ui->checkbox(
            ui->user,
            StringView(c.text.Label("settings.include_home_stationed",
                                    "Homestead stationed Kibos (work, ranch, rest, hub)", "kc.home")),
            &c.settings.includeHomeStationed);
        ui->checkbox(
            ui->user,
            StringView(c.text.Label("settings.include_formation", "Current formation Kibos", "kc.formation")),
            &c.settings.includeFormationPets);
        ui->checkbox(
            ui->user,
            StringView(c.text.Label("settings.include_show_pets", "Homestead showcase Kibos", "kc.show")),
            &c.settings.includeShowPets);
        ui->checkbox(
            ui->user,
            StringView(c.text.Label("settings.include_all_owned", "Also include all owned Kibos in Kibo Box",
                                    "kc.allowned")),
            &c.settings.includeAllOwnedPets);

        ui->separator(ui->user);
        ui->text(ui->user, StringView(c.text.Text("settings.section_behavior", "Execution & native F interaction")));
        ui->checkbox(
            ui->user,
            StringView(c.text.Label("settings.pet_until_cap", "Repeat automatically until daily favor cap",
                                    "kc.untilcap")),
            &c.settings.petUntilDailyCap);
        ui->checkbox(
            ui->user,
            StringView(c.text.Label("settings.skip_max_favor", "Skip Kibos already at max favor level",
                                    "kc.skipmax")),
            &c.settings.skipMaxFavorLevel);
        ui->checkbox(ui->user,
                     StringView(c.text.Label("settings.skip_species", "Skip the same species at daily cap", "kc.species")),
                     &c.settings.skipCappedSameSpecies);
        ui->checkbox(
            ui->user,
            StringView(c.text.Label("settings.record_count", "Also report caress count (dailies & achievements)",
                                    "kc.record")),
            &c.settings.recordCaressCount);
        ui->checkbox(
            ui->user,
            StringView(c.text.Label("settings.show_native_hud", "Show native favor-up HUD above nearby Kibos",
                                    "kc.hud")),
            &c.settings.showNativeHud);
        ui->checkbox(
            ui->user,
            StringView(c.text.Label("settings.intercept_native",
                                    "Intercept native F petting (skip crouch animation)", "kc.intercept")),
            &c.settings.interceptNativeCaress);
        if (c.settings.interceptNativeCaress != 0) {
            ui->checkbox(
                ui->user,
                StringView(c.text.Label("settings.intercept_all",
                                        "Also pet all target Kibos when intercepting native F", "kc.interceptall")),
                &c.settings.interceptPetsAll);
        }
        ui->checkbox(
            ui->user,
            StringView(c.text.Label("settings.auto_enter_home", "Auto-pet once when entering homestead",
                                    "kc.autoenter")),
            &c.settings.autoCareOnEnterHome);
        ui->checkbox(
            ui->user,
            StringView(c.text.Label("settings.only_in_home", "Only active inside homestead", "kc.onlyhome")),
            &c.settings.onlyInHome);

        Sanitize(c.settings);
        if (c.settings != before) {
            if (c.settings.enabled != before.enabled || c.settings.careKey != before.careKey) {
                c.hotkeysDirty.store(true, std::memory_order_release);
            }
            static_cast<void>(c.store.QueueSave(c.settings));
        }
    } catch (...) {}
}

inline void WindowHidden(Context& c) noexcept {
    c.capturingKey.store(false, std::memory_order_release);
}

} // namespace kibo_care_embed
