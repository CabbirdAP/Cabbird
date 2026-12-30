// SPDX-License-Identifier: AGPL-3.0-only
// Standalone adapter. The daily journal embeds the same tracker.
#include "cabbird/gacha/tracker.hpp"
#include "cabbird/plugin_support/automation.hpp"

namespace {
using namespace skd_draw;
constexpr std::string_view kId = "sakuya.gacha-tracker";

CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output) return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        const auto status = Bind(host, c.get());
        if (!Succeeded(status)) return status;
        *output = c.release();
        return Ok();
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}

void CABBIRD_CALL DrawWindow(void* raw, const CabbirdUiServiceV1* ui) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        if (!c.window.id) return;
        const automation::WindowFrame frame(c.windows, c.window);
        if (frame) Draw(&c, ui);
    } catch (...) {}
}

CabbirdStatusV1 CABBIRD_CALL Start(void* raw) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        const auto cleanup = RegisterCleanup(c);
        if (!Succeeded(cleanup)) return cleanup;
        CabbirdWindowSpecV1 spec{sizeof(spec)};
        spec.id = StringView("gacha-tracker-main");
        const auto title = c.text.Text("window.title", "Gacha Tracker");
        spec.title = StringView(title);
        spec.initial_width = 900; spec.initial_height = 620;
        spec.minimum_width = 320; spec.minimum_height = 320;
        return c.windows->register_window(c.windows->user, &spec, &c.window);
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}

void CABBIRD_CALL Unload(void* raw) noexcept {
    try { delete static_cast<Context*>(raw); } catch (...) {}
}
} // namespace

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1* d) {
    if (!d || d->struct_size < sizeof(*d) || d->api_major != CABBIRD_PLUGIN_API_V1_MAJOR)
        return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    d->id = StringView(kId);
    d->name = StringView("Gacha Tracker");
    d->author = StringView("Sakuya / CarolBicsi");
    d->version = StringView("0.1.3");
    d->struct_size = sizeof(*d);
    d->api_minor = CABBIRD_PLUGIN_API_V1_MINOR;
    d->on_load = Load;
    d->on_start = Start;
    d->on_stop = Stop;
    d->on_unload = Unload;
    d->on_update = Update;
    d->on_draw = DrawWindow;
    return Ok();
}
