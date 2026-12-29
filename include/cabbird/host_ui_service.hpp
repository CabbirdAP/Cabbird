#pragma once

#include <abc/host_ui_service.hpp>
#include <abc/embedded_ui.hpp>
#include "cabbird/platform_settings.hpp"

namespace cabbird {
using abc::HostUiServiceTable;
using abc::SetHostUiMenusCollapsed;
using abc::HostUiMenusCollapsed;
using abc::SetHostUiAllHidden;
using abc::HostUiAllHidden;
using abc::HostUiHasPresentedWindow;
using abc::RequestHostUiManagementExpansion;
using abc::ConsumeHostUiManagementExpansionRequest;
using abc::HostUiMenusCaptureMouse;
using abc::SetHostUiInputCapturePolicy;
using abc::SetHostUiDeveloperMode;
using abc::HostUiDeveloperModeEnabled;
using abc::SetHostUiPluginDrawSuppressed;
using abc::HostUiPluginDrawSuppressed;
using abc::ConsumeHostUiExternalUrlRequest;
using abc::HostUiCurrentWindowLocked;
using abc::SetHostUiCurrentWindowLocked;
using abc::PrepareHostUiFrame;
using abc::UpdateHostUiWindowState;
}  // namespace cabbird

namespace cabbird::embedded {
[[nodiscard]] inline const CabbirdUiServiceV1* EmbeddedUiServiceTable() noexcept {
    return abc::EmbeddedUiServiceTable();
}
}  // namespace cabbird::embedded
