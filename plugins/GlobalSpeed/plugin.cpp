// Scales global game speed by setting UnityEngine.Time.timeScale while enabled.
// The factor and enabled state persist across restarts. No compatibility profile
// is needed: the method is resolved by name from the live IL2CPP metadata.
#include "cabbird/plugin_support/spatial.hpp"
#include "cabbird/sdk/cpp.hpp"
#include "cabbird/sdk/localization.hpp"
#include "cabbird/sdk/services/il2cpp.h"
#include "cabbird/sdk/config_save_queue.hpp"

#include <atomic>
#include <chrono>
#include <memory>
#include <string_view>

namespace {
using namespace cabbird::sdk;
using namespace cabbird::plugins;
using Object = CabbirdIl2CppObjectV1;
using Runtime = cabbird::sdk::il2cpp::Context;

constexpr float kMinimumFactor = 0.1f, kMaximumFactor = 20.0f, kDefaultFactor = 2.0f;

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
    explicit Context(const CabbirdHostApiV1* host) : text(host) {}
    cabbird::sdk::Localizer text;
    ConfigStore config;
    const CabbirdUiServiceV1* ui{};
    const CabbirdCoreServiceV1* core{};
    const CabbirdIl2CppServiceV1* il2cpp{};
    const CabbirdWindowServiceV1* windows{};
    CabbirdGenerationHandleV1 window{};
    Settings settings;
    std::atomic_bool enabled{false};
    std::atomic<float> factor{kDefaultFactor};
    std::atomic_bool applied{false};
    std::chrono::steady_clock::time_point nextApply{};
    std::atomic_bool apply_failure_logged{}, save_failure_logged{}, draw_failure_logged{}, restore_failure_logged{};
};

void LogOnce(Context& c, std::atomic_bool& reported, std::string_view key, std::string_view english) noexcept {
    if (!c.core || !c.core->log || reported.exchange(true)) return;
    try { c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_ERROR, StringView(c.text.Text(key, english))); }
    catch (...) {}
}

CabbirdStatusV1 CABBIRD_CALL Apply(void* raw, const CabbirdIl2CppApiV1* api) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        if (!api || api->struct_size < sizeof(*api) || api->api_version != 1) return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        Runtime runtime(*api);
        using Il2CppClass = cabbird::sdk::il2cpp::Il2CppClass;
        const auto* time = runtime.FindClassAnyImage("UnityEngine", "Time");
        const auto* setScale = time ? runtime.FindMethodBySignature(const_cast<Il2CppClass*>(time), "set_timeScale", {"System.Single"}) : nullptr;
        if (!setScale) return Status(CABBIRD_STATUS_V1_NOT_FOUND);
        float value = c.factor.load();
        void* args[]{&value};
        Object* ignored{};
        if (!runtime.Invoke(setScale, nullptr, args, &ignored)) return Status(CABBIRD_STATUS_V1_FAILED);
        c.applied.store(true);
        return Ok();
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}

CabbirdStatusV1 CABBIRD_CALL Restore(void* raw, const CabbirdIl2CppApiV1* api) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        if (!api || api->struct_size < sizeof(*api) || api->api_version != 1) return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        Runtime runtime(*api);
        using Il2CppClass = cabbird::sdk::il2cpp::Il2CppClass;
        const auto* time = runtime.FindClassAnyImage("UnityEngine", "Time");
        const auto* setScale = time ? runtime.FindMethodBySignature(const_cast<Il2CppClass*>(time), "set_timeScale", {"System.Single"}) : nullptr;
        if (!setScale) return Status(CABBIRD_STATUS_V1_NOT_FOUND);
        float value = 1.0f;
        void* args[]{&value};
        Object* ignored{};
        if (!runtime.Invoke(setScale, nullptr, args, &ignored)) return Status(CABBIRD_STATUS_V1_FAILED);
        c.applied.store(false);
        return Ok();
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}

