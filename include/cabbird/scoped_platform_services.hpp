#pragma once

#include <abc/scoped_platform_services.hpp>
#include "cabbird/pattern_service.hpp"
#include "cabbird/plugin_scope.hpp"
#include "cabbird/hook_manager.hpp"

namespace cabbird {
using abc::ScopedPluginServiceOwner;
using abc::ScopedPlatformResourceCounts;
using abc::ScopedPlatformDiagnosticsView;
using abc::ScopedPlatformRevokePhase;
using abc::ScopedGameStopCleanup;
using abc::ScopedPlatformServices;
}
