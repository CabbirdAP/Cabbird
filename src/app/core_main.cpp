#include "cabbird/obfuscated_literal.hpp"
#include "cabbird/pipe_identity.hpp"
#include "cabbird/pipe_server.hpp"
#include "cabbird/unitymem_compat.hpp"
#include "cabbird/json.hpp"
#include "cabbird/core_api.hpp"
#include "cabbird/unity_profile_runtime.hpp"
#include "cabbird/repository_coordinator.hpp"
#include "cabbird/sdk/version.h"
#include "cabbird/service_graph_diagnostics.hpp"
#include "cabbird/platform_host.hpp"
#include "cabbird/plugin_manager.hpp"
#include "cabbird/unity_services.hpp"
#include "cabbird/host_ui_service.hpp"
#include "cabbird/web_server.hpp"
#include "cabbird/websocket_server.hpp"
#include "unity_runtime.hpp"

#include <abc/core_host/core_host.hpp>
#include <abc/path_utf8.hpp>

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

HMODULE g_core_module{};
std::unique_ptr<abc::CoreHostApp> g_core_host = std::make_unique<abc::CoreHostApp>();

struct CabbirdSessionState final {
    bool compatibility_mode{};
    std::shared_ptr<cabbird::UnityProfileRuntime> profile_runtime;
};

constexpr std::wstring_view kJapaneseGameExecutable = L"AzurPromiliaJP.exe";

bool SameFileName(std::wstring_view left, std::wstring_view right) noexcept {
    if (left.size() != right.size()) return false;
    for (std::size_t index = 0; index < left.size(); ++index) {
        if (std::towlower(left[index]) != std::towlower(right[index])) return false;
    }
    return true;
}

bool GameClientRefusesEmbeddedOverlay(HMODULE game_module) noexcept {
    try {
        std::wstring path(MAX_PATH, L'\0');
        for (;;) {
            const DWORD length = GetModuleFileNameW(
                game_module, path.data(), static_cast<DWORD>(path.size()));
            if (length == 0) return false;
            if (static_cast<std::size_t>(length) < path.size()) {
                path.resize(length);
                break;
            }
            if (path.size() >= 32768) return false;
            path.resize((std::min)(path.size() * 2, std::size_t{32768}));
        }
        const auto separator = path.find_last_of(L"\\/");
        const std::wstring_view name = std::wstring_view(path).substr(
            separator == std::wstring_view::npos ? 0 : separator + 1);
        return SameFileName(name, kJapaneseGameExecutable);
    } catch (...) {
        return false;
    }
}

bool WriteDiagnosticsSummary(
    const abc::CoreHostContext& context,
    std::string_view runtime_state) noexcept {
    try {
        const std::filesystem::path state_directory = context.runtime_root / L"state";
        const std::filesystem::path destination = state_directory / L"diagnostics-summary.json";
        const std::filesystem::path temporary = state_directory /
            (L"diagnostics-summary.json.tmp-" + std::to_wstring(GetCurrentProcessId()));

        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) return false;
        const std::string repository = context.repository == nullptr
            ? context.repository_diagnostics
            : cabbird::SerializeRepositoryCoordinatorSnapshotJson(
                  context.repository->Snapshot());
        output << "{\"schemaVersion\":1,\"runtimeVersion\":\""
               << CABBIRD_SDK_VERSION_STRING << "\",\"runtimeState\":\""
               << runtime_state << "\",\"profile\":"
               << context.profile_diagnostics << ",\"repository\":" << repository
               << ",\"plugins\":"
               << context.plugin_stop_diagnostics << "}\n";
        output.flush();
        if (!output) {
            output.close();
            static_cast<void>(DeleteFileW(temporary.c_str()));
            return false;
        }
        output.close();
        if (!output || MoveFileExW(
                temporary.c_str(), destination.c_str(),
                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == FALSE) {
            static_cast<void>(DeleteFileW(temporary.c_str()));
            return false;
        }
        return true;
    } catch (...) {
        return false;
    }
}

