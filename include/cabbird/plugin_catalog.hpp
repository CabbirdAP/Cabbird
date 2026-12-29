#pragma once

#include "cabbird/plugin_compatibility.hpp"
#include <abc/plugin_catalog.hpp>

namespace cabbird {

using abc::PluginCatalogStatus;
using abc::PluginCatalogIssue;
using abc::PluginCatalogEntry;
using abc::PluginCatalogSnapshot;
[[nodiscard]] inline PluginCatalogSnapshot DiscoverPluginCatalog(
    const std::filesystem::path& plugin_root,
    const std::optional<PluginCompatibilityContext>& compatibility = std::nullopt) {
    if (compatibility) {
        return abc::detail::DiscoverCompatibleCatalog(
            plugin_root, {*compatibility, PluginLoadPolicyError});
    }
    return abc::DiscoverPluginCatalog(plugin_root, std::nullopt, PluginLoadPolicyError);
}

}  // namespace cabbird
