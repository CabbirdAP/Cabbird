#pragma once

#include <abc/plugin_native_dependency.hpp>

namespace cabbird {

using abc::PluginNativeDependencyDiagnosticCode;
using abc::PluginNativeDependencyDiagnostic;
using abc::PluginNativeDependencyPreflightResult;
using abc::PluginNativeDependencyPreflightOptions;
using abc::PluginNativeDependencyDiagnosticCodeName;

[[nodiscard]] inline PluginNativeDependencyPreflightResult PreflightPluginNativeDependencies(
    const std::filesystem::path& entry) noexcept {
    abc::PluginNativeDependencyPreflightOptions options;
    options.manual_mapping = true;
#if defined(CABBIRD_ENABLE_ASAN)
    options.allow_host_sanitizer_runtime = true;
#endif
    return abc::PreflightPluginNativeDependencies(entry, options);
}

}  // namespace cabbird