void WriteDiagnosticsSummaryOrLog(
    const abc::CoreHostContext& context,
    std::string_view runtime_state,
    cabbird::LogThreadDomain domain = cabbird::LogThreadDomain::Lifecycle) noexcept {
    if (!WriteDiagnosticsSummary(context, runtime_state)) {
        context.Log(cabbird::LogLevel::Warning,
            "diagnostics.summary.write_failed", "diagnostics_summary=unavailable", domain);
    }
}

std::wstring ResolveCabbirdPipeName(const abc::CoreHostContext& context) {
    if (!context.config.pipe_prefix.empty()) {
        return unitymem::BuildPipeName(context.config.pipe_prefix, GetCurrentProcessId());
    }
    std::wstring image_path(32768, L'\0');
    DWORD image_length = static_cast<DWORD>(image_path.size());
    if (QueryFullProcessImageNameW(
            GetCurrentProcess(), 0, image_path.data(), &image_length) != FALSE &&
        image_length < image_path.size()) {
        image_path.resize(image_length);
    } else {
        const DWORD module_length = GetModuleFileNameW(
            nullptr, image_path.data(), static_cast<DWORD>(image_path.size()));
        image_path.resize(module_length < image_path.size() ? module_length : 0);
    }
    return cabbird::BuildDerivedPipeName(image_path, GetCurrentProcessId());
}

