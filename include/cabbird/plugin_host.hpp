#pragma once

#include <abc/plugin_host.hpp>
#include "cabbird/plugin_scope.hpp"
#include "cabbird/plugin_load_policy.hpp"
#include <utility>

namespace cabbird {
using abc::PluginState;
using abc::PluginStateName;
using abc::PluginRecord;
using abc::PluginStopReport;

class PluginHost final : public abc::PluginHost {
public:
    explicit PluginHost(std::shared_ptr<abc::IPluginModuleLoader> loader = {})
        : abc::PluginHost(loader ? std::move(loader) : std::make_shared<abc::ManualMapPluginModuleLoader>(),
                          PluginLoadPolicyError) {}
};
}
