// Scales the controlled character's animation playback speed independently of
// movement. Resolves AliveEntity.get_biologyAvatar -> BiologyAvatar.get_animator
// -> PlayableAnimator.set_speed by name from live IL2CPP metadata; no RVA is
// hardcoded. Disabling or resetting restores normal (1.0) animation speed.
#include "cabbird/plugin_support/spatial.hpp"
#include "cabbird/sdk/localization.hpp"
#include "cabbird/sdk/profile.hpp"
#include "cabbird/sdk/services/il2cpp.h"
#include "cabbird/sdk/config_save_queue.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace {
using namespace cabbird::sdk;
using namespace cabbird::plugins;
using Object = CabbirdIl2CppObjectV1;
using Runtime = cabbird::sdk::il2cpp::Context;

constexpr float kMinimumFactor = 0.1f, kMaximumFactor = 20.0f, kDefaultFactor = 2.0f;
constexpr std::string_view kContract = "cabbird.action-speed.v1";

struct Settings {
    int enabled{0};
    float factor{kDefaultFactor};
    bool operator==(const Settings&) const = default;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(Settings, enabled, factor)
Json Schema() {
    Json f = {{"type", "number"}, {"minimum", kMinimumFactor}, {"maximum", kMaximumFactor}};
    return ObjectSchema({{"enabled", ToggleSchema()}, {"factor", f}});
}
bool Valid(const Settings& s) { return Toggle(s.enabled) && s.factor >= kMinimumFactor && s.factor <= kMaximumFactor; }

struct Context {
    explicit Context(const CabbirdHostApiV1* host) : text(host), host(host) {}
    cabbird::sdk::Localizer text;
    ConfigStore config;
    const CabbirdHostApiV1* host{};
    const CabbirdUiServiceV1* ui{};
    const CabbirdCoreServiceV1* core{};
    const CabbirdIl2CppServiceV1* il2cpp{};
    const CabbirdUnityPlayerServiceV1* player{};
    const CabbirdWindowServiceV1* windows{};
    CabbirdGenerationHandleV1 window{};
    Settings settings;
    std::atomic_bool enabled{false};
    std::atomic<float> factor{kDefaultFactor};
    std::atomic<std::uint64_t> entityId{};
    std::atomic_bool applied{false};
    std::chrono::steady_clock::time_point nextApply{};
    std::uintptr_t controllerOffset{}, animatorOffset{};
    std::atomic_bool apply_failure_logged{}, save_failure_logged{}, draw_failure_logged{}, restore_failure_logged{};
    std::atomic_bool profile_failure_logged{};
    std::atomic<std::uint32_t> reported{};
};

void LogOnce(Context& c, std::atomic_bool& reported, std::string_view key, std::string_view english) noexcept {
    if (!c.core || !c.core->log || reported.exchange(true)) return;
    try { c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_ERROR, StringView(c.text.Text(key, english))); }
    catch (...) {}
}
void LogBit(Context& c, std::uint32_t bit, std::string_view english) noexcept {
    if (!c.core || !c.core->log || (c.reported.fetch_or(bit) & bit)) return;
    try { c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(english)); }
    catch (...) {}
}

bool SetSpeed(void* raw, const CabbirdIl2CppApiV1* api, float value) noexcept {
    auto& c = *static_cast<Context*>(raw);
    if (!api || api->struct_size < sizeof(*api) || api->api_version != 1) return false;
    Runtime runtime(*api);
    using Il2CppClass = cabbird::sdk::il2cpp::Il2CppClass;
    const auto* alive = runtime.FindClassAnyImage("Lens.Gameplay.Modules.BigWorld", "AliveEntity");
    const auto* bio = runtime.FindClassAnyImage("Lens.Gameplay.Managers.CostumeChangeManager", "BiologyAvatar");
    const auto* anim = runtime.FindClassAnyImage("Lens.Gameplay.Modules.BigWorld.PlayableAnimator", "PlayableAnimator");
    const auto* getBio = alive ? runtime.FindMethodBySignature(const_cast<Il2CppClass*>(alive), "get_biologyAvatar", {}) : nullptr;
    const auto* setSpeed = anim ? runtime.FindMethodBySignature(const_cast<Il2CppClass*>(anim), "set_speed", {"System.Single"}) : nullptr;
    const auto entity = reinterpret_cast<Object*>(static_cast<std::uintptr_t>(c.entityId.load()));
    if (!alive || !bio || !anim) { LogBit(c, 1, "ActionSpeed classes not found"); return false; }
    if (!getBio || !setSpeed) { LogBit(c, 2, "ActionSpeed methods not found"); return false; }
    if (!entity) { LogBit(c, 4, "ActionSpeed no player entity"); return false; }
    Object* avatar{};
    if (!runtime.Invoke(getBio, entity, nullptr, &avatar) || !avatar) { LogBit(c, 8, "ActionSpeed get_biologyAvatar failed"); return false; }
    std::uintptr_t controllerPtr{}, animatorPtr{};
    if (!c.core || !c.core->read_memory ||
        !Succeeded(c.core->read_memory(c.core->user, reinterpret_cast<std::uintptr_t>(avatar) + c.controllerOffset,
            {reinterpret_cast<std::uint8_t*>(&controllerPtr), sizeof(controllerPtr)})) || !controllerPtr) {
        LogBit(c, 128, "ActionSpeed avatarController null"); return false;
    }
    if (!Succeeded(c.core->read_memory(c.core->user, controllerPtr + c.animatorOffset,
            {reinterpret_cast<std::uint8_t*>(&animatorPtr), sizeof(animatorPtr)})) || !animatorPtr) {
        LogBit(c, 16, "ActionSpeed m_Animator null"); return false;
    }
    auto* animator = reinterpret_cast<Object*>(animatorPtr);
    void* args[]{&value};
    Object* ignored{};
    if (!runtime.Invoke(setSpeed, animator, args, &ignored)) { LogBit(c, 32, "ActionSpeed set_speed failed"); return false; }
    LogBit(c, 64, "ActionSpeed applied");
    return true;
}