std::string BuildCabbirdRuntimeStatus(
    const std::shared_ptr<abc::CoreHostContext>& context,
    const std::weak_ptr<abc::ServiceGraph>& services) {
    const auto graph = services.lock();
    std::string runtime = graph == nullptr
        ? std::string("null")
        : cabbird::SerializeServiceGraphSnapshotJson(graph->Snapshot());
    std::string plugin_diagnostics{"{\"schemaVersion\":1,\"plugins\":[]}"};
    try {
        if (const auto plugins = context->PluginHostSnapshot()) {
            plugin_diagnostics = plugins->DiagnosticsJson();
        }
    } catch (...) {
        plugin_diagnostics = "{\"schemaVersion\":1,\"plugins\":[]}";
    }
    if (runtime.empty() || runtime.back() != '}') return runtime;
    runtime.pop_back();
    const std::string repository = context->repository == nullptr
        ? context->repository_diagnostics
        : cabbird::SerializeRepositoryCoordinatorSnapshotJson(
              context->repository->Snapshot());
    runtime += ",\"repository\":" + repository +
        ",\"unity_dump\":" + [] {
            try {
                const cabbird::HostDumpStats stats = cabbird::SnapshotHostUnityDump();
                return std::string("{\"state\":") + std::to_string(stats.state) +
                    ",\"claimed\":" + (stats.claimed ? "true" : "false") +
                    ",\"classes\":" + std::to_string(stats.classes) +
                    ",\"fields\":" + std::to_string(stats.fields) +
                    ",\"images\":" + std::to_string(stats.images) +
                    ",\"elapsedMs\":" + std::to_string(stats.elapsed_ms) + "}";
            } catch (...) {
                return std::string("null");
            }
        }() +
        ",\"unity_entity_overlay\":" + [] {
            try {
                const cabbird::HostEntityStats stats = cabbird::SnapshotHostEntities();
                return std::string("{\"entities\":") +
                    std::to_string(stats.entities) +
                    ",\"generation\":" + std::to_string(stats.generation) +
                    ",\"classResolved\":" + (stats.class_resolved ? "true" : "false") +
                    ",\"reason\":" + cabbird::json::Quote(
                        stats.unavailable_reason == nullptr
                            ? std::string_view{} : std::string_view{stats.unavailable_reason}) +
                    ",\"cameraAnchorResolved\":" + (stats.camera_anchor_resolved ? "true" : "false") +
                    ",\"cameraMatrixValid\":" + (stats.camera_matrix_valid ? "true" : "false") +
                    ",\"cameraCheckOk\":" + (stats.camera_check_ok ? "true" : "false") +
                    ",\"cameraCheckErrorPixels\":" + std::to_string(stats.camera_check_error_pixels) +
                    ",\"mainCamera\":\"" + [&stats] {
                        char buffer[32]{};
                        std::snprintf(buffer, sizeof(buffer), "0x%llX",
                            static_cast<unsigned long long>(stats.main_camera_object));
                        return std::string(buffer);
                    }() + "\",\"mainCameraNative\":\"" + [&stats] {
                        char buffer[32]{};
                        std::snprintf(buffer, sizeof(buffer), "0x%llX",
                            static_cast<unsigned long long>(stats.main_camera_native));
                        return std::string(buffer);
                    }() + "\",\"cameraReason\":" + cabbird::json::Quote(
                        stats.camera_reason == nullptr
                            ? std::string_view{} : std::string_view{stats.camera_reason}) +
                    ",\"cameraRaw\":" + cabbird::json::Quote(
                        stats.camera_raw == nullptr
                            ? std::string_view{} : std::string_view{stats.camera_raw}) +
                    ",\"cameraCrossCheck\":" + cabbird::json::Quote(
                        stats.camera_cross_check == nullptr
                            ? std::string_view{} : std::string_view{stats.camera_cross_check}) +
                    ",\"projectedEntities\":" + std::to_string(stats.projected_entities) +
                    ",\"fullMaskEntities\":" + std::to_string(stats.full_mask_entities) +
                    ",\"totalEntities\":" + std::to_string(stats.total_entities) +
                    ",\"tickMicros\":" + std::to_string(stats.tick_micros) +
                    ",\"cameraMicros\":" + std::to_string(stats.camera_micros) +
                    ",\"walkMicros\":" + std::to_string(stats.walk_micros) +
                    ",\"labelsResolved\":" + (stats.labels_resolved ? "true" : "false") +
                    ",\"labelReason\":" + cabbird::json::Quote(
                        stats.label_reason == nullptr
                            ? std::string_view{} : std::string_view{stats.label_reason}) +
                    ",\"campStage\":" + cabbird::json::Quote(
                        stats.camp_stage == nullptr
                            ? std::string_view{} : std::string_view{stats.camp_stage}) +
                    ",\"nameProbe\":" + cabbird::json::Quote(
                        stats.name_probe == nullptr
                            ? std::string_view{} : std::string_view{stats.name_probe}) +
                    ",\"positionReads\":" + std::to_string(stats.position_reads) +
                    ",\"positionFailures\":" + std::to_string(stats.position_failures) +
                    ",\"positionMicros\":" + std::to_string(stats.position_micros) +
                    ",\"directPosition\":" + cabbird::json::Quote(
                        stats.direct_position == nullptr
                            ? std::string_view{} : std::string_view{stats.direct_position}) +
                    ",\"directPositionReads\":" + std::to_string(stats.direct_position_reads) +
                    ",\"directPositionFaults\":" + std::to_string(stats.direct_position_faults) +
                    ",\"directPositionMicros\":" + std::to_string(stats.direct_position_micros) +
                    ",\"labelReads\":" + std::to_string(stats.label_reads) +
                    ",\"labelCacheHits\":" + std::to_string(stats.label_cache_hits) +
                    ",\"labelMicros\":" + std::to_string(stats.label_micros) +
                    ",\"positionCacheHits\":" + std::to_string(stats.position_cache_hits) +
                    ",\"positionCacheRejects\":" + std::to_string(stats.position_cache_rejects) +
                    ",\"labelCacheRejects\":" + std::to_string(stats.label_cache_rejects) +
                    ",\"kinds\":" + cabbird::json::Quote(
                        stats.kind_histogram == nullptr
                            ? std::string_view{} : std::string_view{stats.kind_histogram}) +
                    ",\"dataClasses\":" + cabbird::json::Quote(
                        stats.data_class_histogram == nullptr
                            ? std::string_view{} : std::string_view{stats.data_class_histogram}) +
                    ",\"labelStages\":" + cabbird::json::Quote(
                        stats.label_stage_summary == nullptr
                            ? std::string_view{} : std::string_view{stats.label_stage_summary}) +
                    ",\"labelSamples\":" + cabbird::json::Quote(
                        stats.label_samples == nullptr
                            ? std::string_view{} : std::string_view{stats.label_samples}) +
                    ",\"campsKnown\":" + (stats.camps_known ? "true" : "false") +
                    ",\"campMonster\":" + std::to_string(stats.camp_monster) +
                    ",\"campPlayer\":" + std::to_string(stats.camp_player) + "}";
            } catch (...) {
                return std::string("null");
            }
        }() +
        ",\"unity_player\":" + [] {
            try {
                const cabbird::HostUnityPlayerStats stats = cabbird::SnapshotHostUnityPlayer();
                return std::string("{\"live\":") + (stats.live ? "true" : "false") +
                    ",\"entityId\":" + std::to_string(stats.entity_id) +
                    ",\"sampleCount\":" + std::to_string(stats.sample_count) +
                    ",\"sampleTickInterval\":" + std::to_string(stats.sample_tick_interval) +
                    ",\"dataClass\":" + cabbird::json::Quote(stats.data_class) +
                    ",\"identityFromProximity\":" + (stats.identity_from_proximity ? "true" : "false") +
                    ",\"position\":[" + std::to_string(stats.position[0]) + "," +
                    std::to_string(stats.position[1]) + "," +
                    std::to_string(stats.position[2]) + "]" +
                    ",\"distanceToCamera\":" + std::to_string(stats.distance_to_camera) +
                    ",\"reason\":" + cabbird::json::Quote(
                        stats.reason == nullptr ? std::string_view{} : std::string_view{stats.reason}) + "}";
            } catch (...) {
                return std::string("null");
            }
        }() +
        ",\"plugin_diagnostics\":" + plugin_diagnostics + '}';
    return runtime;
}

