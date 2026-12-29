#pragma once

#include <abc/plugin_service_extension.hpp>

#include <memory>

namespace cabbird {
[[nodiscard]] std::shared_ptr<abc::IPluginServiceExtension> CreateUnityPluginServiceExtension();
}
