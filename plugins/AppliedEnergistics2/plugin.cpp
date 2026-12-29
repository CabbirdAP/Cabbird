// Applied Energistics 2 (AE2-inspired) home crafting planner and order terminal.
// Initial scaffold for Draft PR; recipe graph, star-priority planner, preview UI,
// and order execution will be implemented on this branch.
#include "cabbird/sdk/cpp.hpp"
#include "cabbird/sdk/localization.hpp"
#include "cabbird/sdk/plugin_window.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace {
using namespace cabbird::sdk;

constexpr auto kPluginId = "cabbird.applied-energistics-2";
constexpr auto kPluginName = "Applied Energistics 2";
constexpr auto kPluginAuthor = "EeeMaoY";
constexpr auto kPluginVersion = "0.1.0";

struct Context {
    const CabbirdUiServiceV1* ui{};
    Localizer text;
    std::string window_title;
    float window_width{720.0f};
    float window_height{520.0f};
    bool window_initialized{};
    std::uint64_t ui_handle{};
};

void CABBIRD_CALL DrawUi(void* raw) noexcept {
    if (raw == nullptr) return;
    auto& ctx = *static_cast<Context*>(raw);
    if (ctx.ui == nullptr) return;
    try {
        PluginWindow window(ctx.ui, ctx.window_title, ctx.window_width, ctx.window_height, ctx.window_initialized);
        if (!window) return;
    } catch (...) {
    }
}

CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (host == nullptr || output == nullptr) return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {}};
    *output = nullptr;
    try {
        auto ctx = std::make_unique<Context>();
        ctx->text = Localizer(host);
        ctx->window_title = ctx->text.Text("window.title", kPluginName);

        const auto ui = Host(host).Query<CabbirdUiServiceV1>(CABBIRD_UI_SERVICE_V1_ID);
        if (!ui || ui->struct_size < sizeof(CabbirdUiServiceV1) || ui->register_draw == nullptr ||
            ui->unregister_draw == nullptr) {
            return {CABBIRD_STATUS_V1_UNAVAILABLE, 0, {}};
        }
        ctx->ui = ui.get();

        *output = ctx.release();
        return Ok();
    } catch (...) {
        return {CABBIRD_STATUS_V1_FAILED, 0, {}};
    }
}

CabbirdStatusV1 CABBIRD_CALL Start(void* raw) noexcept {
    if (raw == nullptr) return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {}};
    auto& ctx = *static_cast<Context*>(raw);
    try {
        if (ctx.ui_handle == 0 && ctx.ui != nullptr) {
            const auto status = ctx.ui->register_draw(ctx.ui->user, DrawUi, raw, &ctx.ui_handle);
            if (!Succeeded(status)) return status;
        }
        return Ok();
    } catch (...) {
        return {CABBIRD_STATUS_V1_FAILED, 0, {}};
    }
}

CabbirdStatusV1 CABBIRD_CALL Stop(void* raw, std::uint32_t) noexcept {
    if (raw == nullptr) return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {}};
    auto& ctx = *static_cast<Context*>(raw);
    try {
        if (ctx.ui_handle != 0 && ctx.ui != nullptr) {
            ctx.ui->unregister_draw(ctx.ui->user, ctx.ui_handle);
            ctx.ui_handle = 0;
        }
        return Ok();
    } catch (...) {
        return {CABBIRD_STATUS_V1_FAILED, 0, {}};
    }
}

void CABBIRD_CALL Unload(void* raw) noexcept {
    try {
        if (raw == nullptr) return;
        (void)Stop(raw, 0);
        delete static_cast<Context*>(raw);
    } catch (...) {
    }
}
} // namespace

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(
    CabbirdPluginDescriptorV1* descriptor) {
    if (descriptor == nullptr || descriptor->struct_size < sizeof(*descriptor) ||
        descriptor->api_major != CABBIRD_PLUGIN_API_V1_MAJOR) {
        return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {}};
    }
    *descriptor = {sizeof(*descriptor), CABBIRD_PLUGIN_API_V1_MAJOR, CABBIRD_PLUGIN_API_V1_MINOR,
                   StringView(kPluginId), StringView(kPluginName),
                   StringView(kPluginAuthor), StringView(kPluginVersion),
                   Load, Start, Stop, Unload, nullptr, nullptr};
    return Ok();
}
