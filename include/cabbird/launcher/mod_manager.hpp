#pragma once

#include <Windows.h>
#include <filesystem>
#include <string>
#include <stop_token>
#include <vector>
#include "cabbird/launcher/manual_map.hpp"
#include "cabbird/launcher/mod_usage.hpp"

namespace cabbird::launcher {

struct ModManagerResult final {
    DWORD process_id{};
    std::string error;
    [[nodiscard]] bool Ok() const noexcept { return error.empty(); }
};

struct ModEntry final {
    std::string name;
    std::filesystem::path path;
    std::string type;
    bool enabled{};
    ModUsage usage;
};

struct ModImportSource final {
    std::uint64_t mod_id{}, file_id{};
    std::string page_url;
    ModUsage usage;
    std::string name, file_name;
};

struct ModEngine final {
    std::string id, name;
    bool available{};
};

struct ModCatalog final {
    std::vector<ModEntry> mods;
    std::filesystem::path repository;
    std::string error;
    bool has_snapshot{};
    std::string reload_message;
    bool restart_required{};
    std::vector<ModEngine> engines;
    std::string selected_engine;
    bool show_engine_warnings{true};
    [[nodiscard]] bool Ok() const noexcept { return error.empty(); }
};

[[nodiscard]] std::filesystem::path ModManagerDirectory(const std::filesystem::path& payload_root);
[[nodiscard]] ModManagerResult OpenModManager(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, std::stop_token stop = {});
[[nodiscard]] ModManagerResult LaunchModGame(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, std::stop_token stop = {});
[[nodiscard]] ManualMapLaunchResult LaunchModGameAndAttach(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, const ManualMapOptions& runtime,
    std::stop_token stop = {});
[[nodiscard]] ModCatalog ReadModCatalog(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, std::stop_token stop = {});
[[nodiscard]] ModCatalog ToggleMod(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, const std::filesystem::path& mod_path,
    bool enabled, std::stop_token stop = {}, bool reload = false);
[[nodiscard]] ModCatalog ImportMods(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, const std::vector<std::filesystem::path>& paths,
    std::stop_token stop = {}, bool reload = false, const std::vector<std::string>& requirements = {},
    const ModImportSource* source = nullptr);
[[nodiscard]] ModCatalog DeployMods(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, std::stop_token stop = {}, bool reload = false);
[[nodiscard]] ModCatalog ReloadMods(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, std::stop_token stop = {});
[[nodiscard]] ModCatalog SelectModEngine(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, const std::string& engine,
    std::stop_token stop = {});
[[nodiscard]] ModCatalog SetModEngineWarnings(const std::filesystem::path& payload_root,
    const std::filesystem::path& game_directory, bool show_warnings,
    std::stop_token stop = {});

} // namespace cabbird::launcher
