#pragma once

#include "il2cpp_runtime.hpp"
#include "settings.hpp"
#include "../home_native.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace kibo_care {

struct EngineStatus {
    bool worldReady{};
    bool inHome{};
    bool sweepActive{};
    std::uint32_t eligibleCount{};
    std::uint32_t totalScopeCount{};
    std::uint32_t currentRound{};
    std::uint32_t completedCount{};
    std::uint32_t queuedCount{}, speciesSkipped{};
    bool hasLastResult{};
    std::uint32_t lastPetCount{};
    std::uint32_t lastFavorExp{};
    std::uint32_t lastFavorLv{};
};

struct InterceptedCaress {
    std::uint64_t petGuid{};
    bool petAll{};
};

enum class CaressDecision : std::uint8_t {
    PassThrough = 0,
    Intercept = 1
};

struct CaressInspection {
    CaressDecision decision{CaressDecision::PassThrough};
    std::uint64_t petGuid{};
};

class CareEngine final {
public:
    static constexpr const char* kWorld = "Lens.Gameplay.Modules.Azur.AzurWorld";
    static constexpr const char* kScene = "Azur.Gameplay.World.Service.SceneService";
    static constexpr const char* kMap = "Azur.Gameplay.World.Service.Map.MapService";
    static constexpr const char* kStoryMgr = "Lens.Gameplay.Story.StoryManager";
    static constexpr const char* kWorldAdapter = "Lens.Gameplay.Modules.Azur.WorldAdapter";
    static constexpr const char* kGameFlow = "Azur.Gameplay.Flows.GameFlow";

    static constexpr const char* kHomeMgr = "Lens.Gameplay.Home.HomeManager";
    static constexpr const char* kHomeModulePet = "Lens.Gameplay.Home.HomeModule_Pet";
    static constexpr const char* kHomeModuleCaress = "Lens.Gameplay.Home.HomeModule_Caress";
    static constexpr const char* kHomeModuleShowPet = "Lens.Gameplay.Home.HomeModule_ShowPet";
    static constexpr const char* kHomeModuleHud = "Lens.Gameplay.Home.HomeModule_Hud";
    static constexpr const char* kHomePet = "Lens.Gameplay.Home.HomePet";
    static constexpr const char* kHomeShowPet = "Lens.Gameplay.Home.HomeShowPet";
    static constexpr const char* kHomeStore = "Lens.Gameplay.UI.Home.HomeStore";
    static constexpr const char* kPetStore = "Lens.Gameplay.UI.PetStore";
    static constexpr const char* kPetData = "Lens.Gameplay.UI.PetData";
    static constexpr const char* kPetMgr = "Azur.Gameplay.PlayerModule.PetManager";
    static constexpr const char* kFormationMgr = "Azur.Gameplay.PlayerModule.FormationManager";
    static constexpr const char* kFormationGroup = "Azur.Gameplay.PlayerModule.FormationGroup";
    static constexpr const char* kFormation = "Azur.Gameplay.PlayerModule.Formation";
    static constexpr const char* kFavorTable = "Azur.Gameplay.Table.TDPetFavorabilityTable";

    static constexpr const char* kNetMgr = "Azur.Gameplay.Core.Net.NetManager";
    static constexpr const char* kNetCallback = "Azur.Gameplay.Core.Net.OnNetMsgCallback";
    static constexpr const char* kNetChannel = "Lens.Framework.Managers.NetChannel";
    static constexpr const char* kProtoId = "Protocal.ProtoID.CSProtoIDType";
    static constexpr const char* kExtensible = "ProtoBuf.IExtensible";
    static constexpr const char* kCSUint64 = "Protocal.Cs.CSUint64";
    static constexpr const char* kSCPetFavorAddInfo = "Protocal.Cs.SCPetFavorAddInfo";
    static constexpr const char* kWorkStatusEnum = "Protocal.Cs.PetStationedWorkStatusType";
    static constexpr const char* kDailyFavorInfo = "Protocal.Cs.DailyFavorInfo";

    static constexpr const char* kEntityHandle = "Lens.Gameplay.Modules.BigWorld.EntityHandle";
    static constexpr const char* kEntity = "Lens.Gameplay.Modules.BigWorld.Entity";
    static constexpr const char* kHomePetEntity = "Lens.Gameplay.Modules.BigWorld.HomePetEntity";
    static constexpr const char* kPetEntity = "Lens.Gameplay.Modules.BigWorld.PetEntity";
    static constexpr const char* kInteractObj = "Azur.Gameplay.World.WorldInteract.WorldInteractObject";
    static constexpr const char* kInteractHost = "Azur.Gameplay.World.WorldInteract.WorldInteractHost";

    static constexpr double kDispatchIntervalSeconds = 0.08;
    static constexpr double kRoundSettleSeconds = 0.25;
    static constexpr double kReplyTimeoutSeconds = 8.0;
    static constexpr double kStatusRefreshIntervalSeconds = 0.50;
    static constexpr double kHomeEnterDelaySeconds = 1.50;
    static constexpr double kHomeEnterMaxWaitSeconds = 5.00;
    static constexpr double kCappedCooldownSeconds = 15.0;
    static constexpr double kErrorCooldownSeconds = 20.0;
    static constexpr std::uint32_t kMaxRounds = 10u;
    static constexpr std::uint32_t kMaxConsecutiveErrors = 5u;

    [[nodiscard]] EngineStatus SnapshotStatus() const noexcept {
        std::scoped_lock lock(statusMutex_);
        return status_;
    }

    void NotifyPlayerUnavailable() noexcept { PublishWorldNotReady(); }

    // Read-only inspection called from the optional HomeModule_Caress.StartCaress detour.
    // Never sends network packets or mutates game state.
    CaressInspection InspectStartCaress(const CabbirdIl2CppApiV2& api, rt::Object* caressModule,
                                        rt::Object* kiboAliveEntity, const Settings& settings) noexcept {
        CaressInspection result{};
        try {
            if (!settings.enabled || !settings.interceptNativeCaress || !caressModule || !kiboAliveEntity) {
                return result;
            }
            rt::Runtime r(api, &cache_);
            if (!CanSendCaressReadOnly(r)) {
                return result;
            }

            const std::uint64_t petGuid = ResolvePetGuidFromHandle(r, caressModule, kiboAliveEntity);
            if (petGuid == 0u && settings.interceptPetsAll == 0) {
                return result;
            }

            result.decision = CaressDecision::Intercept;
            result.petGuid = petGuid;
            return result;
        } catch (...) {
            return {};
        }
    }

    // Per-frame Game tick: polls replies, dispatches queued caresses, handles triggers and status refresh.
    void Tick(const CabbirdIl2CppApiV2& api, const CabbirdUnityPlayerSnapshotV1& player, const Settings& settings,
              bool hotkeyPressed, bool manualTrigger, bool stopRequested,
              const std::vector<InterceptedCaress>& intercepted, std::string& outWarning,
              std::string& limitsLog, std::string& capLog) {
        if (!PlayerValid(player)) {
            PublishWorldNotReady();
            return;
        }

        rt::Runtime r(api, &cache_);
        if (!WorldReady(r)) {
            if (inFlight_ || sweepActive_) {
                ResetScene(r);
            }
            PublishWorldNotReady();
            return;
        }

        auto* world = r.Invoke(r.Method(kWorld, "get_Instance", kWorld, {}, true));
        if (!world) {
            PublishWorldNotReady();
            return;
        }

        const auto city = r.PropertyValue<std::int32_t>(world, "CurWorldId");
        if (city <= 0) {
            PublishWorldNotReady();
            return;
        }

        const double now = GameTime(r);
        if (city != city_ || now < lastTime_) {
            ResetScene(r);
            city_ = city;
            nextAccountCheckAt_ = 0.0;
        }
        lastTime_ = now;
        if (!account_ || now >= nextAccountCheckAt_ || manualTrigger || hotkeyPressed || !intercepted.empty()) {
            const auto account = cabbird::plugins::home::Owner(r);
            if (!account) {
                // A temporarily missing player during loading does not imply an account switch.
                nextAccountCheckAt_ = 0.0;
                PublishWorldNotReady();
                return;
            }
            nextAccountCheckAt_ = now + 5.0;
            if (account_ != account) {
                nextDailyRefresh_ = lastRefreshedBoundary_ = localDayObservedAt_ = 0.0;
                localDate_ = 0;
            }
            const bool refreshed = CheckDailyRefresh(r, now);
            if (account_ != account || refreshed) {
                if (account_ != account) {
                    ResetScene(r);
                    hasLastResult_ = false;
                }
                account_ = account;
                ++day_;
                ResetDailyFavor();
                consecutiveErrors_ = 0;
                petCooldown_.clear();
                nextStatusRefreshAt_ = 0.0;
            }
        }

        BindEnums(r);
        PruneCooldowns(now);

        auto* homeMgr = TryGetHomeMgr(r);
        const bool inHome = homeMgr ? IsInHome(r, homeMgr) : false;
        auto* petModule = homeMgr ? TryGetPetModule(r, homeMgr) : nullptr;
        auto* caressModule = homeMgr ? TryGetCaressModule(r, homeMgr) : nullptr;
        auto* showPetModule = homeMgr ? TryGetShowPetModule(r, homeMgr) : nullptr;
        auto* homeStore = TryGetHomeStore(r, homeMgr);
        auto* petStore = TryGetPetStore(r, homeMgr, petModule);

        // Track home entry/exit transitions for optional auto-care on entering homestead.
        if (inHome && !wasInHome_) {
            homeEnterPending_ = true;
            homeEnterAt_ = now;
            autoCareDoneForVisit_ = false;
            nextStatusRefreshAt_ = 0.0;
        } else if (!inHome && wasInHome_) {
            homeEnterPending_ = false;
            autoCareDoneForVisit_ = false;
            nextStatusRefreshAt_ = 0.0;
            if (settings.onlyInHome != 0 && (sweepActive_ || inFlight_)) {
                AbortSweep(r, false);
            }
        }
        wasInHome_ = inHome;

        // If user explicitly requested Stop, abort active sweep cleanly.
        if (stopRequested) {
            AbortSweep(r, true);
            nextStatusRefreshAt_ = 0.0;
        }

        // Poll any active in-flight CSProtoPetCaress reply.
        PollInFlight(r, homeMgr, petModule, caressModule, settings, inHome, now, capLog);

        // Handle intercepted native F StartCaress requests.
        if (!intercepted.empty() && settings.enabled != 0) {
            const bool canRunHere = inHome || settings.onlyInHome == 0;
            if (canRunHere && petStore) {
                HandleInterceptedCaresses(r, petStore, homeStore, petModule, caressModule, showPetModule, settings,
                                          intercepted, now, outWarning);
            }
        }

        // Determine if a new sweep should be triggered.
        const bool canRunHere = inHome || settings.onlyInHome == 0;
        if (settings.enabled != 0 && canRunHere && petStore) {
            const bool uiBlocked = IsBlockBattleByUI(r);
            bool triggerManual = manualTrigger;
            if (hotkeyPressed && !uiBlocked) {
                triggerManual = true;
            }

            bool triggerAuto = false;
            if (!triggerManual && settings.autoCareOnEnterHome != 0 && inHome && homeEnterPending_ &&
                !autoCareDoneForVisit_ && !sweepActive_ && !uiBlocked) {
                const double elapsed = now - homeEnterAt_;
                const bool petsReady = !petModule || IsHomePetInit(r, petModule);
                if (elapsed >= kHomeEnterDelaySeconds && (petsReady || elapsed >= kHomeEnterMaxWaitSeconds)) {
                    homeEnterPending_ = false;
                    autoCareDoneForVisit_ = true;
                    triggerAuto = true;
                }
            }

            if ((triggerManual || triggerAuto) && !sweepActive_) {
                StartSweep(r, petStore, homeStore, petModule, caressModule, showPetModule, settings, 0u, triggerManual,
                           now, outWarning);
            }
        }

        // Advance active sweep (dispatch next pet or transition to next round).
        if (sweepActive_) {
            if (!settings.enabled || (settings.onlyInHome != 0 && !inHome) || !petStore) {
                AbortSweep(r, true);
            } else {
                StepSweep(r, petStore, caressModule, settings, now, outWarning);
            }
        }

        // Periodic live count refresh for UI display.
        const bool scopeChanged = HasScopeSettingsChanged(settings);
        if (scopeChanged || now >= nextStatusRefreshAt_) {
            lastScopeSettings_ = settings;
            hasLastScopeSettings_ = true;
            nextStatusRefreshAt_ = now + kStatusRefreshIntervalSeconds;
            if (canRunHere && petStore) {
                const auto counts = CountTargets(r, petStore, homeStore, petModule, caressModule, showPetModule,
                                                 settings, now);
                cachedEligibleCount_ = counts.eligible;
                cachedTotalScopeCount_ = counts.total;
            } else {
                cachedEligibleCount_ = 0u;
                cachedTotalScopeCount_ = 0u;
            }
        }

        if (!limitsLogged_ && dailyMax_ > 0 && dailyFondleMax_ > 0) {
            limitsLog = "Kibo Care: dailyMax=" + std::to_string(dailyMax_) +
                        ", fondleMax=" + std::to_string(dailyFondleMax_) +
                        ", errCode=" + (errPetFavorDailyValLimit_ ? std::to_string(*errPetFavorDailyValLimit_) : "unbound") +
                        ", sourceType=" + std::to_string(fondleSource_);
            limitsLogged_ = true;
        }
        PublishStatus(true, inHome);
    }

