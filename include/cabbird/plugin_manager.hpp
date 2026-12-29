#pragma once

#include <abc/plugin_manager.hpp>
#include <abc/plugin_module_loader.hpp>
#include "cabbird/plugin_load_policy.hpp"
#include "cabbird/hook_manager.hpp"
#include "cabbird/i18n.hpp"
#include "cabbird/input_service.hpp"
#include "cabbird/ipc_registry.hpp"
#include "cabbird/plugin_file_watcher.hpp"
#include "cabbird/plugin_config_watcher.hpp"
#include "cabbird/plugin_enablement.hpp"
#include "cabbird/plugin_scope.hpp"
#include "cabbird/plugin_shadow_store.hpp"
#include "cabbird/ui_resource_registry.hpp"
#include "cabbird/ui_resource_render_backend.hpp"
#include "cabbird/structured_logger.hpp"
#include "cabbird/unitymem_compat.hpp"
#include "cabbird/plugin_ui_bridge.hpp"
#include "cabbird/unity_plugin_service_extension.hpp"

#include <utility>

namespace cabbird {
using abc::ScopedPlatformServices;
using abc::PluginCacheOwnerLease;
using abc::UiResourceWorkerGate;
using abc::PluginUsageObservation;
using abc::CallbackMetricsView;
using abc::PluginServiceVersionView;
using abc::PluginResourceCountsView;
using abc::PluginScopedCallbackMetricsView;
using abc::PluginPlatformDiagnosticsView;
using abc::PluginView;
using abc::PluginRuntimeDiagnosticsSnapshot;
using abc::PluginCallbackBudgets;
using abc::PluginMaintenanceTiming;
using abc::PluginCallbackEvidenceKind;
using abc::PluginCallbackEvidence;
using abc::PluginStopDiagnostic;
using abc::UiResourceWorkerDispatcher;

// Product composition only; lifecycle, service tables and hot reload live in abc.
class PluginManager : public abc::PluginManager {
public:
    void SetUiService(const CabbirdUiServiceV1* service) { abc::PluginManager::SetUiService(service); }

    PluginManager(std::filesystem::path root, std::filesystem::path plugin_directory,
        CoreMemoryServices memory_services = {}, PluginCallbackBudgets callback_budgets = {},
        std::shared_ptr<StructuredLogger> logger = {}, HotkeyDispatcher input_dispatcher = {},
        UiResourceWorkerDispatcher ui_resource_worker_dispatcher = {}, abc::IpcPost ipc_post = {},
        std::shared_ptr<HookManager> hooks = {})
        : PluginManager(std::move(root), std::move(plugin_directory), std::move(memory_services),
            callback_budgets, std::move(logger), std::move(input_dispatcher),
            std::move(ui_resource_worker_dispatcher), std::move(ipc_post), std::move(hooks),
            std::make_shared<abc::ManualMapPluginModuleLoader>()) {}

    void SetCompatibilityMode(bool enabled) noexcept { module_loader_->SetCompatibilityMode(enabled); }
    [[nodiscard]] cabbird::InputPollingInterest InputPollingInterest() const noexcept {
        try { return Input().PollingInterest(); } catch (...) { return {}; }
    }

private:
    static abc::PluginHostOptions Options(const std::shared_ptr<abc::ManualMapPluginModuleLoader>& loader) {
        abc::PluginHostOptions options;
        options.extensions.push_back(CreateUnityPluginServiceExtension());
        options.module_loader = loader;
        options.manual_mapping = true;
        options.atomic_shadow_publish = false;
        options.reclaim_cache_on_startup = false;
        options.load_policy = cabbird::PluginLoadPolicyError;
        return options;
    }
    PluginManager(std::filesystem::path root, std::filesystem::path plugin_directory,
        CoreMemoryServices memory_services, PluginCallbackBudgets callback_budgets,
        std::shared_ptr<StructuredLogger> logger, HotkeyDispatcher input_dispatcher,
        UiResourceWorkerDispatcher ui_resource_worker_dispatcher, abc::IpcPost ipc_post,
        std::shared_ptr<HookManager> hooks, std::shared_ptr<abc::ManualMapPluginModuleLoader> loader)
        : abc::PluginManager(std::move(root), std::move(plugin_directory), std::move(memory_services),
            callback_budgets, std::move(logger), std::move(input_dispatcher),
            std::move(ui_resource_worker_dispatcher), std::move(ipc_post), {}, std::move(hooks),
            Options(loader), CreatePluginUiServices), module_loader_(std::move(loader)) {}

    std::shared_ptr<abc::ManualMapPluginModuleLoader> module_loader_;
};
}
