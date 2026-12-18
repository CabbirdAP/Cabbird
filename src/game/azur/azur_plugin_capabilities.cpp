#include "cabbird/unity_plugin_capabilities.hpp"
#include "cabbird/plugin_capability_policy.hpp"
#include <abc/unity/unity_plugin_capabilities.hpp>

#include <array>
#include <string>
#include <string_view>
#include <utility>

namespace cabbird {

void RegisterUnityPluginCapabilities(abc::PluginCapabilityPolicyBuilder& builder) {
    abc::unity::RegisterUnityPluginCapabilities(builder);
    constexpr std::array capabilities{
        "unity-entities",
        "unity-player-snapshot", "unity-player-teleport", "unity-player-motion",
        "unity-transform", "ui-overlay-persistent"};
    for (const auto* capability : capabilities) builder.AddCapability(capability);
    constexpr std::array mappings{
        std::pair{"unity.entities", "unity-entities"},
        std::pair{"unity.player", "unity-player-snapshot"},
        std::pair{"unity.player-teleport", "unity-player-teleport"},
        std::pair{"unity.player-motion", "unity-player-motion"},
        std::pair{"unity.transform", "unity-transform"}};
    for (const auto& [service, capability] : mappings) builder.MapService(service, capability);
}

std::shared_ptr<const abc::PluginCapabilityPolicy> CreateProductPluginCapabilityPolicy() {
    abc::PluginCapabilityPolicyBuilder builder;
    RegisterUnityPluginCapabilities(builder);
    return builder.Build();
}

}