    // Must be called from the Game stop cleanup callback before Unload.
    void CleanupGame(const CabbirdIl2CppApiV2& api) noexcept {
        try {
            rt::Runtime r(api, &cache_);
            ResetScene(r);
        } catch (...) {}
        cache_.Clear();
        enumsBound_ = false;
        errPetFavorDailyValLimit_.reset();
        ResetDailyFavor();
        account_ = 0;
        nextDailyRefresh_ = lastRefreshedBoundary_ = localDayObservedAt_ = 0.0;
        localDate_ = 0;
        maxFavorLevelCache_ = 0;
        city_ = 0;
        wasInHome_ = false;
        homeEnterPending_ = false;
        autoCareDoneForVisit_ = false;
        PublishWorldNotReady();
    }

    // Lifecycle fallback in case Game stop cleanup did not run.
    bool ReleaseHandlesLifecycle(const CabbirdIl2CppServiceV2* il2cpp) noexcept {
        bool ok = true;
        if (inFlight_) {
            if (!inFlight_->inbox.Release(il2cpp)) ok = false;
            inFlight_.reset();
        }
        queue_.clear();
        nextRoundCandidates_.clear();
        ResetDailyFavor();
        sweepActive_ = false;
        return ok;
    }

private:
    struct QueueItem {
        std::uint64_t petGuid{};
        bool forceRecordCount{};
    };

    struct InFlightTask {
        std::uint64_t petGuid{};
        bool forceRecordCount{};
        double sentAt{};
        std::int32_t species{};
        std::uint32_t account{};
        int day{};
        bool belowMax{};
        rt::ReplyInbox inbox;
    };

    struct TargetCounts {
        std::uint32_t eligible{};
        std::uint32_t total{};
    };

    static bool PlayerValid(const CabbirdUnityPlayerSnapshotV1& player) noexcept {
        return (player.flags & CABBIRD_UNITY_PLAYER_V1_VALID) != 0u &&
               std::isfinite(player.position[0]) && std::isfinite(player.position[1]) &&
               std::isfinite(player.position[2]);
    }

    static double GameTime(rt::Runtime& r) {
        const auto value = r.Value<float>(
            r.Invoke(r.Method("UnityEngine.Time", "get_realtimeSinceStartup", "System.Single", {}, true)));
        rt::Require(std::isfinite(value) && value >= 0.0f, "Game time is invalid");
        return static_cast<double>(value);
    }

    static bool WorldReady(rt::Runtime& r) {
        if (const auto* inLoading = r.TryMethod(kGameFlow, "get_inLoading", "System.Boolean", {}, true)) {
            if (r.Value<bool>(r.Invoke(inLoading))) return false;
        }
        auto* world = r.Invoke(r.Method(kWorld, "get_Instance", kWorld, {}, true));
        auto* service = r.Invoke(r.Method(kWorld, "get_service", kScene, {}, true));
        if (!world || !service || !r.PropertyValue<bool>(service, "inScene")) return false;
        auto* map = r.Ref(service, "map", kMap);
        if (!map) return false;
        if (const auto* prepared = r.TryMethod(kMap, "get_IsScenePrepared", "System.Boolean")) {
            if (!r.Value<bool>(r.Invoke(prepared, map))) return false;
        }
        if (const auto* getStory = r.TryMethod(kWorld, "get_StoryMgr", kStoryMgr, {}, true)) {
            if (auto* story = r.Invoke(getStory)) {
                if (const auto* playing = r.TryMethod(r.ClassOf(story), "get_IsPlaying", "System.Boolean")) {
                    if (r.Value<bool>(r.Invoke(playing, story))) return false;
                }
            }
        }
        return true;
    }

    static bool IsBlockBattleByUI(rt::Runtime& r) noexcept {
        try {
            if (const auto* blocked = r.TryMethod(kWorldAdapter, "IsBlockBattleByUI", "System.Boolean", {}, true)) {
                return r.Value<bool>(r.Invoke(blocked));
            }
        } catch (...) {}
        return false;
    }

    static bool IsNetReconnecting(rt::Runtime& r) noexcept {
        try {
            if (const auto* reconnecting = r.TryMethod(kNetMgr, "get_IsReconnecting", "System.Boolean", {}, true)) {
                return r.Value<bool>(r.Invoke(reconnecting));
            }
        } catch (...) {}
        return false;
    }

    void BindEnums(rt::Runtime& r) {
        if (enumsBound_) return;
        protoPetCaress_ = r.TryEnum(kProtoId, "CSProtoPetCaress");
        netChannelMain_ = r.TryEnum(kNetChannel, "Main");
        errPetFavorDailyValLimit_ = r.TryEnum("Protocal.ErrCode.ErrCodeType", "ErrCodePetFavorDailyValLimit");
        if (errPetFavorDailyValLimit_ == 0) errPetFavorDailyValLimit_.reset();  // 0 is success
        workHomeRest_ = r.TryEnum(kWorkStatusEnum, "PswstHomeRest");
        workHomeWork_ = r.TryEnum(kWorkStatusEnum, "PswstHomeWork");
        workFieldWork_ = r.TryEnum(kWorkStatusEnum, "PswstFieldWork");
        workRanchWork_ = r.TryEnum(kWorkStatusEnum, "PswstRanchWork");
        workCenter_ = r.TryEnum(kWorkStatusEnum, "PswstCenter");
        enumsBound_ = protoPetCaress_.has_value() && netChannelMain_.has_value();
    }

    bool CanSendCaressReadOnly(rt::Runtime& r) {
        if (!r.TryEnum(kProtoId, "CSProtoPetCaress").has_value()) return false;
        if (!r.TryEnum(kNetChannel, "Main").has_value()) return false;
        auto* u64Cls = r.TryClass(kCSUint64);
        if (!u64Cls || !r.TryMethod(u64Cls, ".ctor", "System.Void") ||
            !r.TryMethod(u64Cls, "set_u64", "System.Void", {"System.UInt64"})) {
            return false;
        }
        return r.TryMethod(kNetMgr, "SendMessage", "System.Void",
                           {kProtoId, kExtensible, kNetCallback, "System.Boolean", kNetChannel}, true) != nullptr;
    }

    static rt::Object* TryGetHomeMgr(rt::Runtime& r) noexcept {
        try {
            if (const auto* m = r.TryMethod(kWorld, "get_HomeMgr", kHomeMgr, {}, true)) {
                return r.Invoke(m);
            }
        } catch (...) {}
        return nullptr;
    }

    static bool IsInHome(rt::Runtime& r, rt::Object* homeMgr) noexcept {
        if (!homeMgr) return false;
        try {
            if (const auto* m = r.TryMethod(r.ClassOf(homeMgr), "get_isInHome", "System.Boolean")) {
                return r.Value<bool>(r.Invoke(m, homeMgr));
            }
        } catch (...) {}
        return false;
    }

    static rt::Object* TryGetPetModule(rt::Runtime& r, rt::Object* homeMgr) noexcept {
        if (!homeMgr) return nullptr;
        try {
            if (const auto* m = r.TryMethod(r.ClassOf(homeMgr), "get_PetModule", kHomeModulePet)) {
                return r.Invoke(m, homeMgr);
            }
        } catch (...) {}
        return nullptr;
    }

    static rt::Object* TryGetCaressModule(rt::Runtime& r, rt::Object* homeMgr) noexcept {
        if (!homeMgr) return nullptr;
        try {
            if (const auto* m = r.TryMethod(r.ClassOf(homeMgr), "get_CaressModule", kHomeModuleCaress)) {
                return r.Invoke(m, homeMgr);
            }
        } catch (...) {}
        return nullptr;
    }

    static rt::Object* TryGetShowPetModule(rt::Runtime& r, rt::Object* homeMgr) noexcept {
        if (!homeMgr) return nullptr;
        try {
            if (const auto* m = r.TryMethod(r.ClassOf(homeMgr), "get_ShowPetModule", kHomeModuleShowPet)) {
                return r.Invoke(m, homeMgr);
            }
        } catch (...) {}
        return nullptr;
    }

    static rt::Object* TryGetHudModule(rt::Runtime& r, rt::Object* homeMgr) noexcept {
        if (!homeMgr) return nullptr;
        try {
            if (const auto* m = r.TryMethod(r.ClassOf(homeMgr), "get_HudModule", kHomeModuleHud)) {
                return r.Invoke(m, homeMgr);
            }
        } catch (...) {}
        return nullptr;
    }

