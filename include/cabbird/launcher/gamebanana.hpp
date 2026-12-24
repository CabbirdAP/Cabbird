#pragma once

#include "cabbird/launcher/mod_usage.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <vector>

namespace cabbird::launcher {

struct OnlineMod final {
    std::uint64_t id{};
    std::string name, author, page_url, version, category;
    bool obsolete{};
    ModUsage usage;
};

struct OnlineCatalog final {
    std::vector<OnlineMod> mods;
    std::string error;
    [[nodiscard]] bool Ok() const noexcept { return error.empty(); }
};

struct OnlineFile final {
    std::uint64_t id{};
    std::string name, description, url;
    std::uint64_t size{};
    bool downloadable{};
    ModUsage usage;
};

struct OnlineDetail final {
    OnlineMod mod;
    std::string description;
    std::vector<OnlineFile> files;
    std::vector<std::string> requirements;
    std::string error;
    [[nodiscard]] bool Ok() const noexcept { return error.empty(); }
};

struct OnlineDownloadResult final {
    std::filesystem::path path;
    std::string error;
    [[nodiscard]] bool Ok() const noexcept { return error.empty(); }
};

using GameBananaTextFetch = std::function<std::string(const std::string&, std::stop_token)>;
using GameBananaFileDownload = std::function<bool(const std::string&, const std::filesystem::path&, std::stop_token)>;

[[nodiscard]] OnlineCatalog FetchGameBananaCatalog(const GameBananaTextFetch& fetch,
    std::stop_token stop = {}, const std::filesystem::path& usage_registry = {});
[[nodiscard]] OnlineDetail FetchGameBananaDetail(std::uint64_t id,
    const GameBananaTextFetch& fetch, std::stop_token stop = {},
    const std::filesystem::path& usage_registry = {});
[[nodiscard]] OnlineDownloadResult DownloadGameBananaFile(const std::filesystem::path& payload_root,
    const OnlineFile& file, const GameBananaFileDownload& download, std::stop_token stop = {});

} // namespace cabbird::launcher
