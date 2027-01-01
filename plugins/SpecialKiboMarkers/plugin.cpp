// SPDX-License-Identifier: AGPL-3.0-only
// Standalone adapter for the shared map module.
#include "cabbird/kibo_markers/marker_module.hpp"

namespace {
using namespace cabbird::sdk;
CabbirdStatusV1 Status(std::uint32_t code) noexcept { return {code, 0, {}}; }
struct Context {
    explicit Context(const CabbirdHostApiV1* host) : text(host) {}
    Localizer text;
    special_kibo::markers::Module markers;
    const CabbirdWindowServiceV1* windows{};
    CabbirdGenerationHandleV1 window{};
};
CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output) return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        const Host services(host);
        c->windows = services.Query<CabbirdWindowServiceV1>(CABBIRD_WINDOW_SERVICE_V1_ID).get();
        if (!c->windows || c->windows->struct_size < sizeof(*c->windows) ||
            !c->windows->register_window || !c->windows->release_window ||
            !c->windows->state || !c->windows->begin || !c->windows->end)
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        const auto profile = LoadProfile(services, "compatibility.profile.json",
            {"ap", "GameAssembly.dll", "il2cpp", "special-kibo-map-scan-v1"});
        if (!profile) return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        const auto status = c->markers.Bind(host, c->text, profile.value());
        if (!Succeeded(status)) return status;
        *output = c.release();
        return Ok();
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}
CabbirdStatusV1 CABBIRD_CALL Start(void* user) noexcept {
    try {
        auto& c = *static_cast<Context*>(user);
        const auto title = c.text.Text("window.title", "Special Kibo Markers");
        CabbirdWindowSpecV1 window{sizeof(window)};
        window.id = StringView("special-kibo-markers"); window.title = StringView(title);
        window.initial_width = 400; window.initial_height = 390;
        window.minimum_width = 260; window.minimum_height = 135;
        window.maximum_width = 8192; window.maximum_height = 8192; window.default_open = 1;
        const auto status = c.windows->register_window(c.windows->user, &window, &c.window);
        if (!Succeeded(status)) return status;
        const auto started = c.markers.Start();
        if (!Succeeded(started)) {
            c.windows->release_window(c.windows->user, c.window);
            c.window = {};
        }
        return started;
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}
void CABBIRD_CALL Update(void* user, double) noexcept {
    static_cast<Context*>(user)->markers.Update();
}
void CABBIRD_CALL Draw(void* user, const CabbirdUiServiceV1* ui) noexcept {
    try {
        auto& c = *static_cast<Context*>(user);
        CabbirdWindowStateV1 state{sizeof(state)};
        if (!c.markers.Running() || !c.window.id ||
            !Succeeded(c.windows->state(c.windows->user, c.window, &state)) || !state.open) {
            c.markers.CancelCapture();
            return;
        }
        std::int32_t visible{};
        if (!Succeeded(c.windows->begin(c.windows->user, c.window, 0, &visible))) {
            c.markers.CancelCapture();
            return;
        }
        struct End { Context& c; ~End() { static_cast<void>(c.windows->end(c.windows->user, c.window)); } } end{c};
        if (!visible) { c.markers.CancelCapture(); return; }
        c.markers.DrawScan(ui);
        c.markers.DrawStatus(ui);
        c.markers.DrawOptions(ui);
    } catch (...) {}
}
CabbirdStatusV1 CABBIRD_CALL Stop(void* user, std::uint32_t) noexcept {
    try {
        auto& c = *static_cast<Context*>(user);
        const auto status = c.markers.Stop();
        if (!Succeeded(status)) return status;
        if (c.window.id) {
            const auto released = c.windows->release_window(c.windows->user, c.window);
            if (!Succeeded(released) && released.code != CABBIRD_STATUS_V1_NOT_FOUND) return released;
            c.window = {};
        }
        return Ok();
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}
void CABBIRD_CALL Unload(void* user) noexcept { try { delete static_cast<Context*>(user); } catch (...) {} }
} // namespace

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1* descriptor) {
    if (!descriptor || descriptor->struct_size < sizeof(*descriptor) || descriptor->api_major != CABBIRD_PLUGIN_API_V1_MAJOR)
        return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    descriptor->id = StringView("cabbird.special-kibo-markers");
    descriptor->name = StringView("Special Kibo Markers");
    descriptor->author = StringView("Cabbird / DayDreamerDD / z1364525045 / CarolBicsi"); descriptor->version = StringView("1.1.12");
    descriptor->on_load = Load; descriptor->on_start = Start; descriptor->on_stop = Stop;
    descriptor->on_unload = Unload; descriptor->on_update = Update; descriptor->on_draw = Draw;
    return Ok();
}