    static rt::Object* TryGetHomeStore(rt::Runtime& r, rt::Object* homeMgr) noexcept {
        try {
            if (const auto* m = r.TryMethod(kHomeStore, "GetStore", kHomeStore, {}, true)) {
                if (auto* store = r.Invoke(m)) return store;
            }
        } catch (...) {}
        if (homeMgr) {
            try {
                if (const auto* m = r.TryMethod(r.ClassOf(homeMgr), "GetHomeStore", kHomeStore)) {
                    return r.Invoke(m, homeMgr);
                }
            } catch (...) {}
        }
        return nullptr;
    }

    static rt::Object* TryGetPetStore(rt::Runtime& r, rt::Object* homeMgr, rt::Object* petModule) noexcept {
        if (homeMgr) {
            try {
                if (const auto* m = r.TryMethod(r.ClassOf(homeMgr), "GetPetStore", kPetStore)) {
                    if (auto* store = r.Invoke(m, homeMgr)) return store;
                }
            } catch (...) {}
        }
        try {
            if (const auto* getPetMgr = r.TryMethod(kWorld, "get_petMgr", kPetMgr, {}, true)) {
                if (auto* petMgr = r.Invoke(getPetMgr)) {
                    if (const auto* getStore = r.TryMethod(r.ClassOf(petMgr), "get_m_PetStore", kPetStore)) {
                        if (auto* store = r.Invoke(getStore, petMgr)) return store;
                    }
                }
            }
        } catch (...) {}
        if (petModule) {
            try {
                if (const auto* m = r.TryMethod(r.ClassOf(petModule), "get_PetStore", kPetStore)) {
                    return r.Invoke(m, petModule);
                }
            } catch (...) {}
        }
        return nullptr;
    }

    static bool IsHomePetInit(rt::Runtime& r, rt::Object* petModule) noexcept {
        if (!petModule) return false;
        try {
            if (const auto* m = r.TryMethod(r.ClassOf(petModule), "get_homePetHasInit", "System.Boolean")) {
                return r.Value<bool>(r.Invoke(m, petModule));
            }
        } catch (...) {}
        return true;
    }

    static rt::Object* TryGetOwnPetDic(rt::Runtime& r, rt::Object* petStore) noexcept {
        if (!petStore) return nullptr;
        auto* cls = r.ClassOf(petStore);
        try {
            if (const auto* m = r.TryMethod(cls, "GetOwnPetDic", "@ref")) {
                if (auto* dic = r.Invoke(m, petStore)) return dic;
            }
        } catch (...) {}
        try {
            if (auto* f = r.TryField(cls, "ownPetDic", "@ref")) {
                if (auto* dic = r.Read<rt::Object*>(petStore, f)) return dic;
            }
        } catch (...) {}
        try {
            if (auto* f = r.TryField(cls, "petDic", "@ref")) {
                return r.Read<rt::Object*>(petStore, f);
            }
        } catch (...) {}
        return nullptr;
    }

    static rt::Object* TryLookupDictUInt64Ref(rt::Runtime& r, rt::Object* dict, std::uint64_t key,
                                              std::string_view outByRefType) noexcept {
        if (!dict || key == 0u) return nullptr;
        try {
            const auto* tryGet =
                r.TryMethod(r.ClassOf(dict), "TryGetValue", "System.Boolean", {"System.UInt64", outByRefType});
            if (!tryGet) return nullptr;
            auto k = key;
            rt::Object* found{};
            if (!r.Value<bool>(r.Invoke(tryGet, dict, {&k, &found}))) return nullptr;
            return found ? r.Keep(found) : nullptr;
        } catch (...) {
            return nullptr;
        }
    }

    static rt::Object* TryGetOwnedPetData(rt::Runtime& r, rt::Object* petStore, std::uint64_t petGuid) noexcept {
        if (!petStore || petGuid == 0u) return nullptr;
        if (auto* ownDic = TryGetOwnPetDic(r, petStore)) {
            if (const auto* tryGet = r.TryMethod(r.ClassOf(ownDic), "TryGetValue", "System.Boolean",
                                                 {"System.UInt64", "Lens.Gameplay.UI.PetData&"})) {
                try {
                    auto k = petGuid;
                    rt::Object* found{};
                    if (!r.Value<bool>(r.Invoke(tryGet, ownDic, {&k, &found}))) return nullptr;
                    return found ? r.Keep(found) : nullptr;
                } catch (...) {
                    return nullptr;
                }
            }
        }
        try {
            if (const auto* getPet =
                    r.TryMethod(r.ClassOf(petStore), "GetPet", kPetData, {"System.UInt64", "System.Boolean"})) {
                auto id = petGuid;
                bool isCreate = false;
                return r.Invoke(getPet, petStore, {&id, &isCreate});
            }
        } catch (...) {}
        return nullptr;
    }

    std::int32_t GetMaxFavorLevel(rt::Runtime& r) noexcept {
        if (maxFavorLevelCache_ > 0) return maxFavorLevelCache_;
        try {
            if (const auto* m = r.TryMethod(kFavorTable, "get_PetFavorLevelMax", "System.Int32", {}, true)) {
                const auto val = r.Value<std::int32_t>(r.Invoke(m));
                if (val > 0) {
                    maxFavorLevelCache_ = val;
                }
            }
        } catch (...) {}
        return maxFavorLevelCache_;
    }

    void ResetDailyFavor() noexcept {
        speciesFavorVal_.clear();
        speciesCappedToday_.clear();
        speciesByGuid_.clear();
        speciesSkipped_ = 0;
        learnedSpeciesFavorCap_ = 0;
        dailyMax_ = dailyFondleMax_ = fondleSource_ = 0;
        limitsLogged_ = false;
    }

    // Use the same daily boundary as RouteCapture. Once known, keep it across transient
    // read failures so a clock-source change cannot reset the species limits twice.
    bool CheckDailyRefresh(rt::Runtime& r, double gameTime) noexcept {
        bool crossed{};
        try {
            const auto now = r.Value<double>(r.Invoke(r.Method("Azur.Gameplay.Core.Misc.TimeUtility",
                "get_NowServer", "System.Double", {}, true)));
            if (std::isfinite(now) && now > 0) {
                if (now >= nextDailyRefresh_) {
                    // Consume a known boundary even if fetching its successor fails.
                    if (nextDailyRefresh_ > lastRefreshedBoundary_) {
                        lastRefreshedBoundary_ = nextDailyRefresh_;
                        crossed = true;
                    }
                    const auto next = r.Value<double>(r.Invoke(r.Method("Azur.Gameplay.Table.TDWorldFilterMarkTable",
                        "GetNextDailyRefreshTime", "System.Double", {}, true)));
                    if (next > now && next - now <= 86400.0) {
                        // On first acquisition, only reset fallback data that predates this server day.
                        if (!nextDailyRefresh_)
                            crossed = localDayObservedAt_ > 0 && localDayObservedAt_ < next - 86400.0;
                        nextDailyRefresh_ = next;
                    }
                }
                if (nextDailyRefresh_ > now) {
                    nextAccountCheckAt_ = std::min(nextAccountCheckAt_, gameTime + nextDailyRefresh_ - now);
                    return crossed;
                }
            }
        } catch (...) {}
        if (nextDailyRefresh_ > 0) return crossed;
        SYSTEMTIME local{};
        GetLocalTime(&local);
        const int date = local.wYear * 10000 + local.wMonth * 100 + local.wDay;
        if (localDate_ == date) return false;
        localDate_ = date;
        localDayObservedAt_ = static_cast<double>(std::time(nullptr));
        return true;
    }

    static std::int32_t FondleSource(rt::Runtime& r, rt::ClassInfo* cls) noexcept {
        try {
            auto* field = r.TryField(cls, "KIBO_CARESS_FAVOR_UP_SOURCE_TYPE", "System.Int32", true);
            if (!field) return 0;
            const auto source = r.Static<std::int32_t>(field);
            if (source > 0) return source;
            // Some builds only expose literal constants through managed reflection.
            return std::max(0, r.Value<std::int32_t>(r.FieldBox(nullptr, field)));
        } catch (...) { return 0; }
    }

    bool EnsureCaressLimitsInitialized(rt::Runtime& r, rt::Object* caressModule) noexcept {
        if (!caressModule) return false;
        try {
            auto* cls = r.ClassOf(caressModule);
            auto* fDaily = r.TryField(cls, "PET_FAVOR_UP_DAILY_MAX", "System.Int32");
            auto* fFondle = r.TryField(cls, "PET_FAVOR_UP_FONDLE_DAILY_MAX", "System.Int32");
            if (!fDaily || !fFondle) return false;
            auto daily = r.Read<std::int32_t>(caressModule, fDaily);
            auto fondle = r.Read<std::int32_t>(caressModule, fFondle);
            if (daily <= 0 || fondle <= 0) {
                if (const auto* initMethod = r.TryMethod(cls, "InitializeCaressData", "System.Void")) {
                    r.Invoke(initMethod, caressModule);
                }
                daily = r.Read<std::int32_t>(caressModule, fDaily);
                fondle = r.Read<std::int32_t>(caressModule, fFondle);
            }
            if (!fondleSource_) {
                fondleSource_ = FondleSource(r, cls);
                if (fondleSource_ > 0) limitsLogged_ = false;
            }
            if (daily <= 0 || fondle <= 0) return false;
            dailyMax_ = daily;
            dailyFondleMax_ = fondle;
            return true;
        } catch (...) {
            return false;
        }
    }

    static std::int32_t Species(rt::Runtime& r, rt::Object* pet) noexcept {
        try {
            if (auto* field = r.TryField(r.ClassOf(pet), "configId", "System.Int32"))
                return r.Read<std::int32_t>(pet, field);
        } catch (...) {}
        return 0;
    }

    bool CurrentFavorDay(double sync) const noexcept {
        if (!(sync > 0)) return false;
        if (lastRefreshedBoundary_ > 0 && nextDailyRefresh_ == lastRefreshedBoundary_)
            return sync >= lastRefreshedBoundary_ && sync < lastRefreshedBoundary_ + 86400.0;
        if (nextDailyRefresh_ > 0)
            return sync >= nextDailyRefresh_ - 86400.0 && sync < nextDailyRefresh_;
        if (sync > static_cast<double>(std::time(nullptr))) return false;
        const auto stamp = static_cast<std::time_t>(sync);
        std::tm local{};
        return localtime_s(&local, &stamp) == 0 &&
               (local.tm_year + 1900) * 10000 + (local.tm_mon + 1) * 100 + local.tm_mday == localDate_;
    }

