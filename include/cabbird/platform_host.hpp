#pragma once

#include <abc/platform_host.hpp>
#include "cabbird/config.hpp"
#include "cabbird/platform_ui_model.hpp"
#include "cabbird/platform_settings.hpp"
#include "cabbird/service_graph.hpp"
#include "cabbird/structured_logger.hpp"
#include "cabbird/unity_compatibility.hpp"
#include "cabbird/unitymem_compat.hpp"

namespace cabbird {
class UnityAdapter;
class PluginManager;

using abc::PlatformUiPerformanceStage;
using abc::ApplyHostUiManagementExpansionRequest;
using abc::DrawPlatformUi;
using abc::FlushPlatformUiActions;
using abc::PlatformUiCapturingHotkey;
using abc::PreparePlatformUiResources;
using abc::QuarantinePlatformUi;
using abc::RevealPlatformUi;
using abc::ShutdownPlatformUi;
using abc::SyncPlatformPluginWindowRects;
using abc::PlatformUiQuarantined;
using abc::StandaloneHostQuarantined;

struct PlatformDiagnostics : abc::PlatformDiagnostics {
    std::function<UnityCompatibilitySnapshot()> unity_compatibility;
};

void RunPlatform(
    const std::filesystem::path& root,
    const AnalyzerConfig& config,
    std::stop_token stop_token = {},
    cabbird::CoreMemoryServices memory_services = {},
    std::shared_ptr<cabbird::UnityAdapter> adapter = {},
    PlatformDiagnostics diagnostics = {},
    std::shared_ptr<PluginManager> plugins = {});
void RunEmbeddedPlatform(
    const std::filesystem::path& root,
    const AnalyzerConfig& config,
    std::stop_token stop_token = {},
    cabbird::CoreMemoryServices memory_services = {},
    std::shared_ptr<cabbird::UnityAdapter> adapter = {},
    PlatformDiagnostics diagnostics = {},
    std::shared_ptr<PluginManager> plugins = {});
[[nodiscard]] bool InitializePlatformUi(
    PluginManager& plugins,
    PlatformDiagnostics diagnostics,
    std::shared_ptr<PluginManager> plugin_owner);
// The embedded host implements this fence and must retain its native generation.
[[nodiscard]] bool PlatformHostQuarantined(const PluginManager* owner = nullptr) noexcept;
}  // namespace cabbird
