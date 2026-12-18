#pragma once

#include "cabbird/plugin_manifest.hpp"
#include "cabbird/plugin_load_policy.hpp"
#include <abc/plugin_compatibility.hpp>

namespace cabbird {

using abc::AvailablePluginVersion;
using abc::AvailableServiceVersion;
using abc::PluginCompatibilityContext;
using abc::PluginCompatibilityIssueCode;
using abc::PluginCompatibilityIssue;
using abc::PluginCompatibilityResult;
[[nodiscard]] inline PluginCompatibilityResult EvaluatePluginCompatibility(
    const PluginManifest& manifest, PluginCompatibilityContext context) {
    context.load_policy = PluginLoadPolicyError;
    return abc::EvaluatePluginCompatibility(manifest, context);
}

}  // namespace cabbird