    void SyncDailyFavor(rt::Runtime& r, const std::vector<rt::Object*>& pets, std::int32_t capSample = 0) {
        if (fondleSource_ <= 0) return;  // Never count unrelated sources or guess an enum ordinal.
        auto* cls = r.TryClass(kPetData);
        if (!cls) return;
        auto* sync = r.TryField(cls, "dailyFavorCountSyncTime", "System.Double");
        auto* config = r.TryField(cls, "configId", "System.Int32");
        const auto* getInfo = r.TryMethod(cls, "GetDailyFavorInfo", kDailyFavorInfo, {"System.Int32"});
        auto* infoCls = r.TryClass(kDailyFavorInfo);
        if (!sync || !config || !getInfo || !infoCls) return;
        const auto* source = r.TryMethod(infoCls, "get_sourceType", "System.UInt32");
        const auto* value = r.TryMethod(infoCls, "get_favorVal", "System.UInt32");
        if (!source || !value) return;

        // GetDailyFavorInfo indexes dailyFavorInfoList by source. Sum all owned pets before
        // filtering by scope, even if the pet that earned the favor is no longer stationed.
        std::unordered_map<std::int32_t, std::uint64_t> totals;
        bool complete = true;
        for (auto* pet : pets) {
            if (!pet) continue;
            try {
                if (!CurrentFavorDay(r.Read<double>(pet, sync))) continue;
                const auto species = r.Read<std::int32_t>(pet, config);
                // PetData can update before the callback. Don't import a pending gain twice.
                if (species <= 0 || (inFlight_ && inFlight_->species == species)) continue;
                auto type = fondleSource_;
                auto* info = r.Invoke(getInfo, pet, {&type});
                if (info && r.Value<std::uint32_t>(r.Invoke(source, info)) == static_cast<std::uint32_t>(type))
                    totals[species] += r.Value<std::uint32_t>(r.Invoke(value, info));
            } catch (...) { complete = false; }
        }
        for (const auto& [species, total] : totals) {
            auto& recorded = speciesFavorVal_[species];
            recorded = std::max(recorded, total);
            if (recorded > learnedSpeciesFavorCap_) learnedSpeciesFavorCap_ = 0;
        }
        // A partial session after reload is not a common limit. Require a matching game snapshot.
        if (capSample > 0 && complete && !learnedSpeciesFavorCap_) {
            const auto it = totals.find(capSample);
            if (it != totals.end() && it->second > 0 &&
                std::none_of(speciesFavorVal_.begin(), speciesFavorVal_.end(),
                             [&](const auto& entry) { return entry.second > it->second; }))
                learnedSpeciesFavorCap_ = it->second;
        }
    }

    bool Capped(std::int32_t species) const {
        // Neither a single pet's invalid count nor PET_FAVOR_UP_FONDLE_DAILY_MAX proves a
        // shared species limit. Only extrapolate a positive total seen at the exact server error.
        if (speciesCappedToday_.contains(species)) return true;
        const auto it = speciesFavorVal_.find(species);
        return learnedSpeciesFavorCap_ && it != speciesFavorVal_.end() && it->second >= learnedSpeciesFavorCap_;
    }

    void CapSpecies(std::int32_t species, std::uint64_t current, bool confirmed) {
        if (confirmed) speciesCappedToday_.insert(species);
        const auto same = [&](std::uint64_t guid) {
            const auto it = speciesByGuid_.find(guid);
            return it != speciesByGuid_.end() && it->second == species;
        };
        std::unordered_set<std::uint64_t> skipped;
        std::erase_if(queue_, [&](const QueueItem& item) {
            if (!same(item.petGuid)) return false;
            skipped.insert(item.petGuid);
            return true;
        });
        std::erase_if(nextRoundCandidates_, [&](std::uint64_t guid) {
            if (!same(guid)) return false;
            skipped.insert(guid);
            return true;
        });
        skipped.erase(current);
        speciesSkipped_ += static_cast<std::uint32_t>(skipped.size());
        consecutiveErrors_ = 0;
    }

    bool IsPetEligible(rt::Runtime& r, rt::Object* petData, rt::Object* caressModule, bool caressLimitsReady,
                       std::int32_t maxFavorLv, const Settings& settings, std::uint64_t petGuid,
                       double now, std::int32_t knownSpecies = -1) const noexcept {
        if (!petData || petGuid == 0u) return false;
        if (settings.skipCappedSameSpecies) {
            const auto species = knownSpecies >= 0 ? knownSpecies : Species(r, petData);
            if (species > 0 && Capped(species)) return false;
        }
        if (const auto it = petCooldown_.find(petGuid); it != petCooldown_.end() && it->second > now) {
            return false;
        }
        try {
            if (settings.skipMaxFavorLevel != 0 && maxFavorLv > 0) {
                if (auto* fLv = r.TryField(r.ClassOf(petData), "favorLv", "System.UInt32")) {
                    const auto lv = r.Read<std::uint32_t>(petData, fLv);
                    if (lv >= static_cast<std::uint32_t>(maxFavorLv)) {
                        return false;
                    }
                }
            }
            if (caressModule && caressLimitsReady) {
                if (const auto* check = r.TryMethod(r.ClassOf(caressModule), "IsDailyFavorCountValid",
                                                    "System.Boolean", {kPetData})) {
                    return r.Value<bool>(r.Invoke(check, caressModule, {petData}));
                }
            }
            return true;
        } catch (...) {
            return false;
        }
    }

    static void CollectUInt64Field(rt::Runtime& r, rt::Object* owner, std::string_view fieldName,
                                   std::unordered_set<std::uint64_t>& out) noexcept {
        if (!owner) return;
        try {
            if (auto* f = r.TryField(r.ClassOf(owner), fieldName, "@ref")) {
                if (auto* col = r.Read<rt::Object*>(owner, f)) {
                    for (const auto guid : r.UInt64s(col, 4096u)) {
                        if (guid > 0u) out.insert(guid);
                    }
                }
            }
        } catch (...) {}
    }

    bool IsHomeStationedWorkStatus(std::int32_t status) const noexcept {
        return (workHomeRest_ && status == *workHomeRest_) ||
               (workHomeWork_ && status == *workHomeWork_) ||
               (workFieldWork_ && status == *workFieldWork_) ||
               (workRanchWork_ && status == *workRanchWork_) ||
               (workCenter_ && status == *workCenter_);
    }

    std::unordered_set<std::uint64_t> CollectFormationGuids(rt::Runtime& r) const noexcept {
        std::unordered_set<std::uint64_t> out;
        try {
            if (const auto* getFmtMgr = r.TryMethod(kWorld, "get_formationMgr", kFormationMgr, {}, true)) {
                if (auto* fmtMgr = r.Invoke(getFmtMgr)) {
                    auto* fmtCls = r.ClassOf(fmtMgr);
                    const auto* getCurType = r.TryMethod(fmtCls, "GetCurFormationType", "System.UInt32");
                    const auto* getGroup =
                        r.TryMethod(fmtCls, "GetFormationGroupByType", kFormationGroup, {"System.UInt32"});
                    if (getCurType && getGroup) {
                        auto fmtType = r.Value<std::uint32_t>(r.Invoke(getCurType, fmtMgr));
                        if (auto* group = r.Invoke(getGroup, fmtMgr, {&fmtType})) {
                            if (const auto* getCurFmt =
                                    r.TryMethod(r.ClassOf(group), "GetCurUseFormation", kFormation)) {
                                if (auto* fmt = r.Invoke(getCurFmt, group)) {
                                    CollectUInt64Field(r, fmt, "petData", out);
                                }
                            }
                        }
                    }
                }
            }
        } catch (...) {}

        if (out.empty()) {
            try {
                if (const auto* getPetMgr = r.TryMethod(kWorld, "get_petMgr", kPetMgr, {}, true)) {
                    if (auto* petMgr = r.Invoke(getPetMgr)) {
                        if (const auto* getCur =
                                r.TryMethod(r.ClassOf(petMgr), "GetCurEquippedPetGuid", "System.UInt64")) {
                            const auto guid = r.Value<std::uint64_t>(r.Invoke(getCur, petMgr));
                            if (guid > 0u) out.insert(guid);
                        }
                    }
                }
            } catch (...) {}
        }
        return out;
    }

    std::unordered_set<std::uint64_t> CollectShowPetGuids(rt::Runtime& r, rt::Object* showPetModule,
                                                          rt::Object* homeStore) const noexcept {
        std::unordered_set<std::uint64_t> out;
        if (showPetModule) {
            try {
                if (auto* f = r.TryField(r.ClassOf(showPetModule), "m_LoadedShowPetGuid", "@ref")) {
                    if (auto* dic = r.Read<rt::Object*>(showPetModule, f)) {
                        for (const auto guid : r.UInt64s(dic, 256u)) {
                            if (guid > 0u) out.insert(guid);
                        }
                    }
                }
            } catch (...) {}

            try {
                if (auto* f = r.TryField(r.ClassOf(showPetModule), "m_ShowPets", "@ref")) {
                    if (auto* outerDic = r.Read<rt::Object*>(showPetModule, f)) {
                        for (auto* innerDic : r.Items(outerDic, 256u)) {
                            if (!innerDic) continue;
                            try {
                                for (auto* keyObj : r.Keys(innerDic, 256u)) {
                                    if (!keyObj) continue;
                                    const auto guid = r.Value<std::uint64_t>(keyObj);
                                    if (guid > 0u) out.insert(guid);
                                }
                            } catch (...) {}
                        }
                    }
                }
            } catch (...) {}
        }

        if (homeStore) {
            try {
                if (auto* f = r.TryField(r.ClassOf(homeStore), "m_builds", "@ref")) {
                    if (auto* builds = r.Read<rt::Object*>(homeStore, f)) {
                        for (auto* build : r.Items(builds, 2048u)) {
                            if (!build) continue;
                            try {
                                if (auto* sf = r.TryField(r.ClassOf(build), "showPetGuid", "System.UInt64")) {
                                    const auto guid = r.Read<std::uint64_t>(build, sf);
                                    if (guid > 0u) out.insert(guid);
                                }
                            } catch (...) {}
                        }
                    }
                }
            } catch (...) {}
        }
        return out;
    }

