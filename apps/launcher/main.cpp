// CabbirdLauncher — desktop launcher powered by abc_launcher_ui.

#include "cabbird/i18n.hpp"
#include "cabbird/launcher/configuration.hpp"
#include "cabbird/launcher/manual_map.hpp"
#include "cabbird/launcher/release_update.hpp"
#include "cabbird/obfuscated_literal.hpp"

#include <abc/launcher_ui/launcher_app.hpp>

#include <Windows.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using cabbird::launcher::AzurPromiliaClient;
using cabbird::launcher::LauncherClientConfiguration;
using cabbird::launcher::LauncherConfiguration;

std::string ClientKey(AzurPromiliaClient client) {
    switch (client) {
    case AzurPromiliaClient::Global: return "global";
    case AzurPromiliaClient::Japan: return "japan";
    default: return "cn";
    }
}

AzurPromiliaClient ParseClientKey(std::string_view key) noexcept {
    if (key == "global") return AzurPromiliaClient::Global;
    if (key == "japan") return AzurPromiliaClient::Japan;
    return AzurPromiliaClient::MainlandChina;
}

abc::launcher_ui::LauncherClientPaths ToAbcPaths(const LauncherClientConfiguration& src) {
    return {src.game_directory, src.launcher_executable, src.launcher_executable_approved};
}

LauncherClientConfiguration FromAbcPaths(const abc::launcher_ui::LauncherClientPaths& src) {
    return {src.game_directory, src.launcher_executable, src.launcher_executable_approved};
}

abc::launcher_ui::LauncherConfigLoadResult LoadCabbirdConfig(
    const std::filesystem::path& payload_root) {
    const auto path = cabbird::launcher::LauncherConfigurationPath(payload_root);
    const auto loaded = cabbird::launcher::LoadLauncherConfiguration(path);
    const auto& src = loaded.configuration;

    abc::launcher_ui::LauncherConfigLoadResult out;
    out.loaded = loaded.loaded;
    out.win32_error = loaded.win32_error;
    out.message = loaded.message;
    out.config.selected_client = ClientKey(src.selected_client);
    out.config.skip_official_launcher = src.skip_official_launcher;
    out.config.close_after_attach = src.close_after_attach;
    out.config.compatibility_mode = src.compatibility_mode;
    out.config.theme = src.theme;
    out.config.language = src.language;
    out.config.artwork = {src.artwork.background, src.artwork.background_mode, src.artwork.surface_opacity};
    out.config.custom_colors = src.custom_colors;
    out.config.frame_rate_limit = src.frame_rate_limit;
    out.config.update = {src.update.auto_check, src.update.endpoint, src.update.skipped_version};
    out.config.clients["cn"] = ToAbcPaths(src.mainland_china);
    out.config.clients["global"] = ToAbcPaths(src.global);
    out.config.clients["japan"] = ToAbcPaths(src.japan);
    return out;
}

abc::launcher_ui::LauncherConfigSaveResult SaveCabbirdConfig(
    const std::filesystem::path& payload_root,
    const abc::launcher_ui::LauncherConfig& src) {
    LauncherConfiguration dst;
    dst.selected_client = ParseClientKey(src.selected_client);
    dst.skip_official_launcher = src.skip_official_launcher;
    dst.close_after_attach = src.close_after_attach;
    dst.compatibility_mode = src.compatibility_mode;
    dst.theme = src.theme;
    dst.language = src.language;
    dst.artwork = {src.artwork.background, src.artwork.background_mode, src.artwork.surface_opacity};
    dst.custom_colors = src.custom_colors;
    dst.frame_rate_limit = src.frame_rate_limit;
    dst.update = {src.update.auto_check, src.update.endpoint, src.update.skipped_version};
    if (const auto* cn = src.FindClient("cn")) dst.mainland_china = FromAbcPaths(*cn);
    if (const auto* gl = src.FindClient("global")) dst.global = FromAbcPaths(*gl);
    if (const auto* jp = src.FindClient("japan")) dst.japan = FromAbcPaths(*jp);

    const auto path = cabbird::launcher::LauncherConfigurationPath(payload_root);
    const auto saved = cabbird::launcher::SaveLauncherConfiguration(path, dst);
    return {saved.win32_error, saved.message};
}

std::filesystem::path ExecutableDirectory() {
    std::wstring buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) return std::filesystem::current_path();
    buffer.resize(length);
    return std::filesystem::path(buffer).parent_path();
}

