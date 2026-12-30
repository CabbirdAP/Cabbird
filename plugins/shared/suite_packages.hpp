#pragma once

#include "cabbird/sdk/cpp.hpp"
#include <filesystem>
#include <initializer_list>
#include <string>

namespace cabbird::plugins {

// Older hosts expose no list of enabled plugins. Check public package
// entries only; a directory containing just saved settings is harmless.
inline CabbirdStatusV1 CheckSuitePackages(const CabbirdCoreServiceV1* core,
                                          std::initializer_list<const char*> originals,
                                          std::filesystem::path& package) {
    using namespace cabbird::sdk;
    if (!core || !core->plugin_directory) return {CABBIRD_STATUS_V1_UNAVAILABLE, 0, {}};
    std::size_t size{};
    auto status = core->plugin_directory(core->user, nullptr, &size);
    if (!Succeeded(status) && status.code != CABBIRD_STATUS_V1_BUFFER_TOO_SMALL) return status;
    std::string directory(size, '\0');
    status = core->plugin_directory(core->user, directory.data(), &size);
    if (!Succeeded(status)) return status;
    while (!directory.empty() && !directory.back()) directory.pop_back();
    if (directory.empty()) return {CABBIRD_STATUS_V1_UNAVAILABLE, 0, {}};
    package = std::filesystem::path(std::u8string_view(
        reinterpret_cast<const char8_t*>(directory.data()), directory.size()));
    if (!package.has_filename()) package = package.parent_path();
    for (const char* name : originals) {
        const auto path = package.parent_path() / name;
        std::error_code ec;
        if (std::filesystem::is_regular_file(path / "manifest.json", ec) &&
            std::filesystem::is_regular_file(path / "plugin.dll", ec))
            return {CABBIRD_STATUS_V1_CONFLICT, 0, StringView(name)};
    }
    return Ok();
}

} // namespace cabbird::plugins
