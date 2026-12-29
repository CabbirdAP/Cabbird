#pragma once

#include "cabbird/plugin_manifest.hpp"
#include "cabbird/plugin_load_policy.hpp"
#include <abc/product_plugin_compatibility.hpp>

namespace cabbird {

using abc::AvailablePluginVersion;
using abc::AvailableServiceVersion;
struct PluginCompatibilityTag;
using PluginCompatibilityContext = abc::ProductPluginCompatibilityContext<PluginCompatibilityTag>;
using abc::PluginCompatibilityIssueCode;
using abc::PluginCompatibilityIssue;
using abc::PluginCompatibilityResult;
[[nodiscard]] inline PluginCompatibilityResult EvaluatePluginCompatibility(
    const PluginManifest& manifest, const PluginCompatibilityContext& context) {
    return abc::detail::EvaluateCompatibilityView(manifest, {context, PluginLoadPolicyError});
}

}  // namespace cabbird
