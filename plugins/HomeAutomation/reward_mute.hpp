#pragma once
// Keeps the home reward windows and home-level experience flymsgs closed for a moment after
// the plugin claimed something. Progression, items and currencies are untouched.
// The method hooks follow RouteCapture's StaticMute. The four intercepted methods only build UI
// records or open windows: items and progression are already settled when the game calls them.
#include "cabbird/plugin_support/native_runtime.hpp"
#include "cabbird/sdk/cpp.hpp"
#include "cabbird/sdk/services/unity_method_hook.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace cabbird::plugins::home {
class MuteWindow final {
public:
    static void Open(std::chrono::milliseconds length) noexcept { until_.store(Now() + length.count()); }
    static void Close() noexcept { until_.store(0); }
    // A claim was sent: the windows of its reply stay closed for a while.
    static void Claim() noexcept { Open(kClaim); }
    // Runs out by itself, so a plugin that stops ticking never leaves the windows muted.
    static bool Active() noexcept { return Now() < until_.load(); }
    static void Count() noexcept { blocked_.fetch_add(1); }
    static std::uint64_t Blocked() noexcept { return blocked_.load(); }
    static void CountExperience() noexcept { experienceBlocked_.fetch_add(1); }
    static std::uint64_t ExperienceBlocked() noexcept { return experienceBlocked_.load(); }
private:
    static constexpr std::chrono::seconds kClaim{6};  // the reply, and the drops flying out of a harvested crop
    static std::int64_t Now() noexcept {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    inline static std::atomic<std::int64_t> until_{};
    inline static std::atomic<std::uint64_t> blocked_{};
    inline static std::atomic<std::uint64_t> experienceBlocked_{};
};

// Swallows calls to one static void game method while the mute window is open.
template<class Spec, class... Args>
class StaticMute final {
    using Original = void(CABBIRD_CALL*)(Args..., const CabbirdMethodInfoV1*);
public:
    void Install(native::Runtime& r, const CabbirdUnityMethodHookServiceV1* service) {
        native::Require(service && service->create && service->refresh && service->release &&
            service->begin_callback && service->end_callback, "The method hook service is unavailable");
        service_ = service;
        if (info_.handle.id) {
            native::Require(sdk::Succeeded(service_->refresh(service_->user, info_.handle)), "A home notification hook changed");
            return;
        }
        method_ = Find(r, std::index_sequence_for<Args...>{});
        CabbirdStringViewV1 params[sizeof...(Args)]{};
        for (std::size_t i{}; i < sizeof...(Args); ++i) params[i] = sdk::StringView(Spec::kParams[i]);
        CabbirdUnityMethodHookRequestV1 request{sizeof(request)};
        request.method = {sizeof(request.method), CABBIRD_UNITY_METHOD_V1_STATIC, sdk::StringView("GameAssembly.dll"),
            sdk::StringView(Type), sdk::StringView(Spec::kMethod), sdk::StringView("System.Void"), params, std::size(params)};
        request.detour = reinterpret_cast<void*>(Detour);
        request.passthrough = &passthrough_;
        request.label = sdk::StringView(Spec::kLabel);
        // The host publishes the handle and passthrough before it enables the hook, so a call that
        // arrives inside create can already take its lease.
        active_.store(this, std::memory_order_release);
        const auto status = service_->create(service_->user, &request, &info_);
        if (!sdk::Succeeded(status)) {
            // Only a failed cleanup can leave the hook in place: its handle is kept for Stop().
            // Any other failure leaves nothing behind, and the next Install() starts over.
            if (status.code != CABBIRD_STATUS_V1_FAILED || !info_.handle.id) {
                info_ = {sizeof(info_)};
                active_.store(nullptr, std::memory_order_release);
            }
            throw std::runtime_error(std::string("Cannot hook ") + Spec::kMethod);
        }
    }
    bool Live() const noexcept { return info_.handle.id != 0; }
    bool Stop() noexcept {
        if (!info_.handle.id) return true;
        try {
            const auto status = service_->release(service_->user, info_.handle);
            if (!sdk::Succeeded(status) && status.code != CABBIRD_STATUS_V1_NOT_FOUND) return false;
            info_ = {sizeof(info_)};
            active_.store(nullptr, std::memory_order_release);
            return true;
        } catch (...) { return false; }
    }
private:
    static constexpr const char* Type = "Lens.Gameplay.Home.HomeUtil";
    template<std::size_t... I>
    static const CabbirdMethodInfoV1* Find(native::Runtime& r, std::index_sequence<I...>) {
        return r.Method(Type, Spec::kMethod, "System.Void", {Spec::kParams[I]...}, true);
    }
    static void CABBIRD_CALL Detour(Args... args, const CabbirdMethodInfoV1* method) noexcept {
        try {
            auto* owner = active_.load(std::memory_order_acquire);
            // The host writes it from another thread when it installs the hook.
            const auto original = reinterpret_cast<Original>(
                std::atomic_ref<std::uintptr_t>(passthrough_).load(std::memory_order_acquire));
            if (!owner) { if (original) original(args..., method); return; }
            CabbirdGenerationHandleV1 lease{};
            if (!sdk::Succeeded(owner->service_->begin_callback(owner->service_->user, owner->info_.handle, &lease))) {
                if (original) original(args..., method);
                return;
            }
            struct End {
                const CabbirdUnityMethodHookServiceV1* service;
                CabbirdGenerationHandleV1 lease;
                ~End() { try { static_cast<void>(service->end_callback(service->user, lease)); } catch (...) {} }
            } end{owner->service_, lease};
            if (MuteWindow::Active() &&
                (!(owner->info_.flags & CABBIRD_UNITY_METHOD_HOOK_V1_INTERPRETED) || method == owner->method_)) {
                MuteWindow::Count();
                return;
            }
            if (original) original(args..., method);
        } catch (...) {}
    }
    inline static std::atomic<StaticMute*> active_{};
    alignas(std::atomic_ref<std::uintptr_t>::required_alignment) inline static std::uintptr_t passthrough_{};
    const CabbirdUnityMethodHookServiceV1* service_{};
    CabbirdUnityMethodHookInfoV1 info_{sizeof(info_)};
    const CabbirdMethodInfoV1* method_{};
};

// Generic reward display used for the sell payout "获得" overlay (not the home claim windows above).
struct SellRewardWindow {
    static constexpr const char* kType = "Lens.Gameplay.UI.Manager.Reward.RewardManager";
    static constexpr const char* kMethod = "ShowNormalReward";
    static constexpr std::array<std::string_view, 6> kParams{
        "System.Collections.Generic.List<Lens.Gameplay.UI.Manager.Reward.RewardCommonItem>", "System.Int32",
        "System.Boolean", "System.Boolean", "System.Boolean", "System.String"};
    static constexpr const char* kLabel = "cabbird.home.sell-reward-window";
};
template<class Spec, class... Args>
class InstanceMute final {
    using Original = void(CABBIRD_CALL*)(CabbirdIl2CppObjectV1*, Args..., const CabbirdMethodInfoV1*);
public:
    void Install(native::Runtime& r, const CabbirdUnityMethodHookServiceV1* service) {
        service_ = service;
        if (info_.handle.id) {
            native::Require(sdk::Succeeded(service->refresh(service->user, info_.handle)), "A reward window hook changed");
            return;
        }
        const auto method = Find(r, std::index_sequence_for<Args...>{});
        (void)method;
        std::array<CabbirdStringViewV1, sizeof...(Args)> params{};
        for (std::size_t i{}; i < sizeof...(Args); ++i) params[i] = sdk::StringView(Spec::kParams[i]);
        CabbirdUnityMethodHookRequestV1 request{sizeof(request)};
        request.method = {sizeof(request.method), CABBIRD_UNITY_METHOD_V1_INSTANCE, sdk::StringView("GameAssembly.dll"),
            sdk::StringView(Spec::kType), sdk::StringView(Spec::kMethod), sdk::StringView("System.Void"), params.data(), std::size(params)};
        request.detour = reinterpret_cast<void*>(Detour);
        request.passthrough = &passthrough_;
        request.label = sdk::StringView(Spec::kLabel);
        active_.store(this, std::memory_order_release);
        const auto status = service_->create(service_->user, &request, &info_);
        if (!sdk::Succeeded(status)) { active_.store(nullptr, std::memory_order_release); throw std::runtime_error("Cannot hook generic reward window"); }
    }
    bool Live() const noexcept { return info_.handle.id != 0; }
    bool Stop() noexcept {
        if (!info_.handle.id) return true;
        try {
            const auto status = service_->release(service_->user, info_.handle);
            if (!sdk::Succeeded(status) && status.code != CABBIRD_STATUS_V1_NOT_FOUND) return false;
            info_ = {sizeof(info_)};
            active_.store(nullptr, std::memory_order_release);
            return true;
        } catch (...) { return false; }
    }
private:
    template<std::size_t... I>
    static const CabbirdMethodInfoV1* Find(native::Runtime& r, std::index_sequence<I...>) {
        return r.Method(Spec::kType, Spec::kMethod, "System.Void", {Spec::kParams[I]...}, false);
    }
    static void CABBIRD_CALL Detour(CabbirdIl2CppObjectV1* self, Args... args, const CabbirdMethodInfoV1* method) noexcept {
        try {
            auto* owner = active_.load(std::memory_order_acquire);
            const auto original = reinterpret_cast<Original>(std::atomic_ref<std::uintptr_t>(passthrough_).load(std::memory_order_acquire));
            if (!owner) { if (original) original(self, args..., method); return; }
            CabbirdGenerationHandleV1 lease{};
            if (!sdk::Succeeded(owner->service_->begin_callback(owner->service_->user, owner->info_.handle, &lease))) {
                if (original) original(self, args..., method); return;
            }
            struct End { const CabbirdUnityMethodHookServiceV1* s; CabbirdGenerationHandleV1 lease; ~End() { try { static_cast<void>(s->end_callback(s->user, lease)); } catch (...) {} } } end{owner->service_, lease};
            if (MuteWindow::Active()) { MuteWindow::Count(); return; }
            if (original) original(self, args..., method);
        } catch (...) {}
    }
    inline static std::atomic<InstanceMute*> active_{};
    alignas(std::atomic_ref<std::uintptr_t>::required_alignment) inline static std::uintptr_t passthrough_{};
    const CabbirdUnityMethodHookServiceV1* service_{};
    CabbirdUnityMethodHookInfoV1 info_{sizeof(info_)};
};

struct RewardListWindow { static constexpr const char* kType="Lens.Gameplay.UI.Manager.Reward.RewardManager"; static constexpr const char* kMethod="ShowReward"; static constexpr std::array<std::string_view,5> kParams{"System.Collections.Generic.List<Protocal.Cs.CommonItem>","System.Int32","System.Boolean","Gameplay.UI.Manager.Reward.InteractType","System.Boolean"}; static constexpr const char* kLabel="cabbird.home.sell-reward-list"; };
struct RewardAWindow { static constexpr const char* kType="Lens.Gameplay.UI.Manager.Reward.RewardManager"; static constexpr const char* kMethod="ShowReward"; static constexpr std::array<std::string_view,5> kParams{"Protocal.Cs.Rewards","System.Int32","System.Boolean","System.Boolean","System.Boolean"}; static constexpr const char* kLabel="cabbird.home.sell-reward-a"; };
struct RewardBWindow { static constexpr const char* kType="Lens.Gameplay.UI.Manager.Reward.RewardManager"; static constexpr const char* kMethod="ShowReward"; static constexpr std::array<std::string_view,4> kParams{"Protocal.Cs.Rewards","System.Boolean","Gameplay.UI.Manager.Reward.InteractType","System.Boolean"}; static constexpr const char* kLabel="cabbird.home.sell-reward-b"; };
struct RewardBundleWindow { static constexpr const char* kType="Lens.Gameplay.UI.Manager.Reward.RewardManager"; static constexpr const char* kMethod="ShowReward"; static constexpr std::array<std::string_view,4> kParams{"Lens.Gameplay.UI.Manager.Reward.RewardShowBundle","System.Boolean","Gameplay.UI.Manager.Reward.InteractType","System.Boolean"}; static constexpr const char* kLabel="cabbird.home.sell-reward-bundle"; };
struct RewardLuaWindow { static constexpr const char* kType="Lens.Gameplay.UI.Manager.Reward.RewardManager"; static constexpr const char* kMethod="ShowReward_Lua"; static constexpr std::array<std::string_view,5> kParams{"System.Object","System.Boolean","XLua.LuaTable","System.Int32","System.Boolean"}; static constexpr const char* kLabel="cabbird.home.sell-reward-lua"; };

struct RewardOpenPageWindow { static constexpr const char* kType="Lens.Gameplay.UI.Manager.Reward.RewardManager"; static constexpr const char* kMethod="OpenPage"; static constexpr std::array<std::string_view,3> kParams{"System.String","Lens.Gameplay.UI.Manager.Reward.RewardPageParam","System.Boolean"}; static constexpr const char* kLabel="cabbird.home.sell-reward-openpage"; };
struct RewardStaticShow { static constexpr const char* kType="Lens.Gameplay.UI.Manager.Reward.RewardManager"; static constexpr const char* kMethod="ShowReward"; static constexpr std::array<std::string_view,5> kParams{"System.Object","System.Boolean","XLua.LuaTable","System.Int32","System.Boolean"}; static constexpr const char* kLabel="cabbird.home.sell-reward-staticshow"; };
struct RewardServerItems { static constexpr const char* kType="Lens.Gameplay.UI.Manager.Reward.RewardManager"; static constexpr const char* kMethod="ShowItemServerRewards"; static constexpr std::array<std::string_view,1> kParams{"System.Collections.Generic.List<Protocal.Cs.CommonItem>"}; static constexpr const char* kLabel="cabbird.home.sell-reward-serveritems"; };
struct RewardServerItemsRaw { static constexpr const char* kType="Lens.Gameplay.UI.Manager.Reward.RewardManager"; static constexpr const char* kMethod="ShowItemServerRewardsNotSort"; static constexpr std::array<std::string_view,4> kParams{"System.Collections.Generic.List<Protocal.Cs.CommonItem>","System.Boolean","Gameplay.UI.Manager.Reward.InteractType","System.String"}; static constexpr const char* kLabel="cabbird.home.sell-reward-serveritemsraw"; };
struct RewardStaticTpl { static constexpr const char* kType="Lens.Gameplay.UI.Manager.Reward.RewardManager"; static constexpr const char* kMethod="ShowTplReward"; static constexpr std::array<std::string_view,3> kParams{"System.Object","System.Int32","System.Int32"}; static constexpr const char* kLabel="cabbird.home.sell-reward-statictpl"; };
struct RewardStaticFull { static constexpr const char* kType="Lens.Gameplay.UI.Manager.Reward.RewardManager"; static constexpr const char* kMethod="ShowFullPageReward"; static constexpr std::array<std::string_view,3> kParams{"System.Object","System.Action","System.String"}; static constexpr const char* kLabel="cabbird.home.sell-reward-staticfull"; };

struct PageRewardOpenWindow { static constexpr const char* kType="Lens.Gameplay.UI.pageReward"; static constexpr const char* kMethod="OnOpen"; static constexpr std::array<std::string_view,0> kParams{}; static constexpr const char* kLabel="cabbird.home.sell-pagereward-open"; };
struct PageRewardShowWindow { static constexpr const char* kType="Lens.Gameplay.UI.pageReward"; static constexpr const char* kMethod="OnShow"; static constexpr std::array<std::string_view,0> kParams{}; static constexpr const char* kLabel="cabbird.home.sell-pagereward-show"; };

struct CommonRewardsTipWindow { static constexpr const char* kType="Gameplay.UI.Page.Common.PageCommonRewardsTip"; static constexpr const char* kMethod="OnOpen"; static constexpr std::array<std::string_view,0> kParams{}; static constexpr const char* kLabel="cabbird.home.sell-commonrewards-tip"; };
struct ModuleCommonRewardPreWindow { static constexpr const char* kType="Lens.Gameplay.UI.ModuleCommonRewardPanel"; static constexpr const char* kMethod="OnPreOpen"; static constexpr std::array<std::string_view,0> kParams{}; static constexpr const char* kLabel="cabbird.home.sell-modulecommon-pre"; };

template<class Spec, class... Args>
class ManagerStaticMute final {
    using Original = void(CABBIRD_CALL*)(Args..., const CabbirdMethodInfoV1*);
public:
    void Install(native::Runtime& r, const CabbirdUnityMethodHookServiceV1* service) {
        service_ = service;
        if (info_.handle.id) { native::Require(sdk::Succeeded(service->refresh(service->user, info_.handle)), "A reward page hook changed"); return; }
        Method(r, std::index_sequence_for<Args...>{});
        CabbirdStringViewV1 params[sizeof...(Args)]{};
        for (std::size_t i{}; i < sizeof...(Args); ++i) params[i] = sdk::StringView(Spec::kParams[i]);
        CabbirdUnityMethodHookRequestV1 request{sizeof(request)};
        request.method = {sizeof(request.method), CABBIRD_UNITY_METHOD_V1_STATIC, sdk::StringView("GameAssembly.dll"), sdk::StringView(Spec::kType), sdk::StringView(Spec::kMethod), sdk::StringView("System.Void"), params, std::size(params)};
        request.detour = reinterpret_cast<void*>(Detour); request.passthrough = &passthrough_; request.label = sdk::StringView(Spec::kLabel);
        active_.store(this, std::memory_order_release);
        const auto status = service_->create(service_->user, &request, &info_);
        if (!sdk::Succeeded(status)) { active_.store(nullptr, std::memory_order_release); throw std::runtime_error("Cannot hook reward page opener"); }
    }
    bool Live() const noexcept { return info_.handle.id != 0; }
    bool Stop() noexcept {
        if (!info_.handle.id) return true;
        try { const auto status = service_->release(service_->user, info_.handle); if (!sdk::Succeeded(status) && status.code != CABBIRD_STATUS_V1_NOT_FOUND) return false; info_ = {sizeof(info_)}; active_.store(nullptr, std::memory_order_release); return true; } catch (...) { return false; }
    }
private:
    template<std::size_t... I> static const CabbirdMethodInfoV1* Method(native::Runtime& r, std::index_sequence<I...>) { return r.Method(Spec::kType, Spec::kMethod, "System.Void", {Spec::kParams[I]...}, true); }
    static void CABBIRD_CALL Detour(Args... args, const CabbirdMethodInfoV1* method) noexcept {
        try {
            auto* owner = active_.load(std::memory_order_acquire);
            const auto original = reinterpret_cast<Original>(std::atomic_ref<std::uintptr_t>(passthrough_).load(std::memory_order_acquire));
            if (!owner) { if (original) original(args..., method); return; }
            CabbirdGenerationHandleV1 lease{};
            if (!sdk::Succeeded(owner->service_->begin_callback(owner->service_->user, owner->info_.handle, &lease))) { if (original) original(args..., method); return; }
            struct End { const CabbirdUnityMethodHookServiceV1* s; CabbirdGenerationHandleV1 lease; ~End() { try { static_cast<void>(s->end_callback(s->user, lease)); } catch (...) {} } } end{owner->service_, lease};
            if (MuteWindow::Active()) { MuteWindow::Count(); return; }
            if (original) original(args..., method);
        } catch (...) {}
    }
    inline static std::atomic<ManagerStaticMute*> active_{};
    alignas(std::atomic_ref<std::uintptr_t>::required_alignment) inline static std::uintptr_t passthrough_{};
    const CabbirdUnityMethodHookServiceV1* service_{}; CabbirdUnityMethodHookInfoV1 info_{sizeof(info_)};
};

// Swallows the home-level experience flymsg enqueue while the mute window is open. The method
// only builds a display record and adds it to the cosmetic UI queue; module progression and the
// experience granted by the server are separate and untouched.
class HomeExperienceMute final {
    using Original = void(CABBIRD_CALL*)(void*, std::uint32_t, std::uint32_t, std::uint32_t,
                                        std::uint32_t, std::uint32_t, const CabbirdMethodInfoV1*);
public:
    void Install(native::Runtime& r, const CabbirdUnityMethodHookServiceV1* service) {
        native::Require(service && service->create && service->refresh && service->release &&
            service->begin_callback && service->end_callback, "The method hook service is unavailable");
        service_ = service;
        if (info_.handle.id) {
            native::Require(sdk::Succeeded(service_->refresh(service_->user, info_.handle)), "A home notification hook changed");
            return;
        }
        method_ = r.Method(Type, kMethod, "System.Void",
            {"System.UInt32", "System.UInt32", "System.UInt32", "System.UInt32", "System.UInt32"}, false);
        CabbirdStringViewV1 params[std::size(kParams)]{};
        for (std::size_t i{}; i < std::size(kParams); ++i) params[i] = sdk::StringView(kParams[i]);
        CabbirdUnityMethodHookRequestV1 request{sizeof(request)};
        request.method = {sizeof(request.method), CABBIRD_UNITY_METHOD_V1_INSTANCE, sdk::StringView("GameAssembly.dll"),
            sdk::StringView(Type), sdk::StringView(kMethod), sdk::StringView("System.Void"), params, std::size(params)};
        request.detour = reinterpret_cast<void*>(Detour);
        request.passthrough = &passthrough_;
        request.label = sdk::StringView(kLabel);
        active_.store(this, std::memory_order_release);
        const auto status = service_->create(service_->user, &request, &info_);
        if (!sdk::Succeeded(status)) {
            if (status.code != CABBIRD_STATUS_V1_FAILED || !info_.handle.id) {
                info_ = {sizeof(info_)};
                active_.store(nullptr, std::memory_order_release);
            }
            throw std::runtime_error(std::string("Cannot hook ") + kMethod);
        }
    }
    bool Live() const noexcept { return info_.handle.id != 0; }
    bool Stop() noexcept {
        if (!info_.handle.id) return true;
        try {
            const auto status = service_->release(service_->user, info_.handle);
            if (!sdk::Succeeded(status) && status.code != CABBIRD_STATUS_V1_NOT_FOUND) return false;
            info_ = {sizeof(info_)};
            active_.store(nullptr, std::memory_order_release);
            return true;
        } catch (...) { return false; }
    }
private:
    static constexpr const char* Type = "Lens.Gameplay.UI.Home.HomeStoreModule_CultivationLevel";
    static constexpr const char* kMethod = "EnqueueHomeLevelDisplayData";
    static constexpr std::string_view kParams[]{
        "System.UInt32", "System.UInt32", "System.UInt32", "System.UInt32", "System.UInt32"};
    static constexpr const char* kLabel = "cabbird.home.exp-enqueue";
    static void CABBIRD_CALL Detour(void* self, std::uint32_t first, std::uint32_t second,
                                    std::uint32_t third, std::uint32_t fourth, std::uint32_t fifth,
                                    const CabbirdMethodInfoV1* method) noexcept {
        try {
            auto* owner = active_.load(std::memory_order_acquire);
            const auto original = reinterpret_cast<Original>(
                std::atomic_ref<std::uintptr_t>(passthrough_).load(std::memory_order_acquire));
            if (!owner) {
                if (original) original(self, first, second, third, fourth, fifth, method);
                return;
            }
            CabbirdGenerationHandleV1 lease{};
            if (!sdk::Succeeded(owner->service_->begin_callback(owner->service_->user, owner->info_.handle, &lease))) {
                if (original) original(self, first, second, third, fourth, fifth, method);
                return;
            }
            struct End {
                const CabbirdUnityMethodHookServiceV1* service;
                CabbirdGenerationHandleV1 lease;
                ~End() { try { static_cast<void>(service->end_callback(service->user, lease)); } catch (...) {} }
            } end{owner->service_, lease};
            // first/third are the previous and latest home levels. Keep a real level-up page;
            // only same-level experience flymsg enqueues are cosmetic noise during the claim.
            if (MuteWindow::Active() && first == third &&
                (!(owner->info_.flags & CABBIRD_UNITY_METHOD_HOOK_V1_INTERPRETED) || method == owner->method_)) {
                MuteWindow::CountExperience();
                return;
            }
            if (original) original(self, first, second, third, fourth, fifth, method);
        } catch (...) {}
    }
    inline static std::atomic<HomeExperienceMute*> active_{};
    alignas(std::atomic_ref<std::uintptr_t>::required_alignment) inline static std::uintptr_t passthrough_{};
    const CabbirdUnityMethodHookServiceV1* service_{};
    CabbirdUnityMethodHookInfoV1 info_{sizeof(info_)};
    const CabbirdMethodInfoV1* method_{};
};

// The window of "claim all", the ranch and the fields: old home level, old home experience, reply, building type.
struct ReapWindow {
    static constexpr const char* kMethod = "OnHandleShowReapRewardsPanel";
    static constexpr std::array<std::string_view, 4> kParams{
        "System.UInt32", "System.UInt32", "System.Object", "Protocal.Cs.WorldMapBuildType"};
    static constexpr const char* kLabel = "cabbird.home.reap-window";
};
// Collection buildings and crop drops.
struct TypedWindow {
    static constexpr const char* kMethod = "OnHandleShowHomeRewardShowType";
    static constexpr std::array<std::string_view, 5> kParams{
        "System.Int32", "System.Object", "System.Int32", "System.String", "System.Boolean"};
    static constexpr const char* kLabel = "cabbird.home.typed-window";
};
struct PlainWindow {
    static constexpr const char* kMethod = "OnHandleShowHomeReward";
    static constexpr std::array<std::string_view, 2> kParams{"System.Int32", "System.Object"};
    static constexpr const char* kLabel = "cabbird.home.plain-window";
};

class RewardMute final {
public:
    void Bind(const CabbirdUnityMethodHookServiceV1* service) noexcept { service_ = service; }
    // Call it in the game callback, before any claim is sent. MuteWindow::Claim() opens the window.
    void Install(native::Runtime& r) {
        // One missing method does not keep the others from being muted.
        std::exception_ptr failure;
        const auto install = [&](auto& mute) {
            try { mute.Install(r, service_); } catch (...) { if (!failure) failure = std::current_exception(); }
        };
        install(reap_);
        install(typed_);
        install(plain_);
        install(experience_);
        try { normal_.Install(r, service_); } catch (...) { if (!failure) failure = std::current_exception(); }
        const auto soft = [&](auto& hook) { try { hook.Install(r, service_); } catch (...) {} };
        soft(rewardList_); soft(rewardA_); soft(rewardB_); soft(rewardBundle_); soft(rewardLua_); soft(commonRewardsTip_); soft(moduleCommonPre_); soft(pageRewardOpen_); soft(pageRewardShow_); soft(rewardStaticShow_); soft(rewardServerItems_); soft(rewardServerItemsRaw_); soft(rewardStaticTpl_); soft(rewardStaticFull_); soft(rewardOpenPage_);
        if (failure) std::rethrow_exception(failure);
    }
    bool Live() const noexcept { return reap_.Live() || typed_.Live() || plain_.Live() || experience_.Live() || normal_.Live(); }
    std::string Status() const {
        return std::string("old=") + ((reap_.Live() || typed_.Live() || plain_.Live() || experience_.Live()) ? "1" : "0") +
            " normal=" + (normal_.Live() ? "1" : "0") + " list=" + (rewardList_.Live() ? "1" : "0") +
            " A=" + (rewardA_.Live() ? "1" : "0") + " B=" + (rewardB_.Live() ? "1" : "0") +
            " bundle=" + (rewardBundle_.Live() ? "1" : "0") + " lua=" + (rewardLua_.Live() ? "1" : "0") +
            " openpage=" + (rewardOpenPage_.Live() ? "1" : "0") +
            " staticshow=" + (rewardStaticShow_.Live() ? "1" : "0") + " serveritems=" + (rewardServerItems_.Live() ? "1" : "0") +
            " serverraw=" + (rewardServerItemsRaw_.Live() ? "1" : "0") + " statictpl=" + (rewardStaticTpl_.Live() ? "1" : "0") +
            " staticfull=" + (rewardStaticFull_.Live() ? "1" : "0") +
            " pagerewardopen=" + (pageRewardOpen_.Live() ? "1" : "0") + " pagerewardshow=" + (pageRewardShow_.Live() ? "1" : "0") +
            " commontip=" + (commonRewardsTip_.Live() ? "1" : "0") + " modulecommonpre=" + (moduleCommonPre_.Live() ? "1" : "0");
    }
    bool Stop() noexcept {
        MuteWindow::Close();
        const bool reap = reap_.Stop(), typed = typed_.Stop(), plain = plain_.Stop();
        const bool experience = experience_.Stop();
        const bool normal = normal_.Stop();
        return reap && typed && plain && experience && normal;
    }
private:
    const CabbirdUnityMethodHookServiceV1* service_{};
    StaticMute<ReapWindow, std::uint32_t, std::uint32_t, CabbirdIl2CppObjectV1*, std::int32_t> reap_;
    StaticMute<TypedWindow, std::int32_t, CabbirdIl2CppObjectV1*, std::int32_t, CabbirdIl2CppObjectV1*, bool> typed_;
    StaticMute<PlainWindow, std::int32_t, CabbirdIl2CppObjectV1*> plain_;
    HomeExperienceMute experience_;
    InstanceMute<SellRewardWindow, CabbirdIl2CppObjectV1*, std::int32_t, bool, bool, bool, CabbirdIl2CppObjectV1*> normal_;
    InstanceMute<RewardListWindow, CabbirdIl2CppObjectV1*, std::int32_t, bool, std::int32_t, bool> rewardList_;
    InstanceMute<RewardAWindow, CabbirdIl2CppObjectV1*, std::int32_t, bool, bool, bool> rewardA_;
    InstanceMute<RewardBWindow, CabbirdIl2CppObjectV1*, bool, std::int32_t, bool> rewardB_;
    InstanceMute<RewardBundleWindow, CabbirdIl2CppObjectV1*, bool, std::int32_t, bool> rewardBundle_;
    InstanceMute<RewardLuaWindow, CabbirdIl2CppObjectV1*, bool, CabbirdIl2CppObjectV1*, std::int32_t, bool> rewardLua_;
    ManagerStaticMute<RewardOpenPageWindow, CabbirdIl2CppObjectV1*, CabbirdIl2CppObjectV1*, bool> rewardOpenPage_;
    ManagerStaticMute<RewardStaticShow, CabbirdIl2CppObjectV1*, bool, CabbirdIl2CppObjectV1*, std::int32_t, bool> rewardStaticShow_;
    ManagerStaticMute<RewardServerItems, CabbirdIl2CppObjectV1*> rewardServerItems_;
    ManagerStaticMute<RewardServerItemsRaw, CabbirdIl2CppObjectV1*, bool, std::int32_t, CabbirdIl2CppObjectV1*> rewardServerItemsRaw_;
    ManagerStaticMute<RewardStaticTpl, CabbirdIl2CppObjectV1*, std::int32_t, std::int32_t> rewardStaticTpl_;
    ManagerStaticMute<RewardStaticFull, CabbirdIl2CppObjectV1*, CabbirdIl2CppObjectV1*, CabbirdIl2CppObjectV1*> rewardStaticFull_;
    InstanceMute<PageRewardOpenWindow> pageRewardOpen_;
    InstanceMute<PageRewardShowWindow> pageRewardShow_;
    InstanceMute<CommonRewardsTipWindow> commonRewardsTip_;
    InstanceMute<ModuleCommonRewardPreWindow> moduleCommonPre_;
};
} // namespace cabbird::plugins::home