    std::unordered_set<std::uint64_t> CollectHomeStationedGuids(rt::Runtime& r, rt::Object* homeStore,
                                                                rt::Object* petModule) const noexcept {
        std::unordered_set<std::uint64_t> out;

        // 1. HomeModule_Pet live homePets + ranchPets + wait queue + AOI lists.
        if (petModule) {
            try {
                if (const auto* getHomePets = r.TryMethod(r.ClassOf(petModule), "get_homePets", "@ref")) {
                    if (auto* dic = r.Invoke(getHomePets, petModule)) {
                        for (auto* keyObj : r.Keys(dic, 2048u)) {
                            if (!keyObj) continue;
                            const auto guid = r.Value<std::uint64_t>(keyObj);
                            if (guid > 0u) out.insert(guid);
                        }
                    }
                }
            } catch (...) {}

            for (const char* field : {"ranchPets", "m_WaitPetQueue", "m_AOITargetPets", "m_AOIFieldWorkers",
                                      "m_AOIStationedPets", "m_AOIBuildIdlePets", "m_AOIRanchIdlePets"}) {
                CollectUInt64Field(r, petModule, field, out);
            }
        }

        // 2. HomeStore: ranchs, m_builds, and Home Hub stationed pets (full homestead, non-AOI-limited).
        if (homeStore) {
            auto* storeCls = r.ClassOf(homeStore);

            // Ranch data (harvestPetGuid + productPets[*].petGuid).
            try {
                rt::Object* ranchDic = nullptr;
                if (const auto* getRanch = r.TryMethod(storeCls, "get_HomeRanchDataDic", "@ref")) {
                    ranchDic = r.Invoke(getRanch, homeStore);
                }
                if (!ranchDic) {
                    if (auto* f = r.TryField(storeCls, "ranchs", "@ref")) {
                        ranchDic = r.Read<rt::Object*>(homeStore, f);
                    }
                }
                if (ranchDic) {
                    for (auto* ranch : r.Items(ranchDic, 256u)) {
                        if (!ranch) continue;
                        try {
                            auto* rCls = r.ClassOf(ranch);
                            if (auto* hf = r.TryField(rCls, "harvestPetGuid", "System.UInt64")) {
                                const auto guid = r.Read<std::uint64_t>(ranch, hf);
                                if (guid > 0u) out.insert(guid);
                            }
                            if (auto* pf = r.TryField(rCls, "productPets", "@ref")) {
                                if (auto* prodDic = r.Read<rt::Object*>(ranch, pf)) {
                                    for (auto* info : r.Items(prodDic, 256u)) {
                                        if (!info) continue;
                                        try {
                                            if (auto* pg = r.TryField(r.ClassOf(info), "petGuid", "System.UInt64")) {
                                                const auto guid = r.Read<std::uint64_t>(info, pg);
                                                if (guid > 0u) out.insert(guid);
                                            }
                                        } catch (...) {}
                                    }
                                }
                            }
                        } catch (...) {}
                    }
                }
            } catch (...) {}

            // Home buildings (petGuid + stationedPetGuidList).
            try {
                if (auto* f = r.TryField(storeCls, "m_builds", "@ref")) {
                    if (auto* builds = r.Read<rt::Object*>(homeStore, f)) {
                        for (auto* build : r.Items(builds, 2048u)) {
                            if (!build) continue;
                            try {
                                auto* bCls = r.ClassOf(build);
                                if (auto* pf = r.TryField(bCls, "petGuid", "System.UInt64")) {
                                    const auto guid = r.Read<std::uint64_t>(build, pf);
                                    if (guid > 0u) out.insert(guid);
                                }
                                CollectUInt64Field(r, build, "stationedPetGuidList", out);
                            } catch (...) {}
                        }
                    }
                }
            } catch (...) {}

            // Home hub stationed pet list.
            try {
                rt::Object* hubList = nullptr;
                if (const auto* getHub = r.TryMethod(storeCls, "GetHomeHubStationedPetGuidList", "@ref")) {
                    hubList = r.Invoke(getHub, homeStore);
                }
                if (!hubList) {
                    if (auto* f = r.TryField(storeCls, "m_homeHubStationedPetGuidList", "@ref")) {
                        hubList = r.Read<rt::Object*>(homeStore, f);
                    }
                }
                if (hubList) {
                    for (const auto guid : r.UInt64s(hubList, 1024u)) {
                        if (guid > 0u) out.insert(guid);
                    }
                }
            } catch (...) {}
        }

        return out;
    }

    static std::unordered_set<std::uint64_t> CollectNearbyInteractGuids(rt::Runtime& r,
                                                                        rt::Object* caressModule) noexcept {
        std::unordered_set<std::uint64_t> out;
        if (!caressModule) return out;
        try {
            if (auto* f = r.TryField(r.ClassOf(caressModule), "m_petGuid2WorldInteractDic", "@ref")) {
                if (auto* dic = r.Read<rt::Object*>(caressModule, f)) {
                    for (auto* keyObj : r.Keys(dic, 1024u)) {
                        if (!keyObj) continue;
                        const auto guid = r.Value<std::uint64_t>(keyObj);
                        if (guid > 0u) out.insert(guid);
                    }
                }
            }
        } catch (...) {}
        return out;
    }

    // Collects all in-scope owned pet GUIDs ordered by visual priority (nearby interactable Kibos first).
    std::vector<std::uint64_t> CollectScopeTargets(rt::Runtime& r, rt::Object* petStore, rt::Object* homeStore,
                                                   rt::Object* petModule, rt::Object* caressModule,
                                                   rt::Object* showPetModule, const Settings& settings,
                                                   std::uint32_t& outEligibleCount, double now) {
        outEligibleCount = 0u;
        auto* ownDic = TryGetOwnPetDic(r, petStore);
        if (!ownDic) return {};

        const auto formationGuids =
            (settings.includeFormationPets != 0 || settings.includeHomeStationed != 0)
                ? CollectFormationGuids(r)
                : std::unordered_set<std::uint64_t>{};
        const auto showPetGuids =
            (settings.includeShowPets != 0 || settings.includeHomeStationed != 0)
                ? CollectShowPetGuids(r, showPetModule, homeStore)
                : std::unordered_set<std::uint64_t>{};
        const auto stationedGuids =
            (settings.includeHomeStationed != 0)
                ? CollectHomeStationedGuids(r, homeStore, petModule)
                : std::unordered_set<std::uint64_t>{};
        const auto nearbyGuids = CollectNearbyInteractGuids(r, caressModule);

        const bool caressLimitsReady = EnsureCaressLimitsInitialized(r, caressModule);
        const auto maxFavorLv = GetMaxFavorLevel(r);

        std::vector<std::uint64_t> nearbyEligible;
        std::vector<std::uint64_t> homeEligible;
        std::vector<std::uint64_t> boxEligible;
        std::uint32_t totalInScope{};

        auto* petCls = r.TryClass(kPetData);
        auto* fGuid = petCls ? r.TryField(petCls, "guid", "System.UInt64") : nullptr;
        auto* fConfigId = petCls ? r.TryField(petCls, "configId", "System.Int32") : nullptr;
        auto* fWorkStatus = petCls ? r.TryField(petCls, "workStatus", kWorkStatusEnum) : nullptr;
        auto* fWorkBuild = petCls ? r.TryField(petCls, "workBuild", "System.UInt32") : nullptr;
        auto* fShowBuild = petCls ? r.TryField(petCls, "showBuildGuid", "System.UInt32") : nullptr;
        const auto* mInHub = petCls ? r.TryMethod(petCls, "GetIsInHomeHub", "System.Boolean") : nullptr;

        const auto pets = r.Items(ownDic, 16384u);
        if (settings.skipCappedSameSpecies) SyncDailyFavor(r, pets);
        for (auto* petData : pets) {
            if (!petData) continue;
            try {
                std::uint64_t guid = 0u;
                if (fGuid) {
                    guid = r.Read<std::uint64_t>(petData, fGuid);
                } else if (const auto* mGuid = r.TryMethod(r.ClassOf(petData), "PetGuid", "System.UInt64")) {
                    guid = r.Value<std::uint64_t>(r.Invoke(mGuid, petData));
                }
                if (guid == 0u) continue;

                const bool isFormation = formationGuids.contains(guid);
                bool isShow = showPetGuids.contains(guid);
                if (!isShow && fShowBuild) {
                    isShow = r.Read<std::uint32_t>(petData, fShowBuild) > 0u;
                }

                bool isStationed = stationedGuids.contains(guid);
                if (!isStationed && settings.includeHomeStationed != 0) {
                    if (fWorkBuild && r.Read<std::uint32_t>(petData, fWorkBuild) > 0u) {
                        isStationed = true;
                    } else if (fWorkStatus &&
                               IsHomeStationedWorkStatus(r.Read<std::int32_t>(petData, fWorkStatus))) {
                        isStationed = true;
                    } else if (mInHub && r.Value<bool>(r.Invoke(mInHub, petData))) {
                        isStationed = true;
                    } else if (nearbyGuids.contains(guid) && !isFormation && !isShow) {
                        isStationed = true;
                    }
                }

                const bool inHomeScope =
                    (settings.includeHomeStationed != 0 && isStationed) ||
                    (settings.includeFormationPets != 0 && isFormation) ||
                    (settings.includeShowPets != 0 && isShow);
                const bool inScope = inHomeScope || (settings.includeAllOwnedPets != 0);
                if (!inScope) continue;

                const auto species = fConfigId ? r.Read<std::int32_t>(petData, fConfigId) : Species(r, petData);
                if (species > 0) speciesByGuid_[guid] = species;
                ++totalInScope;

                if (IsPetEligible(r, petData, caressModule, caressLimitsReady, maxFavorLv, settings, guid, now, species)) {
                    ++outEligibleCount;
                    if (nearbyGuids.contains(guid)) {
                        nearbyEligible.push_back(guid);
                    } else if (inHomeScope) {
                        homeEligible.push_back(guid);
                    } else {
                        boxEligible.push_back(guid);
                    }
                }
            } catch (...) {
                continue;
            }
        }

        cachedTotalScopeCount_ = totalInScope;

        std::vector<std::uint64_t> ordered;
        ordered.reserve(nearbyEligible.size() + homeEligible.size() + boxEligible.size());
        ordered.insert(ordered.end(), nearbyEligible.begin(), nearbyEligible.end());
        ordered.insert(ordered.end(), homeEligible.begin(), homeEligible.end());
        ordered.insert(ordered.end(), boxEligible.begin(), boxEligible.end());
        return ordered;
    }

    TargetCounts CountTargets(rt::Runtime& r, rt::Object* petStore, rt::Object* homeStore, rt::Object* petModule,
                              rt::Object* caressModule, rt::Object* showPetModule, const Settings& settings,
                              double now) {
        std::uint32_t eligible = 0u;
        static_cast<void>(
            CollectScopeTargets(r, petStore, homeStore, petModule, caressModule, showPetModule, settings, eligible, now));
        return {eligible, cachedTotalScopeCount_};
    }

    void HandleInterceptedCaresses(rt::Runtime& r, rt::Object* petStore, rt::Object* homeStore, rt::Object* petModule,
                                   rt::Object* caressModule, rt::Object* showPetModule, const Settings& settings,
                                   const std::vector<InterceptedCaress>& intercepted, double now,
                                   std::string& outWarning) {
        bool wantAll = false;
        std::uint64_t priorityGuid = 0u;
        for (const auto& req : intercepted) {
            if (req.petAll) wantAll = true;
            if (req.petGuid != 0u && priorityGuid == 0u) priorityGuid = req.petGuid;
        }

        if (wantAll) {
            if (!sweepActive_) {
                StartSweep(r, petStore, homeStore, petModule, caressModule, showPetModule, settings, priorityGuid, true,
                           now, outWarning);
            } else if (priorityGuid != 0u) {
                PromoteOrEnqueuePet(r, petStore, caressModule, settings, priorityGuid, true, now);
            }
            return;
        }

        // Single-pet intercept (skip animation, pet only the targeted Kibo).
        if (priorityGuid == 0u) return;
        if (!sweepActive_) {
            StartSinglePetSweep(r, petStore, caressModule, settings, priorityGuid, now);
        } else {
            PromoteOrEnqueuePet(r, petStore, caressModule, settings, priorityGuid, true, now);
        }
    }

