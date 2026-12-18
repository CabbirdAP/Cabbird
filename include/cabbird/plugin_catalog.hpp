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
    std::optional<PluginCompatibilityContext> compatibility = std::nullopt) {
    if (compatibility) compatibility->load_policy = PluginLoadPolicyError;
    return abc::DiscoverPluginCatalog(plugin_root, compatibility, PluginLoadPolicyError);
}

}  // namespace cabbird