void CABBIRD_CALL Update(void* raw, double) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        if (!c.enabled.load()) {
            if (c.applied.exchange(false)) {
                const auto status = c.il2cpp->with_runtime(c.il2cpp->user, Restore, &c);
                if (!Succeeded(status))
                    LogOnce(c, c.restore_failure_logged, "log.restore_failed", "Global speed could not restore the normal time scale.");
            }
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now < c.nextApply) return;
        c.nextApply = now + std::chrono::milliseconds(500);
        const auto status = c.il2cpp->with_runtime(c.il2cpp->user, Apply, &c);
        if (!Succeeded(status))
            LogOnce(c, c.apply_failure_logged, "log.apply_failed", "Global speed could not set time scale.");
    } catch (...) { auto& c = *static_cast<Context*>(raw); LogOnce(c, c.apply_failure_logged, "log.apply_failed", "Global speed could not set time scale."); }
}

void DrawContent(Context& c) {
    const auto* ui = c.ui;
    auto& s = c.settings;
    ui->checkbox(ui->user, StringView(c.text.Text("settings.enabled", "Scale global speed")), &s.enabled);
    ui->slider_float(ui->user, StringView(c.text.Text("settings.factor", "Speed factor")), &s.factor, kMinimumFactor, kMaximumFactor);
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
        struct EndWindow { Context& c; ~EndWindow() { static_cast<void>(c.windows->end(c.windows->user, c.window)); } } end{c};
        if (!visible) return;
        const auto before = c.settings;
        DrawContent(c);
        if (c.settings != before) {
            c.enabled.store(c.settings.enabled);
            c.factor.store(c.settings.factor);
            if (!c.config.Queue(Json(c.settings)))
                LogOnce(c, c.save_failure_logged, "log.save_failed", "Global speed settings could not be queued for saving.");
        }
    } catch (...) { auto& c = *static_cast<Context*>(raw); LogOnce(c, c.draw_failure_logged, "log.draw_failed", "Global speed window update failed."); }
}

CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output) return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        c->core = Query<CabbirdCoreServiceV1>(host, CABBIRD_CORE_SERVICE_V1_ID);
        c->ui = Query<CabbirdUiServiceV1>(host, CABBIRD_UI_SERVICE_V1_ID);
        c->il2cpp = Query<CabbirdIl2CppServiceV1>(host, CABBIRD_IL2CPP_SERVICE_V1_ID);
        c->windows = Query<CabbirdWindowServiceV1>(host, CABBIRD_WINDOW_SERVICE_V1_ID);
        if (!c->ui || !c->ui->text || !c->ui->checkbox || !c->ui->slider_float || !c->ui->button || !c->il2cpp ||
            !c->il2cpp->with_runtime || !c->windows || !c->windows->register_window || !c->windows->release_window ||
            !c->windows->state || !c->windows->begin || !c->windows->end)
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        const auto status = c->config.Bind(host, "global-speed-settings", Schema());
        if (!Succeeded(status)) return status;
        try { if (const auto json = c->config.Read()) { const auto loaded = json->get<Settings>(); if (Valid(loaded)) c->settings = loaded; } }
        catch (...) {}
        c->enabled.store(c->settings.enabled);
        c->factor.store(c->settings.factor);
        *output = c.release();
        return Ok();
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}
CabbirdStatusV1 CABBIRD_CALL Start(void* raw) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        const auto title = c.text.Text("window.title", "Global Speed");
        CabbirdWindowSpecV1 spec{};
        spec.struct_size = sizeof(spec);
        spec.id = StringView("global-speed");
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
        if (c.applied.exchange(false)) {
            const auto status = c.il2cpp->with_runtime(c.il2cpp->user, Restore, &c);
            if (!Succeeded(status))
                LogOnce(c, c.restore_failure_logged, "log.restore_failed", "Global speed could not restore the normal time scale.");
        }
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
          StringView("cabbird.global-speed"), StringView("Global Speed"), StringView("Cabbird"), StringView("1.0.0"),
          Load, Start, Stop, Unload, Update, Draw};
    return Ok();
}