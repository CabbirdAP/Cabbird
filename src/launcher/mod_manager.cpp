#include "cabbird/launcher/mod_manager.hpp"

#include <shellapi.h>
#include <nlohmann/json.hpp>
#include "cabbird/launcher/mod_usage_json.hpp"
#include <algorithm>
#include <cwchar>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace cabbird::launcher {
namespace {

struct CloseHandleDeleter {
    void operator()(void* handle) const noexcept { CloseHandle(handle); }
};
using Handle = std::unique_ptr<void, CloseHandleDeleter>;

std::wstring Quote(const std::filesystem::path& path) {
    std::wstring result = L"\"";
    std::size_t slashes = 0;
    for (const wchar_t ch : path.native()) {
        if (ch == L'\\') { ++slashes; continue; }
        result.append(slashes * (ch == L'\"' ? 2 : 1), L'\\');
        slashes = 0;
        if (ch == L'\"') result += L'\\';
        result += ch;
    }
    result.append(slashes * 2, L'\\');
    return result + L'\"';
}

std::vector<wchar_t> WorkerEnvironment() {
    std::vector<std::wstring> entries;
    const auto environment = GetEnvironmentStringsW();
    if (environment == nullptr) throw std::runtime_error("Cannot read the process environment");
    for (auto entry = environment; *entry; entry += std::wcslen(entry) + 1) {
        if (_wcsnicmp(entry, L"ELECTRON_RUN_AS_NODE=", 21) != 0) entries.emplace_back(entry);
    }
    FreeEnvironmentStringsW(environment);
    entries.emplace_back(L"ELECTRON_RUN_AS_NODE=1");
    std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) {
        return _wcsicmp(left.c_str(), right.c_str()) < 0;
    });
    std::vector<wchar_t> block;
    for (const auto& entry : entries) {
        block.insert(block.end(), entry.begin(), entry.end());
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}

struct TemporaryResult final {
    std::filesystem::path path;
    ~TemporaryResult() {
        std::error_code error;
        std::filesystem::remove(path, error);
    }
};

class ModWorker final {
public:
    ModWorker(const std::filesystem::path& payload_root,
        const std::filesystem::path& game_directory, const wchar_t* action,
        const nlohmann::json& request = {})
        : directory_(ModManagerDirectory(payload_root)), executable_(directory_ / L"AzurModManager.exe") {
        const auto bridge = directory_ / L"cabbird-bridge.cjs";
        if (!std::filesystem::is_regular_file(bridge)) throw std::runtime_error("Missing cabbird-bridge.cjs");
        wchar_t temporary_directory[MAX_PATH + 1]{};
        if (GetTempPathW(MAX_PATH + 1, temporary_directory) == 0) throw std::runtime_error("Cannot locate the temporary directory");
        wchar_t temporary_file[MAX_PATH + 1]{};
        if (GetTempFileNameW(temporary_directory, L"amm", 0, temporary_file) == 0) throw std::runtime_error("Cannot create the launch result file");
        result_.path = temporary_file;
        cancel_.path = result_.path.native() + L".cancel";
        request_.path = result_.path.native() + L".request";
        command_ = Quote(executable_) + L" " + Quote(bridge) + L" " + action + L" " +
            Quote(game_directory) + L" " + Quote(result_.path) + L" " + Quote(cancel_.path);
        if (!request.is_null()) {
            std::ofstream output(request_.path, std::ios::binary);
            output << request.dump();
            output.close();
            if (!output) throw std::runtime_error("Cannot write the MOD request file");
            command_ += L" " + Quote(request_.path);
        }
        environment_ = WorkerEnvironment();
    }

    bool Start(PROCESS_INFORMATION& process) {
        STARTUPINFOW startup{sizeof(startup)};
        return CreateProcessW(executable_.c_str(), command_.data(), nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, environment_.data(), directory_.c_str(),
            &startup, &process) != FALSE;
    }

    void Cancel() const { std::ofstream(cancel_.path).put('1'); }

    ModManagerResult Wait(HANDLE process, std::stop_token stop, nlohmann::json* response = nullptr) const {
        bool cancellation_sent = false;
        for (;;) {
            const DWORD waited = WaitForSingleObject(process, 100);
            if (waited == WAIT_OBJECT_0) break;
            if (waited != WAIT_TIMEOUT) return {0, "Cannot wait for AzurModManager"};
            if (stop.stop_requested() && !cancellation_sent) {
                Cancel();
                cancellation_sent = true;
            }
        }
        if (stop.stop_requested()) return {0, "MOD operation cancelled"};
        DWORD exit_code{};
        if (!GetExitCodeProcess(process, &exit_code)) return {0, "Cannot read AzurModManager exit status"};
        std::ifstream input(result_.path, std::ios::binary);
        const auto result = nlohmann::json::parse(input, nullptr, false);
        if (result.is_discarded() || !result.is_object()) return {0, "AzurModManager did not return a valid result"};
        if (response != nullptr) *response = result;
        if (exit_code != 0 || !result.value("ok", false)) return {0, result.value("error", std::string("MOD launch failed"))};
        return {result.value("pid", DWORD{}), {}};
    }

private:
    std::filesystem::path directory_, executable_;
    TemporaryResult result_, cancel_, request_;
    std::wstring command_;
    std::vector<wchar_t> environment_;
};