    void PromoteOrEnqueuePet(rt::Runtime& r, rt::Object* petStore, rt::Object* caressModule, const Settings& settings,
                             std::uint64_t petGuid, bool forceRecordCount, double now) {
        if (petGuid == 0u) return;
        if (inFlight_ && inFlight_->petGuid == petGuid) return;
        for (auto it = queue_.begin(); it != queue_.end(); ++it) {
            if (it->petGuid == petGuid) {
                const auto item = QueueItem{petGuid, it->forceRecordCount || forceRecordCount};
                queue_.erase(it);
                queue_.push_front(item);
                return;
            }
        }
        auto* petData = TryGetOwnedPetData(r, petStore, petGuid);
        if (!petData) return;
        const bool limitsReady = EnsureCaressLimitsInitialized(r, caressModule);
        const auto maxLv = GetMaxFavorLevel(r);
        if (IsPetEligible(r, petData, caressModule, limitsReady, maxLv, settings, petGuid, now)) {
            queue_.push_front({petGuid, forceRecordCount});
        } else if (forceRecordCount && settings.recordCaressCount != 0) {
            // Even when favor-capped, honor native F caress count recording for dailies/achievements.
            SendRecordCaressCount(r, caressModule, petGuid);
        }
    }

    void StartSinglePetSweep(rt::Runtime& r, rt::Object* petStore, rt::Object* caressModule, const Settings& settings,
                             std::uint64_t petGuid, double now) {
        auto* petData = TryGetOwnedPetData(r, petStore, petGuid);
        const bool limitsReady = EnsureCaressLimitsInitialized(r, caressModule);
        if (settings.skipCappedSameSpecies) {
            if (auto* ownDic = TryGetOwnPetDic(r, petStore)) SyncDailyFavor(r, r.Items(ownDic, 16384u));
        }
        const auto maxLv = GetMaxFavorLevel(r);
        speciesSkipped_ = 0;
        if (!petData || !IsPetEligible(r, petData, caressModule, limitsReady, maxLv, settings, petGuid, now)) {
            if (settings.recordCaressCount != 0) {
                SendRecordCaressCount(r, caressModule, petGuid);
            }
            hasLastResult_ = true;
            lastPetCount_ = 0u;
            lastFavorExp_ = 0u;
            lastFavorLv_ = 0u;
            return;
        }
        BeginSweepSession({{petGuid, true}}, true, now);
    }

    void StartSweep(rt::Runtime& r, rt::Object* petStore, rt::Object* homeStore, rt::Object* petModule,
                    rt::Object* caressModule, rt::Object* showPetModule, const Settings& settings,
                    std::uint64_t priorityGuid, bool updateResultWhenEmpty, double now, std::string& outWarning) {
        if (!enumsBound_) {
            BindEnums(r);
            if (!enumsBound_) {
                outWarning = "CSProtoPetCaress protocol identifiers unavailable on this build";
                return;
            }
        }

        std::uint32_t eligible = 0u;
        auto targets = CollectScopeTargets(r, petStore, homeStore, petModule, caressModule, showPetModule, settings,
                                           eligible, now);
        cachedEligibleCount_ = eligible;

        std::vector<QueueItem> items;
        items.reserve(targets.size() + 1u);

        bool priorityAdded = false;
        if (priorityGuid != 0u) {
            auto* petData = TryGetOwnedPetData(r, petStore, priorityGuid);
            const bool limitsReady = EnsureCaressLimitsInitialized(r, caressModule);
            const auto maxLv = GetMaxFavorLevel(r);
            if (petData && IsPetEligible(r, petData, caressModule, limitsReady, maxLv, settings, priorityGuid, now)) {
                items.push_back({priorityGuid, true});
                priorityAdded = true;
            } else if (settings.recordCaressCount != 0) {
                // Targeted pet is already favor-capped; still record caress count for daily quests.
                SendRecordCaressCount(r, caressModule, priorityGuid);
            }
        }

        for (const auto guid : targets) {
            if (priorityAdded && guid == priorityGuid) continue;
            items.push_back({guid, false});
        }

        if (items.empty()) {
            speciesSkipped_ = 0;
            if (updateResultWhenEmpty || !hasLastResult_) {
                hasLastResult_ = true;
                lastPetCount_ = 0u;
                lastFavorExp_ = 0u;
                lastFavorLv_ = 0u;
            }
            return;
        }

        BeginSweepSession(items, updateResultWhenEmpty, now);
    }

    void BeginSweepSession(const std::vector<QueueItem>& items, bool updateResultWhenEmpty, double now) {
        queue_.clear();
        for (const auto& item : items) {
            queue_.push_back(item);
        }
        nextRoundCandidates_.clear();
        sweepActive_ = true;
        sweepUpdateResultWhenEmpty_ = updateResultWhenEmpty;
        currentRound_ = 1u;
        speciesSkipped_ = 0;
        sessionPetCount_ = 0u;
        sessionFavorExp_ = 0u;
        sessionFavorLv_ = 0u;
        consecutiveErrors_ = 0u;
        nextDispatchAt_ = now;
        roundSettleUntil_ = 0.0;
    }

    void StepSweep(rt::Runtime& r, rt::Object* petStore, rt::Object* caressModule, const Settings& settings, double now,
                   std::string& outWarning) {
        if (inFlight_) return;
        if (IsNetReconnecting(r)) return;

        if (!queue_.empty()) {
            if (now < nextDispatchAt_) return;

            const bool limitsReady = EnsureCaressLimitsInitialized(r, caressModule);
            const auto maxLv = GetMaxFavorLevel(r);

            while (!queue_.empty()) {
                const auto item = queue_.front();
                queue_.pop_front();

                auto* petData = TryGetOwnedPetData(r, petStore, item.petGuid);
                if (!petData ||
                    !IsPetEligible(r, petData, caressModule, limitsReady, maxLv, settings, item.petGuid, now)) {
                    if (item.forceRecordCount && settings.recordCaressCount != 0) {
                        SendRecordCaressCount(r, caressModule, item.petGuid);
                    }
                    continue;
                }

                const auto species = Species(r, petData);
                if (species > 0) speciesByGuid_[item.petGuid] = species;
                bool belowMax{false};
                if (maxLv > 0) {
                    if (auto* field = r.TryField(r.ClassOf(petData), "favorLv", "System.UInt32"))
                        belowMax = r.Read<std::uint32_t>(petData, field) < static_cast<std::uint32_t>(maxLv);
                }
                if (SendPetCaress(r, item.petGuid, item.forceRecordCount, now, outWarning)) {
                    inFlight_->species = species;
                    inFlight_->account = account_;
                    inFlight_->day = day_;
                    inFlight_->belowMax = belowMax;
                    nextDispatchAt_ = now + kDispatchIntervalSeconds;
                    return;
                }
            }
        }

        // Queue is empty and nothing is in flight; check if another round should run.
        if (settings.petUntilDailyCap != 0 && !nextRoundCandidates_.empty() && currentRound_ < kMaxRounds) {
            if (roundSettleUntil_ <= 0.0) {
                roundSettleUntil_ = now + kRoundSettleSeconds;
                return;
            }
            if (now < roundSettleUntil_) return;
            roundSettleUntil_ = 0.0;

            const bool limitsReady = EnsureCaressLimitsInitialized(r, caressModule);
            const auto maxLv = GetMaxFavorLevel(r);

            std::vector<std::uint64_t> candidates;
            candidates.swap(nextRoundCandidates_);
            std::unordered_set<std::uint64_t> seen;
            for (const auto guid : candidates) {
                if (guid == 0u || !seen.insert(guid).second) continue;
                auto* petData = TryGetOwnedPetData(r, petStore, guid);
                if (petData && IsPetEligible(r, petData, caressModule, limitsReady, maxLv, settings, guid, now)) {
                    queue_.push_back({guid, false});
                }
            }

            if (!queue_.empty()) {
                ++currentRound_;
                nextDispatchAt_ = now;
                return;
            }
        }

        FinishSweep();
    }

    bool SendPetCaress(rt::Runtime& r, std::uint64_t petGuid, bool forceRecordCount, double now,
                       std::string& outWarning) {
        if (!enumsBound_ || !protoPetCaress_ || !netChannelMain_) {
            outWarning = "CSProtoPetCaress protocol identifiers unavailable";
            return false;
        }
        try {
            const auto* sendMethod = r.TryMethod(
                kNetMgr, "SendMessage", "System.Void",
                {kProtoId, kExtensible, kNetCallback, "System.Boolean", kNetChannel}, true);
            if (!sendMethod) {
                outWarning = "NetManager.SendMessage unavailable on this build";
                return false;
            }

            auto* msg = r.New(kCSUint64, true);
            auto guidArg = petGuid;
            r.Invoke(r.Method(kCSUint64, "set_u64", "System.Void", {"System.UInt64"}), msg, {&guidArg});

            auto task = std::make_unique<InFlightTask>();
            task->petGuid = petGuid;
            task->forceRecordCount = forceRecordCount;
            task->sentAt = now;
            task->inbox.Create(r, kNetCallback);
            auto* cb = task->inbox.Callback(r);

            auto proto = *protoPetCaress_;
            bool isMask = false;
            auto channel = *netChannelMain_;

            inFlight_ = std::move(task);
            try {
                r.Invoke(sendMethod, nullptr, {&proto, msg, cb, &isMask, &channel});
            } catch (...) {
                if (inFlight_) {
                    inFlight_->inbox.Reset(r);
                    inFlight_.reset();
                }
                petCooldown_[petGuid] = now + kErrorCooldownSeconds;
                ++consecutiveErrors_;
                if (consecutiveErrors_ >= kMaxConsecutiveErrors) {
                    queue_.clear();
                    nextRoundCandidates_.clear();
                }
                throw;
            }
            return true;
        } catch (const std::exception& e) {
            outWarning = e.what();
            return false;
        } catch (...) {
            outWarning = "Failed to send CSProtoPetCaress";
            return false;
        }
    }