void RegisterBoundaryNode(
    abc::ServiceGraph& graph,
    std::string id,
    abc::ServiceAffinity affinity,
    std::vector<abc::ServiceDependency> dependencies = {}) {
    abc::ServiceDescriptor descriptor;
    descriptor.id = std::move(id);
    descriptor.lifetime = abc::ServiceLifetime::Provided;
    descriptor.affinity = affinity;
    descriptor.required_dependencies = std::move(dependencies);
    const DWORD registration = graph.Register(std::move(descriptor));
    if (registration != ERROR_SUCCESS) {
        throw std::system_error(
            static_cast<int>(registration), std::system_category(),
            "register production boundary service");
    }
}

abc::CoreHostSpec BuildCabbirdCoreHostSpec(bool compatibility_mode) {
    auto state = std::make_shared<CabbirdSessionState>();
    state->compatibility_mode = compatibility_mode;

    const std::string config_id = CABBIRD_TEXT("cabbird.config");
    const std::string module_memory_id = CABBIRD_TEXT("cabbird.internal.module-memory");
    const std::string pattern_id = CABBIRD_TEXT("cabbird.internal.pattern");
    const std::string unity_profile_id = CABBIRD_TEXT("cabbird.internal.unity-profile");
    const std::string repo_id = CABBIRD_TEXT("cabbird.repository.coordinator");
    const std::string plugin_host_id = CABBIRD_TEXT("cabbird.plugin.host");
    const std::string pipe_id = CABBIRD_TEXT("cabbird.internal.pipe");
    const std::string platform_host_id = CABBIRD_TEXT("cabbird.platform.host");

    abc::CoreHostSpec spec;
    spec.service_names.config = config_id;
    spec.service_names.websocket = CABBIRD_WEBSOCKET_SERVICE_V1_ID;
    spec.service_names.web = cabbird::kWebServerServiceId;
    spec.service_names.repository = repo_id;
    spec.service_names.plugins = plugin_host_id;
    spec.service_names.pipe = pipe_id;

    spec.paths.default_runtime_subdir = CABBIRD_TEXT(L"Cabbird");
    spec.paths.ini_relative_path = CABBIRD_TEXT(L"cabbird.ini");
    spec.paths.crash_dumps_relative_path = L"crashes";
    spec.paths.runtime_log_name = CABBIRD_TEXT(L"cabbird-runtime.log");
    spec.paths.runtime_jsonl_name = CABBIRD_TEXT(L"cabbird-runtime.jsonl");
    spec.paths.platform_log_name = CABBIRD_TEXT(L"cabbird-platform.log");

    spec.separate_logger_service = false;
    spec.prefer_settings_language = false;
    spec.enable_telemetry = true;
    spec.enable_plugin_cache_sweeper = true;
    spec.enable_runtime_health_worker = true;
    spec.allowed_start_flags = CABBIRD_START_FLAG_COMPATIBILITY_MODE;

    spec.plugin_dependencies = {
        {config_id, 1},
        {CABBIRD_WEBSOCKET_SERVICE_V1_ID, 1},
        {unity_profile_id, 1},
        {repo_id, 1},
    };
    spec.pipe_dependencies = {
        {config_id, 1},
        {module_memory_id, 1},
        {pattern_id, 1},
        {unity_profile_id, 1},
    };

    spec.adjust_config = [](abc::CoreHostContext& context) {
        if (context.config.platform_embedded && GameClientRefusesEmbeddedOverlay(context.game_module)) {
            context.config.platform_embedded = false;
            context.Log(cabbird::LogLevel::Warning, "platform.embedded_unsupported",
                "platform_embedded=disabled reason=this game client runs the overlay in its own window");
        }
    };

    spec.on_runtime_started = [](abc::CoreHostContext& context) {
        context.Log(cabbird::LogLevel::Info, "runtime.start",
            "runtime=start version=" CABBIRD_SDK_VERSION_STRING);
    };

    spec.write_diagnostics_summary = [](abc::CoreHostContext& context, std::string_view runtime_state) {
        WriteDiagnosticsSummaryOrLog(context, runtime_state);
    };

    spec.resolve_pipe_name = [](const abc::CoreHostContext& context) {
        return ResolveCabbirdPipeName(context);
    };

    spec.build_runtime_status = BuildCabbirdRuntimeStatus;

    spec.register_services = [state, config_id, module_memory_id, pattern_id, unity_profile_id,
                              repo_id, plugin_host_id, platform_host_id](
                                 abc::ServiceGraph& graph,
                                 std::shared_ptr<abc::CoreHostContext> context) {
        RegisterBoundaryNode(graph, CABBIRD_TEXT("cabbird.runtime.info"), abc::ServiceAffinity::Any);
        RegisterBoundaryNode(graph, module_memory_id, abc::ServiceAffinity::Any);
        RegisterBoundaryNode(graph, pattern_id, abc::ServiceAffinity::Any, {{module_memory_id, 1}});
        RegisterBoundaryNode(graph, CABBIRD_TEXT("cabbird.dispatchers.lifecycle"), abc::ServiceAffinity::Lifecycle);
        RegisterBoundaryNode(graph, CABBIRD_TEXT("cabbird.dispatchers.worker"), abc::ServiceAffinity::Worker);
        RegisterBoundaryNode(graph, CABBIRD_TEXT("cabbird.dispatchers.game"), abc::ServiceAffinity::Game);
        RegisterBoundaryNode(graph, CABBIRD_TEXT("cabbird.dispatchers.render"), abc::ServiceAffinity::Render);
        RegisterBoundaryNode(graph, platform_host_id, abc::ServiceAffinity::Render, {{plugin_host_id, 1}});
        RegisterBoundaryNode(graph, CABBIRD_TEXT("cabbird.platform.input"), abc::ServiceAffinity::Render, {{platform_host_id, 1}});
        RegisterBoundaryNode(graph, CABBIRD_TEXT("cabbird.platform.ui"), abc::ServiceAffinity::Render, {{platform_host_id, 1}});

        const DWORD result = graph.Register({
            .id = unity_profile_id,
            .version = 1,
            .startup = cabbird::ServiceStartup::Blocking,
            .affinity = cabbird::ServiceAffinity::Worker,
            .required_dependencies = {{config_id, 1}, {module_memory_id, 1}, {pattern_id, 1}, {repo_id, 1}},
            .start = [context, state](std::stop_token stop_token) -> DWORD {
                if (stop_token.stop_requested()) return ERROR_CANCELLED;
                auto options = cabbird::app::MakeUnityRuntimeOptions(
                    context->runtime_root, context->game_module, context->config);
                options.hooks = context->hooks;
                auto runtime = std::make_shared<cabbird::UnityProfileRuntime>(std::move(options));
                if (!runtime->Start(stop_token)) {
                    return stop_token.stop_requested() ? ERROR_CANCELLED : ERROR_GEN_FAILURE;
                }
                if (stop_token.stop_requested()) {
                    runtime->Stop();
                    return ERROR_CANCELLED;
                }
                if (const auto adapter = runtime->Adapter()) {
                    adapter->SetGameDispatcherPump([session = context->session]() -> std::size_t {
                        const auto current = session.lock();
                        return current ? current->Dispatchers().PumpGame() : 0;
                    });
                }
                context->profile_diagnostics = runtime->DiagnosticsJson();
                WriteDiagnosticsSummaryOrLog(*context, "running", cabbird::LogThreadDomain::Worker);
                context->Log(cabbird::LogLevel::Info, "profile.ready",
                    "profile=" + context->profile_diagnostics, cabbird::LogThreadDomain::Worker);
                state->profile_runtime = std::move(runtime);
                return ERROR_SUCCESS;
            },
            .stop = [context, state]() {
                if (state->profile_runtime != nullptr) {
                    const auto runtime = state->profile_runtime;
                    const bool stopped = runtime->Stop(std::chrono::seconds(5));
                    context->profile_diagnostics = runtime->DiagnosticsJson();
                    state->profile_runtime.reset();
                    if (!stopped) {
                        context->Log(cabbird::LogLevel::Warning, "profile.stop_deferred",
                            "profile=game_tick_generation_quarantined");
                        throw std::system_error(ERROR_TIMEOUT, std::system_category());
                    }
                }
            },
        });
        if (result != ERROR_SUCCESS) {
            throw std::system_error(
                static_cast<int>(result), std::system_category(),
                "register UNITY profile service");
        }
    };

    spec.create_plugin_manager = [](
        abc::CoreHostContext& context,
        const std::filesystem::path& plugin_directory,
        abc::PluginCallbackBudgets budgets,
        abc::HotkeyDispatcher lifecycle_dispatcher,
        abc::UiResourceWorkerDispatcher worker_dispatcher,
        abc::IpcPost ipc_post,
        abc::PluginHostOptions) -> std::shared_ptr<abc::PluginManager> {
        return std::make_shared<unitymem::PluginManager>(
            context.runtime_root, plugin_directory, context.memory_services, budgets,
            context.logger, std::move(lifecycle_dispatcher), std::move(worker_dispatcher),
            std::move(ipc_post), context.hooks);
    };

    spec.on_plugins_loaded = [state](abc::PluginManager& plugins, abc::CoreHostContext&) {
        auto& product = static_cast<unitymem::PluginManager&>(plugins);
        product.SetCompatibilityMode(state->compatibility_mode);
        const auto profile_adapter = state->profile_runtime ? state->profile_runtime->Adapter() : nullptr;
        if (profile_adapter && profile_adapter->Started()) {
            const auto evidence = state->profile_runtime->Evidence();
            product.SetProfileVariant(abc::PathToUtf8(evidence.unity_profile_path.parent_path().filename()));
        }
    };

    spec.is_platform_quarantined = [](const abc::PluginManager* owner) {
        return unitymem::PlatformHostQuarantined(
            static_cast<const unitymem::PluginManager*>(owner));
    };

    spec.configure_analyzer = [state](abc::AnalyzerOptions& options, abc::CoreHostContext&) {
        options.profile_status = [state] {
            return state->profile_runtime == nullptr
                ? std::string("{\"ok\":true,\"state\":\"no-profile\",\"symbols\":[],\"features\":[]}")
                : state->profile_runtime->DiagnosticsJson();
        };
        options.snapshot_key = "profile";
        options.help_commands = {
            "ping", "help", "status", "plugins", "modules", "sections <module|.>",
            "regions <module|.>", "unity", "profile", "scan <module|.> <section> <pattern>",
            "heap-scan <ascii|utf16> <text> [limit<=4096]",
            "il2cpp-objects <namespace|-> <class> [field|-] [limit<=256]",
            "xrefs <module|.> <target>", "read <address> <size<=1048576>",
            "write <address> <hex bytes>", "patch <address> <hex bytes>",
            "protect <address> <size> <r|rw|x|rx|rwx>", "alloc <size> [protection]",
            "free <address>", "chain <base> [offset ...]",
            "rip <instruction> <disp_offset> <instruction_size>",
            "ptr <address>", "f32 <address> [count]", "f64 <address> [count]", "snapshot [filename]"
        };
        options.profile_unavailable_error =
            "Unity profile snapshot is unavailable: no profile status provider is connected";
        options.profile_failure_error =
            "Unity profile snapshot is unavailable: the profile status provider failed";
        options.commands.push_back({"unity",
            [](const abc::Analyzer& analyzer, std::string_view arguments) {
                if (arguments.empty()) return analyzer.ProfileSnapshot();
                return std::string{CABBIRD_TEXT(
                    "{\"ok\":false,\"error\":\"Use cabbird.il2cpp for Unity reflection queries\"}")};
            }});
        options.commands.push_back({"profile",
            [](const abc::Analyzer& analyzer, std::string_view arguments) {
                return arguments.empty() ? analyzer.ProfileSnapshot()
                    : std::string{"{\"ok\":false,\"error\":\"usage: profile\"}"};
            }});
        options.commands.push_back({"plugins",
            [](const abc::Analyzer& analyzer, std::string_view arguments) {
                return arguments.empty() ? analyzer.PluginSnapshot()
                    : std::string{"{\"ok\":false,\"error\":\"usage: plugins\"}"};
            }});
        options.commands.push_back({"heap-scan",
            [](const abc::Analyzer& analyzer, std::string_view arguments) {
                return analyzer.HeapScan(arguments);
            }});
        options.commands.push_back({"il2cpp-objects",
            [](const abc::Analyzer&, std::string_view arguments) {
                const auto shift = [](std::string_view value) {
                    const auto first = value.find_first_not_of(" \t\r\n");
                    if (first == std::string_view::npos)
                        return std::pair<std::string_view, std::string_view>{};
                    value.remove_prefix(first);
                    value = value.substr(0, value.find_last_not_of(" \t\r\n") + 1);
                    const auto split = value.find_first_of(" \t");
                    if (split == std::string_view::npos)
                        return std::pair{value, std::string_view{}};
                    auto remaining = value.substr(split + 1);
                    const auto next = remaining.find_first_not_of(" \t\r\n");
                    remaining = next == std::string_view::npos ? std::string_view{} : remaining.substr(next);
                    return std::pair{value.substr(0, split), remaining};
                };
                const auto [namespaze, after_namespace] = shift(arguments);
                const auto [class_name, after_class] = shift(after_namespace);
                const auto [field_name, limit_text] = shift(after_class);
                const std::string owned(limit_text);
                char* parsed_end{};
                const auto limit = limit_text.empty() ? 32ULL : _strtoui64(owned.c_str(), &parsed_end, 0);
                if (namespaze.empty() || class_name.empty() ||
                    (!limit_text.empty() && (parsed_end == owned.c_str() || *parsed_end != '\0'))) {
                    return std::string{
                        "{\"ok\":false,\"error\":\"usage: il2cpp-objects <namespace> <class> [field] [limit<=256]\"}"};
                }
                return cabbird::RequestUnityIl2CppObjectScan(
                    namespaze == "-" ? std::string_view{} : namespaze, class_name,
                    field_name == "-" ? std::string_view{} : field_name,
                    static_cast<std::size_t>(limit));
            }});
    };

    spec.run_platform = [state](
        abc::CoreHostContext& context,
        abc::PlatformDiagnostics base_diagnostics,
        std::shared_ptr<abc::PluginManager> base_plugins,
        std::stop_token stop_token) -> DWORD {
        auto plugins = std::static_pointer_cast<unitymem::PluginManager>(std::move(base_plugins));
        unitymem::PlatformDiagnostics diagnostics;
        static_cast<abc::PlatformDiagnostics&>(diagnostics) = std::move(base_diagnostics);
        cabbird::app::BindUnityDiagnostics(
            diagnostics, state->profile_runtime, context.config.game_id);
        const auto adapter = state->profile_runtime == nullptr
            ? nullptr : state->profile_runtime->Adapter();
        if (context.config.platform_embedded) {
            unitymem::RunEmbeddedPlatform(
                context.runtime_root, context.config, stop_token, context.memory_services,
                adapter, std::move(diagnostics), plugins);
        } else {
            unitymem::RunPlatform(
                context.runtime_root, context.config, stop_token, context.memory_services,
                adapter, std::move(diagnostics), plugins);
        }
        return unitymem::PlatformHostQuarantined(plugins.get()) ? ERROR_TIMEOUT : ERROR_SUCCESS;
    };

    return spec;
}

}  // namespace