void ModLaunchLog(const std::filesystem::path& payload_root, const std::string& message) {
    const auto directory = payload_root / L"Cabbird" / L"logs";
    std::filesystem::create_directories(directory);
    SYSTEMTIME time{};
    GetLocalTime(&time);
    std::ofstream output(directory / L"launcher-mods.log", std::ios::app);
    output << time.wYear << '-' << time.wMonth << '-' << time.wDay << ' '
        << time.wHour << ':' << time.wMinute << ':' << time.wSecond << ' ' << message << '\n';
}

ModManagerResult RunModWorker(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, const wchar_t* action, std::stop_token stop,
    const nlohmann::json& request = {}, nlohmann::json* response = nullptr) {
    ModWorker worker(payload_root, game_directory, action, request);
    PROCESS_INFORMATION process{};
    if (!worker.Start(process)) return {0, "Cannot start AzurModManager (Windows error " + std::to_string(GetLastError()) + ")"};
    const Handle child(process.hProcess), thread(process.hThread);
    return worker.Wait(child.get(), stop, response);
}

std::string PathUtf8(const std::filesystem::path& path) {
    const auto value = path.u8string();
    return {reinterpret_cast<const char*>(value.data()), value.size()};
}

ModCatalog RunCatalogWorker(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, const wchar_t* action, std::stop_token stop,
    const nlohmann::json& request = {}) {
    nlohmann::json response;
    const auto result = RunModWorker(payload_root, game_directory, action, stop, request, &response);
    ModCatalog catalog;
    catalog.repository = ModManagerDirectory(payload_root) / L"mods";
    catalog.error = result.error;
    if (response.is_object()) {
        catalog.selected_engine = response.value("selectedEngine", std::string{});
        catalog.show_engine_warnings = response.value("showWarnings", true);
        if (response.contains("engines") && response["engines"].is_array()) {
            for (const auto& engine : response["engines"]) {
                catalog.engines.push_back({engine.value("id", std::string{}),
                    engine.value("name", std::string{}), engine.value("available", false)});
            }
        }
    }
    if (response.is_object() && response.contains("reloadStatus") && response["reloadStatus"].is_object()) {
        const auto& reload = response["reloadStatus"];
        catalog.reload_message = reload.value("detail", std::string{});
        catalog.restart_required = reload.value("restartRequired", false);
    }
    if (response.is_object() && response.contains("mods") && response["mods"].is_array()) {
        catalog.has_snapshot = true;
        for (const auto& entry : response["mods"]) {
            catalog.mods.push_back({entry.value("name", std::string{}),
                std::filesystem::u8path(entry.value("path", std::string{})),
                entry.value("type", std::string{}), entry.value("enabled", true),
                ReadModUsage(entry.value("usage", nlohmann::json::object()))});
        }
    }
    return catalog;
}

} // namespace

std::filesystem::path ModManagerDirectory(const std::filesystem::path& payload_root) {
    return payload_root / L"tools" / L"AzurModManager";
}

ModManagerResult OpenModManager(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, std::stop_token stop) {
    if (!game_directory.empty()) {
        const auto configured = RunModWorker(payload_root, game_directory, L"configure", stop);
        if (!configured.Ok()) return configured;
    }
    if (stop.stop_requested()) return {0, "MOD operation cancelled"};
    const auto directory = ModManagerDirectory(payload_root);
    const auto executable = directory / L"AzurModManager.exe";
    const auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open",
        executable.c_str(), nullptr, directory.c_str(), SW_SHOWNORMAL));
    if (result <= 32) return {0, "Cannot open AzurModManager (Windows error " + std::to_string(result) + ")"};
    return {};
}

ModManagerResult LaunchModGame(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, std::stop_token stop) {
    const auto result = RunModWorker(payload_root, game_directory, L"launch", stop);
    if (result.Ok() && result.process_id == 0) return {0, "AzurModManager returned no game process"};
    return result;
}

