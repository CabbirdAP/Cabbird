#pragma once
#include "cabbird/plugin_support/native_runtime.hpp"
#include "cabbird/sdk/cpp.hpp"
#include "cabbird/plugin_support/static_method_filter.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <string_view>

namespace route_capture {
struct Toast {
    using LastArgument = float;
    static constexpr auto method = "ShowFlyMsg";
    static constexpr auto label = "sakuya.route-capture.toast";
    static constexpr std::array<std::string_view, 4> params{
        "System.String", "System.Boolean", "System.String", "System.Single"};
};

struct Reward {
    using LastArgument = std::uint32_t;
    static constexpr auto method = "showRewards";
    static constexpr auto label = "sakuya.route-capture.rewards";
    static constexpr std::array<std::string_view, 4> params{
        "System.Collections.Generic.List<Lens.Gameplay.Modules.Azur.WorldRewardData>",
        "System.Boolean", "System.String", "System.UInt32"};
};

template<class Spec>
class PopupFilter final {
public:
    void Bind(const CabbirdHostApiV1* host) noexcept { available_ = hook_.Bind(cabbird::sdk::Host(host)); }

    void Set(cabbird::plugins::native::Runtime& runtime, bool mute) {
        if (mute) Ensure(runtime);
        muted_.store(mute, std::memory_order_release);
    }
    bool Stop() noexcept {
        muted_.store(false, std::memory_order_release);
        return cabbird::sdk::Succeeded(hook_.Release());
    }
    void OnCall(const CabbirdIl2CppApiV2&, CabbirdIl2CppObjectV1*, const auto& forward) const {
        if (!muted_.load(std::memory_order_acquire)) forward();
    }

private:
    void Ensure(cabbird::plugins::native::Runtime& runtime) {
        using namespace cabbird::sdk;
        using cabbird::plugins::native::Require;
        Require(available_, "Native mute service is unavailable");
        if (hook_.Installed()) {
            Require(Succeeded(hook_.Refresh()), "Native mute hook changed");
            return;
        }
        constexpr auto type = "Lens.Gameplay.Modules.Azur.WorldAdapter";
        constexpr auto& p = Spec::params;
        runtime.Method(type, Spec::method, "System.Void", {p[0], p[1], p[2], p[3]}, true);
        const std::array params{StringView(p[0]), StringView(p[1]), StringView(p[2]), StringView(p[3])};
        const CabbirdUnityMethodRequestV1 method{sizeof(method), CABBIRD_UNITY_METHOD_V1_STATIC,
            StringView("GameAssembly.dll"), StringView(type), StringView(Spec::method),
            StringView("System.Void"), params.data(), params.size()};
        Require(Succeeded(hook_.Install(*this, method, Spec::label)), "Native muted method is unavailable");
    }

    cabbird::plugins::StaticMethodFilter<PopupFilter, bool, CabbirdIl2CppObjectV1*, typename Spec::LastArgument> hook_;
    std::atomic<bool> muted_{};
    bool available_{};
};
using ToastFilter = PopupFilter<Toast>;
using RewardFilter = PopupFilter<Reward>;
} // namespace route_capture