extern "C" __declspec(dllexport) DWORD WINAPI CabbirdStart(
    const CabbirdStartInfo* start_info) {
    if (start_info == nullptr) return ERROR_INVALID_PARAMETER;
    if (g_core_host == nullptr) return ERROR_INVALID_STATE;

    abc::CoreStartRequest request;
    request.bootstrap_abi_version = start_info->bootstrap_abi_version;
    request.bootstrap_type = start_info->bootstrap_type;
    request.flags = start_info->flags;
    request.core_module = g_core_module;
    request.bootstrap_module = start_info->bootstrap_module;
    request.game_module = start_info->game_module;
    request.runtime_root = start_info->runtime_root;
    request.log_directory = start_info->log_directory;
    request.external_stop_event = start_info->external_stop_event;

    const DWORD validation = abc::ValidateCoreStartRequest(
        request, CABBIRD_START_INFO_V1_SIZE, start_info->struct_size,
        CABBIRD_BOOTSTRAP_ABI_VERSION, CABBIRD_BOOTSTRAP_TYPE_EXTERNAL,
        CABBIRD_START_FLAG_COMPATIBILITY_MODE);
    if (validation != ERROR_SUCCESS) return validation;

    const bool compatibility_mode =
        (start_info->flags & CABBIRD_START_FLAG_COMPATIBILITY_MODE) != 0;
    return g_core_host->Start(request, BuildCabbirdCoreHostSpec(compatibility_mode));
}