ManualMapLaunchResult LaunchModGameAndAttach(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, const ManualMapOptions& runtime,
    std::stop_token stop) {
    ModLaunchLog(payload_root, "combined launch requested");
    std::vector<std::filesystem::path> dependencies;
    const auto resolved = ResolveRuntimeCoreDependencies(runtime.core_path, dependencies);
    if (!resolved.Ok()) {
        ModLaunchLog(payload_root, "Core dependency preparation failed: " + resolved.message);
        return {resolved, 0};
    }
    std::vector<std::string> preload_paths;
    for (const auto& dependency : dependencies) {
        preload_paths.push_back(PathUtf8(dependency));
        ModLaunchLog(payload_root, "Core dependency before game resume: " + PathUtf8(dependency));
    }
    ModWorker worker(payload_root, game_directory, L"launch", {{"dependencies", preload_paths}});
    Handle retained_worker;
    ManualMapLaunchOptions options;
    options.launcher_path = ModManagerDirectory(payload_root) / L"AzurModManager.exe";
    options.working_directory = ModManagerDirectory(payload_root);
    options.target_directory = game_directory;
    options.manual_map = runtime;
    // The selected directory can contain a regional executable name.
    for (const auto name : {L"AzurPromilia.exe", L"AzurPromiliaJP.exe", L"AzurPromiliaTC.exe",
            L"AzurPromilia_TC.exe", L"AzurPromiliaGlobal.exe"}) {
        if (std::filesystem::is_regular_file(game_directory / name)) {
            options.target_executable_name = name;
            break;
        }
    }
    options.start_process = [&](PROCESS_INFORMATION& process) {
        if (!worker.Start(process)) return false;
        HANDLE retained{};
        if (!DuplicateHandle(GetCurrentProcess(), process.hProcess, GetCurrentProcess(),
                &retained, SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, 0)) {
            worker.Cancel();
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            process = {};
            return false;
        }
        retained_worker.reset(retained);
        return true;
    };
    options.capture_abort = [&] {
        if (!retained_worker || WaitForSingleObject(retained_worker.get(), 0) != WAIT_OBJECT_0) return std::string{};
        const auto result = worker.Wait(retained_worker.get(), stop);
        if (result.Ok()) return std::string{};
        ModLaunchLog(payload_root, "MOD worker failed before capture: " + result.error);
        return result.error.empty() ? "MOD worker failed before target capture" : result.error;
    };
    options.before_mapping = [&](DWORD captured_pid, std::stop_token token) {
        ModLaunchLog(payload_root, "captured game PID=" + std::to_string(captured_pid));
        nlohmann::json response;
        const auto prepared = worker.Wait(retained_worker.get(), token, &response);
        if (response.contains("log") && response["log"].is_array()) {
            for (const auto& line : response["log"]) {
                if (line.is_string()) ModLaunchLog(payload_root, line.get<std::string>());
            }
        }
        if (!prepared.Ok() || prepared.process_id != captured_pid) {
            const auto error = prepared.Ok() ? "The MOD loader returned a different game process" : prepared.error;
            ModLaunchLog(payload_root, "MOD preparation failed: " + error);
            return ManualMapResult{ManualMapError::ProcessLaunchFailure, ERROR_PROCESS_ABORTED,
                ERROR_SUCCESS, 0, error};
        }
        ModLaunchLog(payload_root, "MOD loader ready; attaching Cabbird using captured process handle");
        return ManualMapResult{};
    };
    std::stop_callback cancel(stop, [&] { worker.Cancel(); });
    auto result = LaunchAndManualMapRuntimeCore(options, stop);
    if (retained_worker && WaitForSingleObject(retained_worker.get(), 0) != WAIT_OBJECT_0) {
        worker.Cancel();
        static_cast<void>(worker.Wait(retained_worker.get(), stop));
    }
    ModLaunchLog(payload_root, "Core attachment PID=" + std::to_string(result.process_id) +
        " result=" + std::to_string(static_cast<unsigned>(result.mapping.error)) +
        " win32=" + std::to_string(result.mapping.win32_error) + " " + result.mapping.message);
    return result;
}

ModCatalog ReadModCatalog(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, std::stop_token stop) {
    return RunCatalogWorker(payload_root, game_directory, L"scan", stop);
}

ModCatalog ToggleMod(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, const std::filesystem::path& mod_path,
    bool enabled, std::stop_token stop, bool reload) {
    return RunCatalogWorker(payload_root, game_directory, L"toggle", stop,
        {{"path", PathUtf8(mod_path)}, {"enabled", enabled}, {"reload", reload}});
}

ModCatalog ImportMods(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, const std::vector<std::filesystem::path>& paths,
    std::stop_token stop, bool reload, const std::vector<std::string>& requirements,
    const ModImportSource* source) {
    std::vector<std::string> input;
    for (const auto& path : paths) input.push_back(PathUtf8(path));
    nlohmann::json request{{"paths", input}, {"reload", reload}, {"requirements", requirements}};
    if (source != nullptr) {
        request["source"] = {{"modId", source->mod_id}, {"fileId", source->file_id},
            {"pageUrl", source->page_url}, {"usage", WriteModUsage(source->usage)},
            {"name", source->name}, {"fileName", source->file_name}};
    }
    return RunCatalogWorker(payload_root, game_directory, L"import", stop, request);
}

ModCatalog DeployMods(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, std::stop_token stop, bool reload) {
    return RunCatalogWorker(payload_root, game_directory, L"deploy", stop, {{"reload", reload}});
}

ModCatalog ReloadMods(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, std::stop_token stop) {
    return RunCatalogWorker(payload_root, game_directory, L"reload", stop);
}

ModCatalog SelectModEngine(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, const std::string& engine,
    std::stop_token stop) {
    return RunCatalogWorker(payload_root, game_directory, L"select-engine", stop, {{"engineId", engine}});
}

ModCatalog SetModEngineWarnings(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, bool show_warnings,
    std::stop_token stop) {
    return RunCatalogWorker(payload_root, game_directory, L"set-warnings", stop,
        {{"showWarnings", show_warnings}});
}

} // namespace cabbird::launcher