    void PollInFlight(rt::Runtime& r, rt::Object* homeMgr, rt::Object* petModule, rt::Object* caressModule,
                      const Settings& settings, bool inHome, double now, std::string& capLog) {
        if (!inFlight_) return;
        if (inFlight_->account != account_ || inFlight_->day != day_) {
            inFlight_->inbox.Reset(r);
            inFlight_.reset();
            return;
        }

        std::optional<rt::Reply> reply;
        try {
            reply = inFlight_->inbox.Poll(r);
        } catch (...) {
            inFlight_->inbox.Reset(r);
            petCooldown_[inFlight_->petGuid] = now + kErrorCooldownSeconds;
            inFlight_.reset();
            return;
        }

        if (!reply) {
            if (now - inFlight_->sentAt > kReplyTimeoutSeconds) {
                petCooldown_[inFlight_->petGuid] = now + kErrorCooldownSeconds;
                inFlight_->inbox.Reset(r);
                inFlight_.reset();
                ++consecutiveErrors_;
                if (consecutiveErrors_ >= kMaxConsecutiveErrors) {
                    queue_.clear();
                    nextRoundCandidates_.clear();
                }
            }
            return;
        }

        const std::uint64_t petGuid = inFlight_->petGuid;
        const bool forceRecord = inFlight_->forceRecordCount;
        const auto species = inFlight_->species;
        const bool trackSpecies = settings.skipCappedSameSpecies && species > 0;
        const bool belowMax = inFlight_->belowMax;
        const auto cap = [&](const char* reason, bool confirmed) {
            CapSpecies(species, petGuid, confirmed);
            capLog = "Kibo Care: daily cap for species " + std::to_string(species) +
                     ", reply code=" + std::to_string(reply->code) + ", reason=" + reason +
                     ", favorVal=" + std::to_string(speciesFavorVal_[species]) +
                     ", fondleMax=" + std::to_string(dailyFondleMax_) +
                     ", learnedCap=" + std::to_string(learnedSpeciesFavorCap_);
        };
        inFlight_->inbox.Reset(r);
        inFlight_.reset();

        if (reply->code == 0) {
            consecutiveErrors_ = 0u;
            std::uint32_t favorExpAdd = 0u;
            std::uint32_t favorLvAdd = 0u;
            const bool parsed = ReadFavorAddPayload(r, reply->payload, favorExpAdd, favorLvAdd);

            if (favorExpAdd > 0u || favorLvAdd > 0u) {
                ++sessionPetCount_;
                sessionFavorExp_ += favorExpAdd;
                sessionFavorLv_ += favorLvAdd;

                if (settings.recordCaressCount != 0) {
                    SendRecordCaressCount(r, caressModule, petGuid);
                }
                if (settings.showNativeHud != 0 && inHome && favorExpAdd > 0u) {
                    TryShowFavorHud(r, homeMgr, petModule, caressModule, petGuid, favorExpAdd);
                }
                if (settings.petUntilDailyCap != 0) {
                    nextRoundCandidates_.push_back(petGuid);
                }
                if (species > 0) {
                    const auto total = speciesFavorVal_[species] += favorExpAdd;
                    if (total > learnedSpeciesFavorCap_) learnedSpeciesFavorCap_ = 0;
                    if (trackSpecies && Capped(species)) cap("learned favor limit", false);
                }
            } else {
                if (parsed && trackSpecies && belowMax) cap("zero favor gain", true);
                // Server accepted request with zero favor gain (daily cap or max level reached).
                petCooldown_[petGuid] = now + kCappedCooldownSeconds;
                if (forceRecord && settings.recordCaressCount != 0) {
                    SendRecordCaressCount(r, caressModule, petGuid);
                }
            }
        } else if (trackSpecies && errPetFavorDailyValLimit_ && reply->code == *errPetFavorDailyValLimit_) {
            if (!learnedSpeciesFavorCap_ && fondleSource_ > 0) {
                try {
                    auto* store = TryGetPetStore(r, homeMgr, petModule);
                    if (auto* pets = store ? TryGetOwnPetDic(r, store) : nullptr)
                        SyncDailyFavor(r, r.Items(pets, 16384u), species);
                } catch (...) {}  // Optional inference must never suppress the confirmed species cap.
            }
            cap("ErrCodePetFavorDailyValLimit", true);
        } else {
            petCooldown_[petGuid] = now + kErrorCooldownSeconds;
            ++consecutiveErrors_;
            if (consecutiveErrors_ >= kMaxConsecutiveErrors && sessionPetCount_ == 0u) {
                queue_.clear();
                nextRoundCandidates_.clear();
            }
        }

        nextStatusRefreshAt_ = 0.0;
    }

    static bool ReadFavorAddPayload(rt::Runtime& r, rt::Object* payload, std::uint32_t& outExp,
                                    std::uint32_t& outLv) noexcept {
        outExp = 0u;
        outLv = 0u;
        if (!payload) return false;
        try {
            auto* expected = r.TryClass(kSCPetFavorAddInfo);
            if (!expected || !r.Is(payload, expected)) return false;
            bool gotExp = false;
            if (const auto* getExp = r.TryMethod(r.ClassOf(payload), "get_favorExpAdd", "System.UInt32")) {
                outExp = r.Value<std::uint32_t>(r.Invoke(getExp, payload));
                gotExp = true;
            }
            if (const auto* getLv = r.TryMethod(r.ClassOf(payload), "get_favorLvAdd", "System.UInt32")) {
                outLv = r.Value<std::uint32_t>(r.Invoke(getLv, payload));
                return gotExp;
            }
            return false;
        } catch (...) {
            return false;
        }
    }

    static void SendRecordCaressCount(rt::Runtime& r, rt::Object* caressModule, std::uint64_t petGuid) noexcept {
        if (!caressModule || petGuid == 0u) return;
        try {
            auto* cls = r.ClassOf(caressModule);
            if (const auto* isCaressing = r.TryMethod(cls, "IsInCaressing", "System.Boolean")) {
                if (r.Value<bool>(r.Invoke(isCaressing, caressModule))) {
                    return;
                }
            }
            const auto* reqMethod = r.TryMethod(cls, "ReqRecordCaressCount", "System.Void");
            if (!reqMethod) return;

            auto* petGuidField = r.TryField(cls, "m_petGuid", "System.UInt64");
            std::uint64_t savedGuid = 0u;
            bool modifiedGuid = false;
            if (petGuidField) {
                savedGuid = r.Read<std::uint64_t>(caressModule, petGuidField);
                r.Set<std::uint64_t>(caressModule, petGuidField, petGuid);
                modifiedGuid = true;
            }
            try {
                r.Invoke(reqMethod, caressModule);
            } catch (...) {}
            if (modifiedGuid) {
                try {
                    r.Set<std::uint64_t>(caressModule, petGuidField, savedGuid);
                } catch (...) {}
            }
        } catch (...) {}
    }

    static bool HasLivePetEntityForHud(rt::Runtime& r, rt::Object* petModule, rt::Object* caressModule,
                                       std::uint64_t petGuid) noexcept {
        if (petGuid == 0u) return false;
        if (caressModule) {
            try {
                if (auto* f = r.TryField(r.ClassOf(caressModule), "m_petGuid2WorldInteractDic", "@ref")) {
                    if (auto* dic = r.Read<rt::Object*>(caressModule, f)) {
                        if (TryLookupDictUInt64Ref(r, dic, petGuid,
                                                   "Azur.Gameplay.World.WorldInteract.WorldInteractObject&") !=
                            nullptr) {
                            return true;
                        }
                    }
                }
            } catch (...) {}
        }
        if (petModule) {
            try {
                if (const auto* getHomePet =
                        r.TryMethod(r.ClassOf(petModule), "GetHomePet", kHomePet, {"System.UInt64"})) {
                    auto arg = petGuid;
                    if (auto* hp = r.Invoke(getHomePet, petModule, {&arg})) {
                        if (const auto* getHandle = r.TryMethod(r.ClassOf(hp), "get_handle", kEntityHandle)) {
                            if (auto* handle = r.Invoke(getHandle, hp)) {
                                if (const auto* isValid =
                                        r.TryMethod(r.ClassOf(handle), "IsValid", "System.Boolean")) {
                                    return r.Value<bool>(r.Invoke(isValid, handle));
                                }
                                return true;
                            }
                        }
                    }
                }
            } catch (...) {}
        }
        return false;
    }

    static void TryShowFavorHud(rt::Runtime& r, rt::Object* homeMgr, rt::Object* petModule, rt::Object* caressModule,
                                std::uint64_t petGuid, std::uint32_t favorExpAdd) noexcept {
        if (!homeMgr || petGuid == 0u || favorExpAdd == 0u) return;
        if (!HasLivePetEntityForHud(r, petModule, caressModule, petGuid)) return;
        try {
            auto* hudModule = TryGetHudModule(r, homeMgr);
            if (!hudModule) return;
            if (const auto* regHud = r.TryMethod(r.ClassOf(hudModule), "OnRegisterPetCaressFavorUpHud", "System.Void",
                                                 {"System.UInt64", "System.UInt32"})) {
                auto guidArg = petGuid;
                auto expArg = favorExpAdd;
                r.Invoke(regHud, hudModule, {&guidArg, &expArg});
            }
        } catch (...) {}
    }