CabbirdStatusV1 CABBIRD_CALL Apply(void* raw, const CabbirdIl2CppApiV1* api) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        if (!SetSpeed(raw, api, c.factor.load())) return Status(CABBIRD_STATUS_V1_NOT_FOUND);
        c.applied.store(true);
        return Ok();
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}
CabbirdStatusV1 CABBIRD_CALL Restore(void* raw, const CabbirdIl2CppApiV1* api) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        if (!SetSpeed(raw, api, 1.0f)) return Status(CABBIRD_STATUS_V1_NOT_FOUND);
        c.applied.store(false);
        return Ok();
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}

void CABBIRD_CALL Update(void* raw, double) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        if (!c.player && c.host) c.player = Query<CabbirdUnityPlayerServiceV1>(c.host, CABBIRD_UNITY_PLAYER_SERVICE_V1_ID);
        if (!c.player || !c.player->snapshot) { c.entityId.store(0); return; }
        CabbirdUnityPlayerSnapshotV1 player{sizeof(player)};
        if (Succeeded(c.player->snapshot(c.player->user, &player)) && (player.flags & CABBIRD_UNITY_PLAYER_V1_VALID))
            c.entityId.store(player.entity_id);
        else
            c.entityId.store(0);
        if (!c.enabled.load()) {
            if (c.applied.exchange(false)) {
                const auto status = c.il2cpp->with_runtime(c.il2cpp->user, Restore, &c);
                if (!Succeeded(status))
                    LogOnce(c, c.restore_failure_logged, "log.restore_failed", "Action Speed could not restore normal animation speed.");
            }
            return;
        }
        if (!c.entityId.load()) return;
        const auto now = std::chrono::steady_clock::now();
        if (now < c.nextApply) return;
        c.nextApply = now + std::chrono::milliseconds(500);
        const auto status = c.il2cpp->with_runtime(c.il2cpp->user, Apply, &c);
        if (!Succeeded(status))
            LogOnce(c, c.apply_failure_logged, "log.apply_failed", "Action Speed could not set animation speed.");
    } catch (...) { auto& c = *static_cast<Context*>(raw); LogOnce(c, c.apply_failure_logged, "log.apply_failed", "Action Speed could not set animation speed."); }
}

void DrawContent(Context& c) {
    const auto* ui = c.ui;
    auto& s = c.settings;
    ui->checkbox(ui->user, StringView(c.text.Text("settings.enabled", "Adjust action speed")), &s.enabled);
    ui->slider_float(ui->user, StringView(c.text.Text("settings.factor", "Action speed factor")), &s.factor, kMinimumFactor, kMaximumFactor);
    if (ui->button(ui->user, StringView(c.text.Text("settings.reset", "Reset to normal")), 0.0f, 0.0f))
        s.enabled = 0;
}
void CABBIRD_CALL Draw(void* raw, const CabbirdUiServiceV1*) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        CabbirdWindowStateV1 state{sizeof(state)};
        if (!c.window.id || !Succeeded(c.windows->state(c.windows->user, c.window, &state)) || !state.open) return;
        std::int32_t visible{};
        if (!Succeeded(c.windows->begin(c.windows->user, c.window, 0, &visible))) return;
        struct End { Context& c; ~End() { static_cast<void>(c.windows->end(c.windows->user, c.window)); } } end{c};
        if (!visible) return;
        const auto before = c.settings;
        DrawContent(c);
        if (c.settings != before) {
            c.enabled.store(c.settings.enabled);
            c.factor.store(c.settings.factor);
            if (!c.config.Queue(Json(c.settings)))
                LogOnce(c, c.save_failure_logged, "log.save_failed", "Action Speed settings could not be queued for saving.");
        }
    } catch (...) { auto& c = *static_cast<Context*>(raw); LogOnce(c, c.draw_failure_logged, "log.draw_failed", "Action Speed window update failed."); }
}

CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output) return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        c->core = Query<CabbirdCoreServiceV1>(host, CABBIRD_CORE_SERVICE_V1_ID);
        c->ui = Query<CabbirdUiServiceV1>(host, CABBIRD_UI_SERVICE_V1_ID);
        c->il2cpp = Query<CabbirdIl2CppServiceV1>(host, CABBIRD_IL2CPP_SERVICE_V1_ID);
        c->player = Query<CabbirdUnityPlayerServiceV1>(host, CABBIRD_UNITY_PLAYER_SERVICE_V1_ID);
        c->windows = Query<CabbirdWindowServiceV1>(host, CABBIRD_WINDOW_SERVICE_V1_ID);
        if (!c->ui || !c->ui->text || !c->ui->checkbox || !c->ui->slider_float || !c->ui->button || !c->il2cpp ||
            !c->il2cpp->with_runtime ||
            !c->windows || !c->windows->register_window || !c->windows->release_window ||
            !c->windows->state || !c->windows->begin || !c->windows->end) {
            std::string missing;
            if (!c->ui) missing += "ui ";
            if (!c->il2cpp) missing += "il2cpp ";
            if (!c->windows) missing += "window ";
            if (c->core && c->core->log)
                c->core->log(c->core->user, CABBIRD_CORE_LOG_LEVEL_V1_ERROR,
                    StringView("Action Speed missing services: " + missing));
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        }
        const auto status = c->config.Bind(host, "action-speed-settings", Schema());
        if (!Succeeded(status)) return status;
        try { if (const auto json = c->config.Read()) { const auto loaded = json->get<Settings>(); if (Valid(loaded)) c->settings = loaded; } }
        catch (...) {}
        // The two owned-object offsets are compatibility data, so they come from the packaged
        // profile rather than from this file; a profile that cannot supply them disables the
        // whole feature instead of writing through a guessed layout.
        if (auto profile = LoadProfile(Host(host), "compatibility.profile.json",
                {"ap", "GameAssembly.dll", "il2cpp", kContract})) {
            c->controllerOffset = profile.value().Value("avatarController", 0x1000, 8);
            c->animatorOffset = profile.value().Value("animator", 0x1000, 8);
        } else {
            LogOnce(*c, c->profile_failure_logged, "log.profile",
                "Action Speed: compatibility profile unavailable.");
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        }
        c->enabled.store(c->settings.enabled);
        c->factor.store(c->settings.factor);
        *output = c.release();
        return Ok();
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}
CabbirdStatusV1 CABBIRD_CALL Start(void* raw) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        const auto title = c.text.Text("window.title", "Action Speed");
        CabbirdWindowSpecV1 spec{};
        spec.struct_size = sizeof(spec);
        spec.id = StringView("action-speed");
        spec.title = StringView(title);
        spec.initial_width = 360; spec.initial_height = 180;
        spec.minimum_width = 100; spec.minimum_height = 100;
        spec.maximum_width = 8192; spec.maximum_height = 8192;
        spec.default_open = 1;
        return c.windows->register_window(c.windows->user, &spec, &c.window);
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}
CabbirdStatusV1 CABBIRD_CALL Stop(void* raw, std::uint32_t) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        if (c.applied.exchange(false))
            static_cast<void>(c.il2cpp->with_runtime(c.il2cpp->user, Restore, &c));
        if (!c.config.Stop()) return Status(CABBIRD_STATUS_V1_FAILED);
        if (!c.window.id) return Ok();
        const auto released = c.windows->release_window(c.windows->user, c.window);
        if (!Succeeded(released) && released.code != CABBIRD_STATUS_V1_NOT_FOUND) return released;
        c.window = {};
        return Ok();
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}
void CABBIRD_CALL Unload(void* raw) noexcept { try { delete static_cast<Context*>(raw); } catch (...) {} }
}  // namespace

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1* d) {
    if (!d || d->struct_size < sizeof(*d)) return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {}};
    *d = {sizeof(*d), CABBIRD_PLUGIN_API_V1_MAJOR, CABBIRD_PLUGIN_API_V1_MINOR,
          StringView("cabbird.action-speed"), StringView("Action Speed"), StringView("Cabbird"), StringView("1.0.0"),
          Load, Start, Stop, Unload, Update, Draw};
    return Ok();
}