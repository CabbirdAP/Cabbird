#pragma once

#include <abc/launcher/manual_map.hpp>

namespace cabbird::launcher {
using abc::launcher::AttachableProcess;
using abc::launcher::ManualMapDelivery;
using abc::launcher::ManualMapError;
using abc::launcher::ManualMapOptions;
using abc::launcher::ManualMapResult;
using abc::launcher::ManualMapLaunchOptions;
using abc::launcher::ManualMapLaunchResult;
using abc::launcher::InspectAttachableProcess;
using abc::launcher::EnumerateAttachableProcesses;
using abc::launcher::LaunchAndManualMapRuntimeCore;
using abc::launcher::ResolveOverlayIniPath;
using abc::launcher::ManualMapRuntimeCore;
inline constexpr auto CABBIRD_LEVEL_FROM_INI = abc::launcher::kLevelFromIni;
}
