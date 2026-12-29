#include "cabbird/platform_host.hpp"
#include "cabbird/platform_notice.hpp"
#include "cabbird/plugin_manager.hpp"
#include "cabbird/unity_adapter.hpp"
#include "cabbird/unity_services.hpp"
#include "cabbird/cabbird_ui_theme.hpp"
#include "cabbird/unity_platform_host_page_provider.hpp"
#include "platform_logo_embedded.hpp"
#include <abc/render/embedded_host.hpp>
#include <abc/render/dx11/backend.hpp>

#include <utility>

namespace cabbird {
namespace {
abc::PlatformDiagnostics NormalizeDiagnostics(PlatformDiagnostics diagnostics) {
    if (diagnostics.page_provider == nullptr) {
        diagnostics.page_provider = CreateUnityPlatformHostPageProvider(
            std::move(diagnostics.unity_compatibility));
    }
    if (diagnostics.logo_bytes.empty()) {
        diagnostics.logo_bytes = std::span<const std::uint8_t>(
            embedded::kPlatformLogoBytes, embedded::kPlatformLogoSize);
    }
    if (!diagnostics.notice_source.embedded_payload &&
        diagnostics.notice_source.remote_base_url.empty()) {
        diagnostics.notice_source = CreateProductNoticeSource();
    }
    diagnostics.features.notice_behavior = abc::PlatformHostNoticeBehavior::SessionAcceptance;
    diagnostics.features.initial_performance_sort = abc::PlatformPerformanceSort::MillisecondsPerSecond;
    diagnostics.features.fill_standalone_client = true;
    diagnostics.features.adaptive_notice_colors = true;
    diagnostics.features.opaque_management_canvas = true;
    diagnostics.features.plugin_window_occlusion = false;
    diagnostics.features.draw_persistent_plugins_when_hidden = true;
    diagnostics.features.standalone_plugin_resources = true;
    diagnostics.features.reserve_floating_controls_space = true;
    diagnostics.features.card_shadows = false;
    diagnostics.features.defer_hidden_snapshots = true;
    return std::move(static_cast<abc::PlatformDiagnostics&>(diagnostics));
}
}  // namespace

bool InitializePlatformUi(PluginManager& plugins, PlatformDiagnostics diagnostics,
    std::shared_ptr<PluginManager> plugin_owner) {
    return abc::InitializePlatformUi(plugins, NormalizeDiagnostics(std::move(diagnostics)),
        std::move(plugin_owner));
}

void RunPlatform(const std::filesystem::path& root, const AnalyzerConfig& config,
    std::stop_token stop_token, cabbird::CoreMemoryServices memory_services,
    std::shared_ptr<cabbird::UnityAdapter> adapter, PlatformDiagnostics diagnostics,
    std::shared_ptr<PluginManager> plugins) {
    auto common = NormalizeDiagnostics(std::move(diagnostics));
    if (adapter != nullptr && !common.game_tick_source) {
        common.game_tick_source.set_callback = [adapter](std::function<void(double)> callback) {
            adapter->SetTickCallback(std::move(callback));
        };
        common.game_tick_source.clear_callback = [adapter](std::chrono::milliseconds timeout) {
            return adapter->ClearTickCallback(timeout);
        };
    }
    abc::PlatformHostConfig host_config;
    host_config.platform_visible = config.platform_visible;
    host_config.platform_toggle_key = config.platform_toggle_key;
    host_config.platform_hide_all_key = config.platform_hide_all_key;
    host_config.platform_attach_to_process_window = config.platform_attach_to_process_window;
    abc::PlatformWindowAppearance appearance;
    appearance.show_in_taskbar = true;
    appearance.close_exits = true;
    appearance.allow_standalone_transparency = false;
    appearance.minimize_on_menu_toggle = true;
    appearance.keep_attached_window_visible = true;
    appearance.close_collapses_attached_menu = true;
    appearance.initial_width = 1080;
    appearance.initial_height = 720;
    abc::RunPlatform(root, host_config, stop_token, memory_services, std::move(common),
        std::move(plugins), std::move(appearance));
}
void RunEmbeddedPlatform(const std::filesystem::path& root, const AnalyzerConfig& config,
    std::stop_token stop_token, cabbird::CoreMemoryServices memory_services,
    std::shared_ptr<cabbird::UnityAdapter> adapter, PlatformDiagnostics diagnostics,
    std::shared_ptr<PluginManager> plugins) {
    static_cast<void>(memory_services);
    auto common = NormalizeDiagnostics(std::move(diagnostics));
    if (adapter != nullptr && !common.game_tick_source) {
        common.game_tick_source.set_callback = [adapter](std::function<void(double)> callback) {
            adapter->SetTickCallback(std::move(callback));
        };
        common.game_tick_source.clear_callback = [adapter](std::chrono::milliseconds timeout) {
            return adapter->ClearTickCallback(timeout);
        };
    }
    abc::PlatformHostConfig host_config;
    host_config.platform_visible = config.platform_visible;
    host_config.platform_toggle_key = config.platform_toggle_key;
    host_config.platform_hide_all_key = config.platform_hide_all_key;
    host_config.platform_attach_to_process_window = config.platform_attach_to_process_window;
    abc::render::EmbeddedHostExtension extension;
    extension.overlay_frame = [](ImGuiContext* context) {
        cabbird::RunHostOverlayFrame(context, &CabbirdUiFontForPixelSize);
    };
    abc::render::RunEmbeddedPlatform(root, host_config, stop_token, std::move(common),
        std::move(plugins), abc::render::dx11::CreateDx11EmbeddedRenderer({
            .proxy_swap_chain_support = true}), std::move(extension));
}

bool PlatformHostQuarantined(const PluginManager* owner) noexcept {
    return abc::render::PlatformHostQuarantined(owner);
}

}  // namespace cabbird
