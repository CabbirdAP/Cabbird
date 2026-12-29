#pragma once
#include <abc/unity/dispatch_tick_hook.hpp>
#include "cabbird/hook_manager.hpp"
#include <utility>

namespace cabbird {
class DispatchTickHook : public abc::unity::DispatchTickHook {
public:
    DispatchTickHook(std::filesystem::path profile_path, Callback callback,
        std::shared_ptr<HookManager> hooks = {})
        : abc::unity::DispatchTickHook(std::move(profile_path), MethodKey(),
            std::move(callback), std::move(hooks), "unity-playerloop-dispatch") {}
    [[nodiscard]] static const char* MethodKey() noexcept { return "unity.playerloop.dispatch"; }
};
}
