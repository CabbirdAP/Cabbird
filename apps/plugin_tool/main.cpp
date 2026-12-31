#include <abc/cli/plugin_cli.hpp>

#include "cabbird/plugin_capability_policy.hpp"

#include <iostream>

int wmain(int argc, wchar_t** argv) {
    abc::cli::PluginCliSpec spec;
    spec.tool_name = "cabbird-plugin";
    spec.bundle_extension = ".cabbird-package";
    spec.replace_existing_output = false;
    spec.validate_manifest = [](const abc::PluginManifest& manifest) {
        const auto grant = cabbird::ResolvePluginCapabilityGrant(&manifest);
        if (grant.IsEnforceable()) return true;
        for (const auto& audit : grant.Audits()) {
            std::cerr << "manifest capability[" << static_cast<unsigned>(audit.code)
                      << "] service=" << audit.service
                      << " capability=" << audit.capability << '\n';
        }
        return false;
    };
    return abc::cli::RunPluginCli(argc, argv, spec);
}