abc::launcher_ui::LauncherClientSpec MakeClientSpec(
    AzurPromiliaClient client, std::string key, std::string label,
    bool require_approval, const std::filesystem::path& payload_root) {
    abc::launcher_ui::LauncherClientSpec spec;
    spec.key = std::move(key);
    spec.label = std::move(label);
    spec.game_executable = std::wstring(cabbird::launcher::GameExecutableName(client));
    spec.launcher_executable = std::wstring(cabbird::launcher::LauncherExecutableName(client));
    spec.direct_launch_arguments = L"-start=azurpromilia_launcher";
    spec.require_launcher_approval = require_approval;
    spec.discover_paths = [client, payload_root](const abc::launcher_ui::LauncherClientPaths& preferred) {
        cabbird::launcher::LauncherDiscoveryOptions options;
        options.client = client;
        options.payload_root = payload_root;
        options.allow_unpaired_game_discovery = true;
        const auto game_procs = cabbird::launcher::EnumerateAttachableProcesses(
            cabbird::launcher::GameExecutableName(client));
        for (const auto& p : game_procs) {
            if (!p.executable_path.empty()) options.running_game_executables.push_back(p.executable_path);
        }
        const auto launcher_procs = cabbird::launcher::EnumerateAttachableProcesses(
            cabbird::launcher::LauncherExecutableName(client));
        for (const auto& p : launcher_procs) {
            if (!p.executable_path.empty()) options.running_launcher_executables.push_back(p.executable_path);
        }
        const auto discovered = cabbird::launcher::DiscoverLauncherConfiguration(
            FromAbcPaths(preferred), options);
        return ToAbcPaths(discovered);
    };
    return spec;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR command_line, int) {
    const auto payload_root = ExecutableDirectory();

    abc::launcher_ui::LauncherAppSpec spec;
    spec.window_title = CABBIRD_TEXT(L"CabbirdLauncher");
    spec.runtime_directory_name = CABBIRD_TEXT(L"Cabbird");
    spec.ini_relative_path = CABBIRD_TEXT(L"cabbird.ini");
    spec.default_theme = "naiwa";
    spec.default_close_after_attach = true;
    spec.default_skip_official_launcher = true;
    spec.default_frame_rate = 120;
    spec.frame_rate_presets = {15, 30, 60, 120, 240};
    spec.repository_url = CABBIRD_TEXT("https://github.com/CabbirdAP/Cabbird");
    spec.discord_url = "https://discord.gg/tfeh8QQ9Vy";
    spec.require_administrator = true;
    spec.show_official_launcher_path = true;
    spec.show_inject_running_button = false;
    spec.show_open_official_launcher_button = false;
    spec.show_skip_official_launcher_toggle = true;
    spec.show_close_after_attach_toggle = true;
    spec.show_compatibility_mode_toggle = true;
    spec.direct_launch_wait_and_attach = true;
    spec.enable_release_updates = true;
    spec.enable_telemetry = true;
    spec.load_config = &LoadCabbirdConfig;
    spec.save_config = &SaveCabbirdConfig;
    spec.extract_update_links = [](
        const std::string& release_json,
        const cabbird::Translator& translator) -> std::vector<abc::launcher_ui::LauncherExternalLink> {
        std::vector<abc::launcher_ui::LauncherExternalLink> links;
        const auto parsed = cabbird::launcher::ParseLatestRelease(release_json);
        if (!parsed) return links;
        if (!parsed->quark_url.empty()) {
            links.push_back({
                std::string(translator.Text(cabbird::MessageId::LauncherUpdateQuark)),
                parsed->quark_url});
        }
        if (!parsed->baidu_url.empty()) {
            links.push_back({
                std::string(translator.Text(cabbird::MessageId::LauncherUpdateBaidu)),
                parsed->baidu_url});
        }
        return links;
    };

    spec.clients.push_back(MakeClientSpec(AzurPromiliaClient::MainlandChina, "cn", "CN", false, payload_root));
    spec.clients.push_back(MakeClientSpec(AzurPromiliaClient::Japan, "japan", "JP", true, payload_root));
    spec.clients.push_back(MakeClientSpec(AzurPromiliaClient::Global, "global", "Global", false, payload_root));

    return abc::launcher_ui::RunLauncherApp(instance, command_line, std::move(spec));
}
