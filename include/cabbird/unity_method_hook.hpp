#pragma once
#include "cabbird/hook_manager.hpp"
#include <abc/unity/unity_method_hook.hpp>
namespace cabbird {
using abc::unity::UnityMethodHookPlan;
using abc::unity::LoadUnityMethodHookProfile;
using abc::unity::PrepareUnityMethodHook;
using abc::unity::RefreshUnityMethodHookDomain;
// Product Game admission is implemented by the private adapter endpoint.
CabbirdStatusV1 InvokeUnityMethodHookRuntime(CabbirdIl2CppCallbackV2 callback, void* user) noexcept;
}