extern "C" __declspec(dllexport) DWORD WINAPI CabbirdRequestStop() {
    if (g_core_host == nullptr) return ERROR_INVALID_STATE;
    return g_core_host->RequestStop();
}

extern "C" __declspec(dllexport) DWORD WINAPI CabbirdGetState(
    CabbirdRuntimeStateInfo* state_info) {
    if (state_info == nullptr) return ERROR_INVALID_PARAMETER;
    if (state_info->struct_size < CABBIRD_RUNTIME_STATE_INFO_V1_SIZE) {
        return ERROR_INSUFFICIENT_BUFFER;
    }
    if (state_info->state_info_version != CABBIRD_RUNTIME_STATE_INFO_VERSION) {
        return ERROR_REVISION_MISMATCH;
    }
    if (g_core_host == nullptr) return ERROR_INVALID_STATE;
    const auto snapshot = g_core_host->Snapshot();
    state_info->state = snapshot.state;
    state_info->last_error = snapshot.last_error;
    state_info->session_generation = snapshot.generation;
    return ERROR_SUCCESS;
}

extern "C" __declspec(dllexport) DWORD WINAPI CabbirdWaitForStop(DWORD timeout_ms) {
    if (g_core_host == nullptr) return ERROR_INVALID_STATE;
    return g_core_host->WaitForStop(timeout_ms);
}

BOOL WINAPI DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_core_module = module;
        DisableThreadLibraryCalls(module);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_core_module = nullptr;
        static_cast<void>(g_core_host.release());
    }
    return TRUE;
}