    static std::uint64_t ResolvePetGuidFromHandle(rt::Runtime& r, rt::Object* caressModule,
                                                  rt::Object* kiboAliveEntity) noexcept {
        if (!kiboAliveEntity) return 0u;

        rt::Object* entity = nullptr;
        std::int32_t entityId = 0;
        try {
            if (const auto* getEnt = r.TryMethod(r.ClassOf(kiboAliveEntity), "get_entity", kEntity)) {
                entity = r.Invoke(getEnt, kiboAliveEntity);
            } else if (auto* fEnt = r.TryField(r.ClassOf(kiboAliveEntity), "<entity>k__BackingField", kEntity)) {
                entity = r.Read<rt::Object*>(kiboAliveEntity, fEnt);
            }
            if (entity) {
                if (auto* fBaseData = r.TryField(r.ClassOf(entity), "data", "@ref")) {
                    if (auto* baseData = r.Read<rt::Object*>(entity, fBaseData)) {
                        if (auto* fId = r.TryField(r.ClassOf(baseData), "<entityId>k__BackingField", "System.Int32")) {
                            entityId = r.Read<std::int32_t>(baseData, fId);
                        }
                    }
                }
            }
        } catch (...) {}

        // Path 1: HomePetEntity -> homePetData -> HomePet.m_petGuid / storeData.guid / createHomePetData.petGuid.
        if (entity) {
            try {
                if (auto* homePetEntCls = r.TryClass(kHomePetEntity); homePetEntCls && r.Is(entity, homePetEntCls)) {
                    if (auto* fData = r.TryField(r.ClassOf(entity), "homePetData", "@ref")) {
                        if (auto* homePetData = r.Read<rt::Object*>(entity, fData)) {
                            auto* hpdCls = r.ClassOf(homePetData);
                            if (const auto* getPetObj = r.TryMethod(hpdCls, "GetPetObject", kHomePet)) {
                                if (auto* hp = r.Invoke(getPetObj, homePetData)) {
                                    if (const auto guid = ReadHomePetGuid(r, hp); guid > 0u) return guid;
                                }
                            }
                            if (const auto* getCreate = r.TryMethod(hpdCls, "get_createHomePetData", "@value")) {
                                if (auto* boxed = r.Invoke(getCreate, homePetData)) {
                                    if (auto* fGuid = r.TryField(r.ClassOf(boxed), "petGuid", "System.UInt64")) {
                                        const auto guid = r.Read<std::uint64_t>(boxed, fGuid);
                                        if (guid > 0u) return guid;
                                    }
                                }
                            }
                        }
                    }
                }
            } catch (...) {}

            // Path 2: Formation PetEntity -> data (BigWorld.PetData) -> get_createPetData().uid.
            try {
                if (auto* petEntCls = r.TryClass(kPetEntity); petEntCls && r.Is(entity, petEntCls)) {
                    if (auto* fData = r.TryField(r.ClassOf(entity), "data", "@ref")) {
                        if (auto* bwPetData = r.Read<rt::Object*>(entity, fData)) {
                            if (const auto* getCreate =
                                    r.TryMethod(r.ClassOf(bwPetData), "get_createPetData", "@value")) {
                                if (auto* boxed = r.Invoke(getCreate, bwPetData)) {
                                    if (auto* fUid = r.TryField(r.ClassOf(boxed), "uid", "System.UInt64")) {
                                        const auto guid = r.Read<std::uint64_t>(boxed, fUid);
                                        if (guid > 0u) return guid;
                                    }
                                }
                            }
                        }
                    }
                }
            } catch (...) {}
        }

        // Path 3: Match against HomeModule_Caress.m_petGuid2WorldInteractDic.
        if (caressModule) {
            try {
                if (auto* fDic = r.TryField(r.ClassOf(caressModule), "m_petGuid2WorldInteractDic", "@ref")) {
                    if (auto* dic = r.Read<rt::Object*>(caressModule, fDic)) {
                        const auto* getHost = r.TryMethod(kInteractObj, "get_Host", kInteractHost);
                        const auto* getHandle = r.TryMethod(kInteractHost, "GetEntityHandle", kEntityHandle);
                        const auto* getEnt = r.TryMethod(kEntityHandle, "get_entity", kEntity);
                        if (getHost && getHandle) {
                            for (auto* keyObj : r.Keys(dic, 512u)) {
                                if (!keyObj) continue;
                                try {
                                    const auto guid = r.Value<std::uint64_t>(keyObj);
                                    if (guid == 0u) continue;
                                    auto* obj = TryLookupDictUInt64Ref(
                                        r, dic, guid, "Azur.Gameplay.World.WorldInteract.WorldInteractObject&");
                                    if (!obj) continue;
                                    auto* host = r.Invoke(getHost, obj);
                                    if (!host) continue;
                                    auto* handle = r.Invoke(getHandle, host);
                                    if (!handle) continue;
                                    if (handle == kiboAliveEntity) return guid;
                                    if (entity && getEnt && r.Invoke(getEnt, handle) == entity) return guid;
                                } catch (...) {}
                            }
                        }
                    }
                }
            } catch (...) {}
        }

        // Path 4: Match against HomeModule_Pet.homePets.
        try {
            if (auto* homeMgr = TryGetHomeMgr(r)) {
                if (auto* petModule = TryGetPetModule(r, homeMgr)) {
                    if (const auto* getHomePets = r.TryMethod(r.ClassOf(petModule), "get_homePets", "@ref")) {
                        if (auto* dic = r.Invoke(getHomePets, petModule)) {
                            const auto* getHandle = r.TryMethod(kHomePet, "get_handle", kEntityHandle);
                            const auto* getEntId = r.TryMethod(kHomePet, "get_EntityId", "System.Int32");
                            for (auto* hp : r.Items(dic, 1024u)) {
                                if (!hp) continue;
                                try {
                                    bool matched = false;
                                    if (getHandle && r.Invoke(getHandle, hp) == kiboAliveEntity) {
                                        matched = true;
                                    } else if (entityId > 0 && getEntId &&
                                               r.Value<std::int32_t>(r.Invoke(getEntId, hp)) == entityId) {
                                        matched = true;
                                    }
                                    if (matched) {
                                        if (const auto guid = ReadHomePetGuid(r, hp); guid > 0u) return guid;
                                    }
                                } catch (...) {}
                            }
                        }
                    }
                }
            }
        } catch (...) {}

        return 0u;
    }

    static std::uint64_t ReadHomePetGuid(rt::Runtime& r, rt::Object* hp) noexcept {
        if (!hp) return 0u;
        try {
            auto* cls = r.ClassOf(hp);
            if (auto* fGuid = r.TryField(cls, "m_petGuid", "System.UInt64")) {
                const auto guid = r.Read<std::uint64_t>(hp, fGuid);
                if (guid > 0u) return guid;
            }
            if (auto* fStore = r.TryField(cls, "storeData", kPetData)) {
                if (auto* data = r.Read<rt::Object*>(hp, fStore)) {
                    if (auto* fDataGuid = r.TryField(r.ClassOf(data), "guid", "System.UInt64")) {
                        return r.Read<std::uint64_t>(data, fDataGuid);
                    }
                }
            }
        } catch (...) {}
        return 0u;
    }

    void FinishSweep() noexcept {
        sweepActive_ = false;
        queue_.clear();
        nextRoundCandidates_.clear();
        roundSettleUntil_ = 0.0;
        if (sessionPetCount_ > 0u || sweepUpdateResultWhenEmpty_ || !hasLastResult_) {
            hasLastResult_ = true;
            lastPetCount_ = sessionPetCount_;
            lastFavorExp_ = sessionFavorExp_;
            lastFavorLv_ = sessionFavorLv_;
        }
        nextStatusRefreshAt_ = 0.0;
    }

    void AbortSweep(rt::Runtime& r, bool commitPartialResult) noexcept {
        if (inFlight_) {
            inFlight_->inbox.Reset(r);
            inFlight_.reset();
        }
        const bool hadProgress = sessionPetCount_ > 0u;
        sweepActive_ = false;
        queue_.clear();
        nextRoundCandidates_.clear();
        roundSettleUntil_ = 0.0;
        if (commitPartialResult && hadProgress) {
            hasLastResult_ = true;
            lastPetCount_ = sessionPetCount_;
            lastFavorExp_ = sessionFavorExp_;
            lastFavorLv_ = sessionFavorLv_;
        }
    }

    void PruneCooldowns(double now) {
        if (now < nextPruneAt_) return;
        nextPruneAt_ = now + 30.0;
        std::erase_if(petCooldown_, [now](const auto& kv) { return kv.second <= now; });
    }

    bool HasScopeSettingsChanged(const Settings& s) const noexcept {
        if (!hasLastScopeSettings_) return true;
        return s.includeHomeStationed != lastScopeSettings_.includeHomeStationed ||
               s.includeFormationPets != lastScopeSettings_.includeFormationPets ||
               s.includeShowPets != lastScopeSettings_.includeShowPets ||
               s.includeAllOwnedPets != lastScopeSettings_.includeAllOwnedPets ||
               s.skipCappedSameSpecies != lastScopeSettings_.skipCappedSameSpecies ||
               s.skipMaxFavorLevel != lastScopeSettings_.skipMaxFavorLevel ||
               s.onlyInHome != lastScopeSettings_.onlyInHome;
    }

    void ResetScene(rt::Runtime& r) noexcept {
        AbortSweep(r, false);
        petCooldown_.clear();
        cachedEligibleCount_ = 0u;
        cachedTotalScopeCount_ = 0u;
        nextStatusRefreshAt_ = 0.0;
        nextPruneAt_ = 0.0;
        lastTime_ = 0.0;
        wasInHome_ = false;
        homeEnterPending_ = false;
        autoCareDoneForVisit_ = false;
    }

    void PublishWorldNotReady() noexcept {
        nextAccountCheckAt_ = 0.0;
        std::scoped_lock lock(statusMutex_);
        status_.worldReady = false;
        status_.inHome = false;
        status_.sweepActive = false;
        status_.eligibleCount = 0u;
        status_.totalScopeCount = 0u;
        status_.currentRound = 0u;
        status_.completedCount = 0u;
        status_.queuedCount = 0u;
    }

    void PublishStatus(bool worldReady, bool inHome) noexcept {
        std::scoped_lock lock(statusMutex_);
        status_.worldReady = worldReady;
        status_.inHome = inHome;
        status_.sweepActive = sweepActive_;
        status_.eligibleCount = cachedEligibleCount_;
        status_.totalScopeCount = cachedTotalScopeCount_;
        status_.currentRound = currentRound_;
        status_.completedCount = sessionPetCount_;
        status_.speciesSkipped = speciesSkipped_;
        status_.queuedCount = static_cast<std::uint32_t>(queue_.size() + (inFlight_ ? 1u : 0u));
        status_.hasLastResult = hasLastResult_;
        status_.lastPetCount = lastPetCount_;
        status_.lastFavorExp = lastFavorExp_;
        status_.lastFavorLv = lastFavorLv_;
    }

    rt::Cache cache_;
    bool enumsBound_{};
    std::optional<std::int32_t> protoPetCaress_;
    std::optional<std::int32_t> netChannelMain_;
    std::optional<std::int32_t> workHomeRest_;
    std::optional<std::int32_t> workHomeWork_;
    std::optional<std::int32_t> workFieldWork_;
    std::optional<std::int32_t> workRanchWork_;
    std::optional<std::int32_t> workCenter_;
    std::optional<std::int32_t> errPetFavorDailyValLimit_;
    std::uint32_t account_{}, speciesSkipped_{};
    int day_{}, localDate_{}, dailyMax_{}, dailyFondleMax_{}, fondleSource_{};
    bool limitsLogged_{};
    double nextDailyRefresh_{}, lastRefreshedBoundary_{}, localDayObservedAt_{};
    double nextAccountCheckAt_{};
    std::uint64_t learnedSpeciesFavorCap_{};
    std::unordered_map<std::int32_t, std::uint64_t> speciesFavorVal_;
    std::unordered_map<std::uint64_t, std::int32_t> speciesByGuid_;
    std::unordered_set<std::int32_t> speciesCappedToday_;
    std::int32_t maxFavorLevelCache_{};

    std::int32_t city_{};
    double lastTime_{};
    double nextPruneAt_{};
    double nextStatusRefreshAt_{};
    bool wasInHome_{};
    bool homeEnterPending_{};
    double homeEnterAt_{};
    bool autoCareDoneForVisit_{};

    bool sweepActive_{};
    bool sweepUpdateResultWhenEmpty_{};
    std::uint32_t currentRound_{};
    std::uint32_t sessionPetCount_{};
    std::uint32_t sessionFavorExp_{};
    std::uint32_t sessionFavorLv_{};
    std::uint32_t consecutiveErrors_{};
    double nextDispatchAt_{};
    double roundSettleUntil_{};
    std::deque<QueueItem> queue_;
    std::vector<std::uint64_t> nextRoundCandidates_;
    std::unique_ptr<InFlightTask> inFlight_;
    std::unordered_map<std::uint64_t, double> petCooldown_;

    std::uint32_t cachedEligibleCount_{};
    std::uint32_t cachedTotalScopeCount_{};
    bool hasLastResult_{};
    std::uint32_t lastPetCount_{};
    std::uint32_t lastFavorExp_{};
    std::uint32_t lastFavorLv_{};
    Settings lastScopeSettings_{};
    bool hasLastScopeSettings_{};

    mutable std::mutex statusMutex_;
    EngineStatus status_{};
};

} // namespace kibo_care
