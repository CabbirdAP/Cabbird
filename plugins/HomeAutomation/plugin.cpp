// Home actions ported from CabbirdAP/Kibo and the CarolBcsi maintenance branch
// The host owns scheduling, configuration, windows and the game-thread runtime
#include "cabbird/plugin_support/automation.hpp"
#include "cabbird/plugin_support/feature_hotkeys.hpp"
#include "cabbird/plugin_support/home_names.hpp"
#include "home_native.hpp"
#include "reward_mute.hpp"
#include "harvest_voice_mute.hpp"
#include "mill_panel.hpp"
#include "workshop_panel.hpp"
#include "care_panel.hpp"
#include "cabbird/sdk/services/game_lifecycle.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <mutex>
#include <set>

namespace cabbird::plugins::home {
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(SimpleSeedCrop, cropId, starsMask)
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Settings, water, harvest, replant, ranch, collect, autoSell, sellChange, sellGoods, replantSeeds, replantCounts,
                                                simpleSeedWarehouse, simpleSeedStarOrder, simpleSeedCrops)
}

namespace {
using namespace cabbird::plugins;
using namespace cabbird::plugins::automation;
using cabbird::sdk::Host;
using cabbird::sdk::Localizer;
using cabbird::sdk::Ok;

using Settings = cabbird::plugins::home::Settings;
using Reading = cabbird::plugins::home::Reading;

// Seed warehouse requests are paced like manual clicks: one Req_OperateSeed at a time, wait for
// the warehouse state to change, then pause before the next one.
constexpr std::int64_t kWarehouseRequestGapMs = 150;
constexpr std::int64_t kWarehousePlotStableMs = 3000;
constexpr std::int64_t kWarehouseCellStableMs = 1500;
constexpr std::int64_t kWarehouseStepTimeoutMs = 3000;
constexpr std::int64_t kWarehouseClearDeadlineMs = 30000;
constexpr std::int64_t kWarehouseRefillDeadlineMs = 120000;
struct Context {
    explicit Context(const CabbirdHostApiV1* host) : text(host) {}
    Localizer text;
    ConfigStore config;
    ConfigStore muteConfig;  // its own file: an older version would reject a new key in the settings above
    ConfigStore voiceConfig;  // independent of both action toggles and reward-window settings
    FeatureHotkeys hotkeys;
    cabbird::plugins::native::Cache metadata;
    cabbird::plugins::home::State native;
    cabbird::plugins::home::RewardMute mute;
    cabbird::plugins::home::HarvestVoiceMute voiceMute;
    cabbird::plugins::mill::Panel mill;
    cabbird::plugins::workshop::Panel workshop;
    kibo_care_embed::Context* care{};
    const CabbirdCoreServiceV1* core{};
    const CabbirdIl2CppServiceV2* il2cpp{};
    const CabbirdWindowServiceV1* windows{};
    const CabbirdGameLifecycleServiceV1* lifecycle{};
    CabbirdGenerationHandleV1 window{}, cleanup{};
    std::atomic_bool muteSetting{}, muteRewards{}, muteFailed{};  // saved, in effect (hotkey holds), hook error
    std::atomic_bool voiceSetting{}, voiceFailed{};
    std::atomic<std::uint32_t> voiceRevision{}, voiceHandled{};  // settings changed, last reconciled change
    std::atomic_bool running{}, visible{}, collectRequested{}, farmRequested{}, inventoryRequested{}, sellRequest{}, sellRunning{}, sellScanRequest{};
    std::atomic_bool clearWarehouseRequested{}, applyWarehouseRequested{}, applyBusy{};
    std::atomic_bool syncSeeds{}, seedSyncBlocked{}, farmingVisible{};
    bool simpleExpanded{};
    std::int64_t nextSeedSync{}, manualSeedUntil{}, lastPlantMs{}, warehouseStableSinceMs{}, plotsStableSinceMs{};
    std::array<std::uint64_t, 3> lastCropCounts{};
    std::vector<std::tuple<int, int, std::uint64_t>> lastWarehouseCounts;
    std::vector<int> seedIds;
    std::map<int, home::SeedInfo> knownSeeds;
    home::SeedCatalog seedCatalog;
    std::mutex mutex;
    std::atomic<std::uint64_t> materials{};
    Settings settings, effective;
    int applyStage{};  // game thread only: 0 idle, 1 remove, 2 add/merge
    bool applySimple{};
    std::vector<std::pair<int, std::uint64_t>> applyRemovals;
    std::set<int> applyDuplicateKeep;
    std::vector<int> applyTarget, applyCounts;
    std::size_t applyIndex{};
    int applyRemovedCount{};
    bool applyWaiting{};  // waiting for the last request to show up in the warehouse
    std::uint64_t applyPendingGuid{};
    std::set<std::uint64_t> applyPendingOldGuids;
    int applyPendingBagCount{};
    int applyPendingCount{}, applyPendingItem{}, applyPendingConfigured{}, applyPendingActual{};
    std::int64_t applyNext{}, applyStepDeadline{}, applyDeadline{};
    std::vector<cabbird::plugins::home::CabinLogEntry> cabinLogAdded, cabinLogSkipped;
    std::vector<cabbird::plugins::home::WarehouseSlot> warehouseSlots;
    Reading reading;
    std::vector<cabbird::plugins::home::SeedOption> seedOptions;
    std::set<std::string> seedGroupsOpen;
    bool replantSeedsExpanded{};  // master fold for the seed quantity list (default collapsed)
    home_ui::Fields seedFields;
    std::vector<cabbird::plugins::home::SellEntry> sellItems;
    std::string sellNotice, lastSellNotice;
    bool sellValid{}, sellBusy{};
    std::chrono::steady_clock::time_point nextSellScan{}, sellNext{}, sellDeadline{}, sellCloseUntil{};
    int sellPhase{};
    std::chrono::steady_clock::time_point next;
    bool initialized{};
    std::string lastError, muteError, voiceError;
    std::chrono::steady_clock::time_point muteCheck{};  // when the hooks are looked at again
    std::chrono::steady_clock::time_point voiceCheck{};
    std::chrono::steady_clock::time_point voiceReleaseCheck{};
};

bool WarehouseBusy(const Context& c) {
    return c.applyBusy.load() || c.clearWarehouseRequested.load() || c.applyWarehouseRequested.load() || c.syncSeeds.load();
}

void ResetWarehouseApply(Context& c) {
    c.applyStage = 0;
    c.applySimple = false;
    c.applyWaiting = false;
    c.applyIndex = 0;
    c.applyRemovedCount = 0;
    c.applyRemovals.clear();
    c.applyPendingOldGuids.clear();
    c.applyDuplicateKeep.clear();
    c.applyTarget.clear();
    c.applyCounts.clear();
    c.applyBusy.store(false);
}

void SetToggle(Context& c, bool Settings::* member, bool value, bool transient) {
    std::scoped_lock lock(c.mutex);
    c.effective.*member = value;
    if (!transient) {
        c.settings.*member = value;
        c.config.Queue(Json(c.settings));
    }
}

void SetReplantQuantity(Context& c, int item, int count) {
    std::scoped_lock lock(c.mutex);
    auto& list = c.settings.replantSeeds;
    auto& counts = c.settings.replantCounts;
    counts.resize(list.size(), 0);
    const auto it = std::find(list.begin(), list.end(), item);
    if (count > 0) {
        if (it == list.end()) {
            list.push_back(item);
            counts.push_back(count);
        } else {
            counts[static_cast<std::size_t>(it - list.begin())] = count;
        }
    } else if (it != list.end()) {
        const auto index = static_cast<std::size_t>(it - list.begin());
        list.erase(it);
        if (index < counts.size()) counts.erase(counts.begin() + static_cast<std::ptrdiff_t>(index));
    }
    c.config.Queue(Json(c.settings));
}

void SetMute(Context& c, bool value, bool transient) {
    c.muteRewards.store(value);
    if (!value) cabbird::plugins::home::MuteWindow::Close();  // also while a hotkey holds it off
    if (transient) return;
    c.muteSetting.store(value);
    if (!value) c.muteFailed.store(false);
    c.muteConfig.Queue(Json{{"mute", value}});
}

void SetHarvestVoice(Context& c, bool value) {
    // The odd revision brackets a change, so the worker never uses a half-applied preference.
    c.voiceRevision.fetch_add(1);
    if (value) {
        c.voiceMute.Enable();
    } else {
        c.voiceMute.Disable();  // stops suppression immediately, before the worker releases the hooks
    }
    c.voiceSetting.store(value);
    c.voiceRevision.fetch_add(1);
    c.voiceConfig.Queue(Json{{"mute", value}});
}

CabbirdStatusV1 BindHotkeys(Context& c, const CabbirdHostApiV1* host) {
    std::vector<FeatureHotkeys::Entry> entries;
    const auto toggle = [&](const char* id, const char* label, const char* english, bool Settings::* member) {
        entries.push_back({id, label, english,
            [&c, member] { std::scoped_lock lock(c.mutex); return c.settings.*member; },
            [&c, member](bool value, bool transient) { SetToggle(c, member, value, transient); }});
    };
    toggle("water", "settings.water", "Auto water", &Settings::water);
    toggle("harvest", "settings.harvest", "Auto harvest", &Settings::harvest);
    toggle("replant", "settings.replant", "Auto replant", &Settings::replant);
    toggle("ranch", "settings.ranch", "Auto collect ranch", &Settings::ranch);
    toggle("collect", "settings.collect", "Auto collect home rewards", &Settings::collect);
    entries.push_back({"mute-rewards", "settings.mute", "No reward or EXP popups when claiming",
        [&c] { return c.muteSetting.load(); },
        [&c](bool value, bool transient) { SetMute(c, value, transient); }});
    entries.push_back({"farm-now", "action.farm", "Water, harvest and replant", {}, {},
        [&c] { c.farmRequested.store(true); }});
    entries.push_back({"collect-now", "action.collect", "Collect home rewards", {}, {},
        [&c] { c.collectRequested.store(true); }});
    entries.push_back({"plant-inventory", "action.inventory", "Plant the most abundant inventory seed", {}, {},
        [&c] { c.inventoryRequested.store(true); }});
    return c.hotkeys.Bind(host, c.text, std::move(entries));
}

void Failure(Context& c, std::string_view detail) noexcept {
    try {
        {
            std::scoped_lock lock(c.mutex);
            c.reading = {};
            c.reading.failed = true;
        }
        if (detail != c.lastError) {
            c.lastError = detail;
            const auto message = std::string("HomeAutomation: ") + c.lastError;
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(message));
        }
    } catch (...) {}
}

// A hook that cannot be set only costs the windows; the claiming goes on.
// The hooks are set before anything is claimed, and released again once the setting is off.
void PrepareMute(Context& c, cabbird::plugins::native::Runtime& runtime, bool mute) noexcept {
    try {
        if (!mute) {
            if (c.mute.Live()) static_cast<void>(c.mute.Stop());
            c.muteCheck = {};
            return;
        }
        // Not every tick: a method missing on this client is looked up again after a while only.
        const auto now = std::chrono::steady_clock::now();
        if (now < c.muteCheck) return;
        c.muteCheck = now + std::chrono::seconds(5);
        try {
            c.mute.Install(runtime);
            c.muteFailed.store(false);
            c.muteError.clear();
        } catch (const std::exception& e) {
            c.muteCheck = now + std::chrono::seconds(30);
            c.muteFailed.store(true);
            if (c.muteError == e.what()) return;
            c.muteError = e.what();
            const auto message = "HomeAutomation: reward or home experience popups cannot be muted: " + c.muteError;
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(message));
        }
    } catch (...) {}
}

// Voice suppression is independent of reward windows. Switching it off disables the detours
// immediately and releases them in the worker; a failed release stays pending for the next tick.
bool PrepareHarvestVoice(Context& c, cabbird::plugins::native::Runtime& runtime) noexcept {
    try {
        const auto now = std::chrono::steady_clock::now();
        const auto revision = c.voiceRevision.load();
        if (revision & 1u) return false;  // a setting change is in progress
        const bool mute = c.voiceSetting.load();
        if (!mute) {
            if (c.voiceMute.Live()) {
                if (now < c.voiceReleaseCheck) return false;
                if (!c.voiceMute.Stop()) {
                    c.voiceReleaseCheck = now + std::chrono::seconds(2);
                    const char* detail = "cannot release automatic harvest voice hooks";
                    c.voiceFailed.store(true);
                    if (c.voiceError != detail) {
                        c.voiceError = detail;
                        const std::string message = std::string("HomeAutomation: ") + detail + "; check the log";
                        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(message));
                    }
                    return false;
                }
            }
            c.voiceMute.Disable();
            c.voiceFailed.store(false);
            c.voiceError.clear();
            c.voiceCheck = {};
            c.voiceReleaseCheck = {};
            return true;
        }
        // Another claim may be needed before the next refresh (for example after a quick off/on).
        // Existing handles are only enabled again; creation and lookup still wait for the refresh.
        if (now < c.voiceCheck) {
            if (!c.voiceMute.Ready()) return false;
            c.voiceMute.Enable();
            return c.voiceRevision.load() == revision && c.voiceSetting.load() && c.voiceMute.Ready();
        }
        c.voiceCheck = now + std::chrono::seconds(5);
        try {
            c.voiceMute.Install(runtime);
            c.voiceFailed.store(false);
            c.voiceError.clear();
            c.voiceReleaseCheck = {};
            if (c.voiceRevision.load() != revision || !c.voiceSetting.load()) {
                // A toggle raced with installation. Do not claim with a possibly disabled hook set.
                c.voiceMute.Disable();
                return false;
            }
        } catch (const std::exception& e) {
            c.voiceCheck = now + std::chrono::seconds(30);
            c.voiceFailed.store(true);
            if (c.voiceError != e.what()) {
                c.voiceError = e.what();
                const std::string message = "HomeAutomation: automatic harvest voices cannot be muted: " + c.voiceError;
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(message));
            }
            return false;
        }
        return c.voiceMute.Ready();
    } catch (...) { return false; }
}

std::vector<cabbird::plugins::home::SellEntry> ReadSellEntries(cabbird::plugins::native::Runtime& r, Context& c, std::string& notice) {
    using namespace cabbird::plugins::home;
    std::vector<SellEntry> result;
    auto* store = Static(r, HomeStore, "GetStore", HomeStore);
    if (!store) { notice = c.text.Text("sell.notice.data_unavailable", "Sellable goods data is not ready"); return result; }
    auto* exchange = Call(r, store, "get_ExchangeModule", "Lens.Gameplay.UI.Home.HomeStoreModule_Exchange");
    auto* list = Call(r, exchange, "GetAllExchangeItem", "System.Collections.Generic.List<Lens.Gameplay.UI.Home.HomeExchangeBagItemData>");
    for (auto* item : r.Items(list, 400)) {
        SellEntry e;
        try { e.id = r.Read<int>(item, "id", "System.Int32"); } catch (...) { continue; }
        try { e.num = r.Read<int>(item, "num", "System.Int32"); } catch (...) {}
        try { e.change = r.Read<int>(item, "finalPriceChangePercent", "System.Int32"); } catch (...) {}
        Object* config = nullptr;
        try {
            auto* cls = r.Class("Lens.Gameplay.UI.Home.HomeExchangeBagItemData");
            auto* field = r.Field(cls, "config", "Azur.Gameplay.Table.TDHomeExchangeItem");
            config = r.New("Azur.Gameplay.Table.TDHomeExchangeItem", false);
            void* payload = r.Api().v1.il2cpp_object_unbox(config);
            r.Api().v1.il2cpp_field_get_value(item, field, payload);
            e.itemId = r.Value<int>(r.Invoke(r.Method("Azur.Gameplay.Table.TDHomeExchangeItem", "get_itemId", "System.Int32"), config));
        } catch (...) { e.itemId = 0; }
        if (config) {
            try {
                e.price = r.Value<int>(r.Invoke(r.Method("Azur.Gameplay.Table.TDHomeExchangeItem", "get_price", "System.Int32"), config));
            } catch (...) { e.price = 0; }
        }
        if (auto* name = home_names::Shared().Find(home_names::Item, e.itemId)) e.name = *name;
        else if (auto* fallback = home_names::Shared().Find(home_names::Item, e.id)) e.name = *fallback;
        if (e.name.empty()) e.name = std::string(c.text.Text("sell.item_fallback_prefix", "Goods #")) + std::to_string(e.id);
        result.push_back(std::move(e));
    }
    return result;
}

void PollSell(cabbird::plugins::native::Runtime& r, Context& c) {
    try {
        std::string notice;
        auto entries = ReadSellEntries(r, c, notice);
        std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
            if (a.change != b.change) return a.change > b.change;
            return a.id < b.id;
        });
        const auto count = entries.size();
        bool changed{};
        {
            std::scoped_lock lock(c.mutex);
            changed = !c.sellValid || c.sellItems.size() != count;
            c.sellItems = std::move(entries); c.sellNotice = std::move(notice); c.sellValid = c.sellNotice.empty();
        }
        if (changed && c.sellValid && c.core) {
            const auto message = "HomeAutomation: sellable goods=" + std::to_string(count);
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(message));
        }
    } catch (const std::exception& e) {
        const std::string detail = e.what(); const std::string_view detailArgs[]{detail};
        std::string error = c.text.Format("sell.notice.list_failed", "Failed to read sellable goods: {0}", detailArgs);
        { std::scoped_lock lock(c.mutex); c.sellValid = false; c.sellNotice = error; }
        if (c.core) { const auto message = "HomeAutomation: " + error; c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(message)); }
    } catch (...) {
        { std::scoped_lock lock(c.mutex); c.sellValid = false; c.sellNotice = c.text.Text("sell.notice.list_failed_short", "Failed to read sellable goods"); }
        if (c.core) c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView("HomeAutomation: cannot read sellable goods list"));
    }
}


int ExchangeBoxCount(cabbird::plugins::native::Runtime& r, Object* exchange) {
    auto* box = r.Invoke(r.Method("Lens.Gameplay.UI.Home.HomeStoreModule_Exchange", "get_ExchangeBoxData", "Lens.Gameplay.UI.Home.HomeExchangeBoxData"), exchange);
    if (!box) return 0;
    auto* list = r.Ref(box, "itemList", "System.Collections.Generic.List<Lens.Gameplay.UI.Home.HomeExchangeBoxItemData>");
    return static_cast<int>(r.Items(list, 300).size());
}

void DismissSellReward(cabbird::plugins::native::Runtime& r, Context& c, std::chrono::steady_clock::time_point now) {
    if (!(now < c.sellCloseUntil)) return;
    for (const char* name : {"pageReward", "PageCommonRewardsTip"}) {
        try {
            auto* page = r.String(name);
            const bool visible = r.Value<bool>(r.Invoke(r.Method("Azur.Gameplay.UI.UIManager", "IsPageShowed", "System.Boolean", {"System.String"}, true), nullptr, {page}));
            if (!visible) continue;
            bool immediate = true;
            r.Invoke(r.Method("Azur.Gameplay.UI.UIManager", "Close", "System.Void", {"System.String", "Azur.Gameplay.UI.UIOptions", "System.Action", "System.Boolean"}, true), nullptr, {page, nullptr, nullptr, &immediate});
            if (c.core) {
                const auto message = std::string("HomeAutomation: closed sell reward page ") + name;
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(message));
            }
        } catch (...) {}
    }
}

void ProcessSell(cabbird::plugins::native::Runtime& r, Context& c, const Settings& settings) {
    const auto now = std::chrono::steady_clock::now();
    DismissSellReward(r, c, now);
    if (now < c.sellNext) return;
    if (c.sellPhase == 0) {
        if (!c.sellRequest.exchange(false)) return;
        if (settings.sellGoods.empty()) {
            c.sellNext = now + std::chrono::milliseconds(500);
            std::scoped_lock lock(c.mutex);
            c.sellNotice = c.text.Text("sell.notice.pick_goods", "Tick some goods to sell first");
            return;
        }
        try {
            using namespace cabbird::plugins::home;
            auto* store = Static(r, HomeStore, "GetStore", HomeStore);
            if (!store) {
                c.sellNext = now + std::chrono::milliseconds(500);
                std::scoped_lock lock(c.mutex);
                c.sellNotice = c.text.Text("sell.notice.not_ready", "Sellable goods data is not ready yet; try again later");
                return;
            }
            auto* exchange = Call(r, store, "get_ExchangeModule", "Lens.Gameplay.UI.Home.HomeStoreModule_Exchange");
            auto* all = Call(r, exchange, "GetAllExchangeItem", "System.Collections.Generic.List<Lens.Gameplay.UI.Home.HomeExchangeBagItemData>");
            constexpr const char* kBag = "Lens.Gameplay.UI.Home.HomeExchangeBagItemData";
            int chosenCount = 0;
            int requested = 0;
            for (auto* item : r.Items(all, 500)) {
                auto id = r.Read<int>(item, "id", "System.Int32");
                auto guid = r.Read<int>(item, "guid", "System.Int32");
                auto have = r.Read<int>(item, "num", "System.Int32");
                if (have <= 0) continue;
                if (std::find(settings.sellGoods.begin(), settings.sellGoods.end(), id) == settings.sellGoods.end()) continue;
                auto maximum = r.Value<int>(r.Invoke(r.Method("Lens.Gameplay.UI.Home.HomeStoreModule_Exchange", "GetMaxAddableNum", "System.Int32", {kBag}), exchange, {r.Api().v1.il2cpp_object_unbox(item)}));
                auto amount = std::min(have, maximum);
                if (amount <= 0) continue;
                // A null callback is valid; never retain a managed callback without a GC root.
                r.Invoke(r.Method("Lens.Gameplay.UI.Home.HomeStoreModule_Exchange", "ReqAddExchangeBoxItem", "System.Void", {"System.Int32", "System.Int32", "System.Int32", "System.Action"}), exchange, {&id, &amount, &guid, static_cast<Object*>(nullptr)});
                ++chosenCount; requested += amount;
            }
            if (chosenCount == 0) { c.sellNext = now + std::chrono::milliseconds(3000); std::scoped_lock lock(c.mutex); c.sellNotice = c.text.Text("sell.notice.none_addable", "No ticked goods can be added to the sell box (already at the selling limit or sold out)"); return; }
            c.sellPhase = 1; c.sellRunning.store(true); c.sellNext = now + std::chrono::milliseconds(150); c.sellDeadline = now + std::chrono::milliseconds(8000);
            const std::string kinds = std::to_string(chosenCount), pieces = std::to_string(requested);
            const std::string_view noticeArgs[]{kinds, pieces};
            std::scoped_lock lock(c.mutex); c.sellNotice = c.text.Format("sell.notice.adding", "Requested {0} kinds / {1} items into the sell box; waiting for response...", noticeArgs);
        } catch (const std::exception& e) { c.sellNext = now + std::chrono::milliseconds(2500); const std::string detail = e.what(); const std::string_view detailArgs[]{detail};
            std::scoped_lock lock(c.mutex); c.sellNotice = c.text.Format("sell.notice.add_failed", "Failed to fill the sell box: {0}", detailArgs); }
        return;
    }
    try {
        using namespace cabbird::plugins::home;
        auto* store = Static(r, HomeStore, "GetStore", HomeStore);
        auto* exchange = Call(r, store, "get_ExchangeModule", "Lens.Gameplay.UI.Home.HomeStoreModule_Exchange");
        const int box = ExchangeBoxCount(r, exchange);
        if (c.sellPhase == 1) {
            if (box <= 0) {
                if (now < c.sellDeadline) { c.sellNext = now + std::chrono::milliseconds(150); return; }
                c.sellPhase = 0; c.sellRunning.store(false); c.sellNext = now + std::chrono::seconds(3);
                c.sellScanRequest.store(true);
                std::scoped_lock lock(c.mutex); c.sellNotice = c.text.Text("sell.notice.add_timeout", "Timed out waiting for items to be added; stopped without selling"); return;
            }
            if (c.muteRewards.load()) cabbird::plugins::home::MuteWindow::Open(std::chrono::seconds(15));
            r.Invoke(r.Method("Lens.Gameplay.UI.Home.HomeStoreModule_Exchange", "ReqSettleImmediately", "System.Void", {"System.Action"}), exchange, {static_cast<Object*>(nullptr)});
            c.sellPhase = 2; c.sellNext = now + std::chrono::milliseconds(150); c.sellDeadline = now + std::chrono::milliseconds(8000);
            const std::string boxText = std::to_string(box); const std::string_view boxArgs[]{boxText};
            std::scoped_lock lock(c.mutex); c.sellNotice = c.text.Format("sell.notice.settling", "Sale submitted ({0} items); waiting for settlement...", boxArgs);
            return;
        }
        if (c.sellPhase == 2) {
            if (box == 0) {
                c.sellPhase = 0; c.sellRunning.store(false); c.sellNext = now + std::chrono::seconds(3); c.sellScanRequest.store(true); c.sellCloseUntil = now + std::chrono::seconds(5);
                { std::scoped_lock lock(c.mutex); c.sellNotice = c.text.Text("sell.notice.settled", "Sale complete; the sell box is empty"); }
                DismissSellReward(r, c, now);
            } else if (now < c.sellDeadline) {
                c.sellNext = now + std::chrono::milliseconds(150);
            } else {
                c.sellPhase = 0; c.sellRunning.store(false); c.sellNext = now + std::chrono::seconds(3);
                c.sellScanRequest.store(true);
                std::scoped_lock lock(c.mutex); c.sellNotice = c.text.Text("sell.notice.settle_timeout", "Timed out waiting for settlement; the sell box is not empty; stopped without auto retry");
            }
        }
    } catch (const std::exception& e) { c.sellPhase = 0; c.sellRunning.store(false); c.sellNext = now + std::chrono::milliseconds(5000); std::scoped_lock lock(c.mutex); const std::string detail = e.what(); const std::string_view detailArgs[]{detail};
            c.sellNotice = c.text.Format("sell.notice.settle_failed", "Sale settlement failed: {0}", detailArgs); }
}

CabbirdStatusV1 CABBIRD_CALL GameWork(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        Require(api != nullptr, "The IL2CPP invocation API is unavailable");
        cabbird::plugins::native::Runtime runtime(*api, &c.metadata);
        Settings settings;
        { std::scoped_lock lock(c.mutex); settings = c.effective; }
        const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        const bool mute = c.muteRewards.load();
        const auto voiceRevision = c.voiceRevision.load();
        PrepareMute(c, runtime, mute);
        const bool voiceSynced = !(voiceRevision & 1u) && PrepareHarvestVoice(c, runtime);
        const bool voiceStable = !(voiceRevision & 1u) && c.voiceRevision.load() == voiceRevision;
        // A toggle can cross the preparation above. Do not send a wave with a half-applied
        // choice: keep manual requests pending and retry once the revision is stable.
        if (!voiceStable) return Ok();
        if (voiceSynced) c.voiceHandled.store(voiceRevision);
        const bool collect = c.collectRequested.exchange(false);
        const bool warehouseInFlight = WarehouseBusy(c);
        const bool farm = !warehouseInFlight && c.farmRequested.exchange(false);
        const bool inventory = !warehouseInFlight && c.inventoryRequested.exchange(false);
        const auto voiceAllowed = [&c]() noexcept -> cabbird::plugins::home::VoiceMuteWindow::Grant {
            using VoiceWindow = cabbird::plugins::home::VoiceMuteWindow;
            // Capture first: if opting out closes the window after this point, Claim rejects the lease.
            const VoiceWindow::Token token = VoiceWindow::Capture();
            const auto revision = c.voiceRevision.load();
            if (revision & 1u) return {VoiceWindow::Policy::Pending, {}};
            if (!c.voiceSetting.load()) return {VoiceWindow::Policy::Off, {}};
            // Muting is optional; a failed hook must not stop the underlying automation. Keep
            // using the original requests and voice while the UI reports the failure and retries.
            if (c.voiceFailed.load()) return {VoiceWindow::Policy::Off, {}};
            if (!c.voiceMute.Ready() || c.voiceRevision.load() != revision) return {VoiceWindow::Policy::Pending, {}};
            return {VoiceWindow::Policy::Ready, token};
        };
        if (warehouseInFlight) settings.replant = false;
        const auto previousOwner = c.native.owner;
        const auto reading = home::Tick(runtime, c.native, settings, static_cast<std::uint64_t>(now),
            farm, collect, inventory, c.visible.load(), mute, voiceAllowed);
        const bool ownerChanged = previousOwner && previousOwner != c.native.owner;
        if (ownerChanged) {
            ResetWarehouseApply(c);
            c.manualSeedUntil = c.nextSeedSync = c.lastPlantMs = 0;
            c.seedSyncBlocked.store(false);
            c.clearWarehouseRequested.store(false);
            c.applyWarehouseRequested.store(false);
            c.syncSeeds.store(false);
            c.lastWarehouseCounts.clear();
        }
        const bool homeReady = reading.valid && !reading.failed;
        if (reading.materialEvents) c.materials.fetch_add(reading.materialEvents);
        if (reading.planted) c.lastPlantMs = now;
        const std::array<std::uint64_t, 3> cropCounts{reading.crops[0], reading.crops[2], reading.crops[3]};
        if (!homeReady || ownerChanged) {
            c.plotsStableSinceMs = c.warehouseStableSinceMs = 0;
        } else if (!c.plotsStableSinceMs || cropCounts != c.lastCropCounts) {
            c.lastCropCounts = cropCounts;
            c.plotsStableSinceMs = now;
        }
        const bool plotsStable = c.plotsStableSinceMs && now - c.plotsStableSinceMs >= kWarehousePlotStableMs;
        // Tick performs inventory and care work even while voice suppression is pending. Only the
        // voice-sensitive manual requests are put back, so their button press is not lost.
        if (reading.deferred) {
            if (collect) c.collectRequested.store(true);
            if (farm) c.farmRequested.store(true);
        }
        if (c.sellScanRequest.exchange(false)) PollSell(runtime, c);
        ProcessSell(runtime, c, settings);
        {
            std::string notice;
            { std::scoped_lock lock(c.mutex); notice = c.sellNotice; }
            if (notice != c.lastSellNotice) {
                c.lastSellNotice = notice;
                if (c.core && !notice.empty()) {
                    const auto message = "HomeAutomation: " + notice;
                    c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(message));
                }
            }
        }
        if (!reading.notice.empty()) {
            const auto message = "HomeAutomation: " + reading.notice;
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(message));
        }
        const bool farmVisible = c.farmingVisible.load();
        const bool clearReq = c.clearWarehouseRequested.exchange(false);
        const bool startFixed = c.applyWarehouseRequested.exchange(false) && !settings.simpleSeedWarehouse && !clearReq;
        const bool manual = clearReq || startFixed || c.applyStage != 0;
        const bool sync = c.syncSeeds.exchange(false) && !manual;
        if (manual || settings.simpleSeedWarehouse || now >= c.manualSeedUntil) c.manualSeedUntil = 0;
        if (manual) c.nextSeedSync = std::max(c.nextSeedSync, now + 5000);
        if (sync) {
            c.seedSyncBlocked.store(false);
            c.nextSeedSync = now;
            // With automation off, a single click can still wait for the stability windows.
            if (!settings.simpleSeedWarehouse) c.manualSeedUntil = now + kWarehouseClearDeadlineMs;
        }
        const bool refill = settings.simpleSeedWarehouse || c.manualSeedUntil != 0;
        const bool dueSeedSync = homeReady && !manual && now >= c.nextSeedSync && (farmVisible || refill);
        const bool needSeedIo = farmVisible || manual || dueSeedSync;
        std::vector<home::SeedOption> options;
        bool bagReadable{};
        if (homeReady && (dueSeedSync || (farmVisible && !manual))) {
            try {
                options = cabbird::plugins::home::ListSeeds(runtime, settings.replantSeeds);
                bagReadable = true;
                std::scoped_lock lock(c.mutex);
                c.seedOptions = options;
            } catch (...) {}
        }
        if (needSeedIo) try {
            using cabbird::plugins::home::CabinLogEntry;
            using CabinSkipReason = CabinLogEntry::CabinSkipReason;
            using cabbird::plugins::home::SeedWarehouse;
            using cabbird::plugins::home::WarehouseSlot;
            const auto sameOrder = [](const std::vector<WarehouseSlot>& cells, const std::vector<int>& list) {
                if (cells.size() != list.size()) return false;
                for (std::size_t i = 0; i < cells.size(); ++i)
                    if (cells[i].item != list[i]) return false;
                return true;
            };
            const auto logLine = [&](CabbirdCoreLogLevelV1 level, const std::string& message) {
                if (c.core && c.core->log) c.core->log(c.core->user, level, StringView(message));
            };
            const auto abortWarehouse = [&](const std::string& reason) {
                logLine(CABBIRD_CORE_LOG_LEVEL_V1_WARNING, reason);
                if (c.applySimple) c.seedSyncBlocked.store(true);
                c.manualSeedUntil = 0;
                ResetWarehouseApply(c);
                c.nextSeedSync = now + 30000;  // back off after timeout/failure
            };
            const auto finishWarehouse = [&] {
                std::size_t addedCount{}, skippedCount{};
                {
                    std::scoped_lock lock(c.mutex);
                    addedCount = c.cabinLogAdded.size();
                    skippedCount = c.cabinLogSkipped.size();
                }
                if (addedCount > 0 || skippedCount > 0 || c.applyRemovedCount > 0) {
                    std::string msg = "HomeAutomation: seed warehouse refill done: added " + std::to_string(addedCount) +
                                      ", skipped " + std::to_string(skippedCount);
                    if (c.applyRemovedCount > 0) msg += ", removed " + std::to_string(c.applyRemovedCount);
                    logLine(CABBIRD_CORE_LOG_LEVEL_V1_INFO, msg);
                }
                ResetWarehouseApply(c);
            };
            // One snapshot per tick, reused by every stage and by the live grid. A failed read is
            // never treated as an empty warehouse (nullopt), so state transitions wait for data.
            const auto snapshot = homeReady ? SeedWarehouse(runtime) : std::nullopt;
            const bool readable = snapshot.has_value();
            const std::vector<WarehouseSlot> emptyCells;
            const auto& cells = readable ? *snapshot : emptyCells;
            bool cellsStable{};
            if (readable) {
                decltype(c.lastWarehouseCounts) curCounts;
                curCounts.reserve(cells.size());
                for (const auto& cell : cells) curCounts.emplace_back(cell.item, cell.count, cell.guid);
                if (curCounts != c.lastWarehouseCounts) {
                    // The only expected change during removal is the pending stack disappearing.
                    if (c.applyStage == 1) {
                        if (c.applyWaiting)
                            std::erase_if(c.lastWarehouseCounts, [&](const auto& entry) {
                                return std::get<2>(entry) == c.applyPendingGuid;
                            });
                        if (curCounts != c.lastWarehouseCounts) {
                            logLine(CABBIRD_CORE_LOG_LEVEL_V1_WARNING, "HomeAutomation: warehouse changed during removal; stopped");
                            ResetWarehouseApply(c);
                        }
                    }
                    c.seedSyncBlocked.store(false);
                    c.lastWarehouseCounts = std::move(curCounts);
                    c.warehouseStableSinceMs = now;
                } else if (!c.warehouseStableSinceMs) {
                    c.warehouseStableSinceMs = now;
                } else if (now - c.warehouseStableSinceMs >= kWarehouseCellStableMs) {
                    cellsStable = true;
                }
            } else {
                c.warehouseStableSinceMs = 0;
            }
            const bool bagStable = (c.lastPlantMs == 0) || (now - c.lastPlantMs >= 3000);
            if (dueSeedSync) c.nextSeedSync = now + (c.manualSeedUntil ? 1500 : 5000);
            if (dueSeedSync && bagReadable) {
                auto catalog = home::SeedStocks(runtime, c.knownSeeds, c.seedIds, options, cells);
                // An unresolved row is not proof that the user deselected that stack.
                const bool allowClear = plotsStable && cellsStable && std::all_of(cells.begin(), cells.end(),
                    [&](const auto& cell) {
                        const auto it = c.knownSeeds.find(cell.item);
                        return it != c.knownSeeds.end() && it->second.config > 0 &&
                               catalog.at(it->second.crop).at(it->second.star).seed.item == cell.item;
                    });
                if (readable && !c.seedSyncBlocked.load() && refill && (!c.manualSeedUntil || allowClear)) {
                    if (!bagStable) {
                        // Defer warehouse operations until recent planting requests settle on the server.
                        c.nextSeedSync = std::min(c.nextSeedSync, c.lastPlantMs + 3000);
                    } else {
                        auto plan = home::PlanSeeds(settings, catalog, cells, allowClear);
                        c.manualSeedUntil = 0;
                        if (!plan.removals.empty() || !plan.additions.empty()) {
                            c.applySimple = true;
                            c.applyRemovals = std::move(plan.removals);
                            c.applyDuplicateKeep = std::move(plan.duplicateKeep);
                            c.applyTarget = std::move(plan.additions);
                            c.applyCounts.assign(c.applyTarget.size(), 0);
                            c.applyIndex = 0;
                            c.applyRemovedCount = 0;
                            c.applyWaiting = false;
                            c.applyNext = now;
                            c.applyDeadline = now + kWarehouseRefillDeadlineMs;
                            c.applyBusy.store(true);
                            c.applyStage = !c.applyRemovals.empty() ? 1 : 2;
                            std::scoped_lock lock(c.mutex);
                            c.cabinLogAdded.clear();
                            c.cabinLogSkipped.clear();
                        }
                    }
                }
                std::scoped_lock lock(c.mutex);
                c.seedCatalog = std::move(catalog);
            }
            // Manual clear and fixed Start share the same tail removal and confirmation rules.
            if (clearReq && !readable) {
                logLine(CABBIRD_CORE_LOG_LEVEL_V1_WARNING, "HomeAutomation: warehouse unavailable; clear skipped");
            } else if (clearReq && !c.applyStage) {
                c.applyStage = 1;
                c.applyBusy.store(true);
                c.applyNext = now;
                c.applyDeadline = now + kWarehouseClearDeadlineMs;
            }
            if (startFixed && c.applyStage == 0) {
                std::vector<int> chosen, counts;
                {
                    std::scoped_lock lock(c.mutex);
                    const auto& seeds = c.settings.replantSeeds;
                    const auto& quantities = c.settings.replantCounts;
                    for (std::size_t i = 0; i < seeds.size(); ++i) {
                        if (i >= quantities.size() || quantities[i] <= 0) continue;
                        chosen.push_back(seeds[i]);
                        counts.push_back(quantities[i]);
                    }
                }
                if (chosen.size() > static_cast<std::size_t>(cabbird::plugins::home::kSeedWarehouseSlots)) {
                    chosen.resize(static_cast<std::size_t>(cabbird::plugins::home::kSeedWarehouseSlots));
                    counts.resize(static_cast<std::size_t>(cabbird::plugins::home::kSeedWarehouseSlots));
                }
                if (chosen.empty()) {
                    logLine(CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                        "HomeAutomation: seed warehouse start: no seed or quantity configured, nothing to refill");
                } else if (!readable) {
                    logLine(CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                        "HomeAutomation: seed warehouse start: warehouse could not be read; start skipped");
                } else {
                    bool matches = sameOrder(cells, chosen) && counts.size() == cells.size();
                    if (matches) for (std::size_t i = 0; i < counts.size(); ++i)
                        if (counts[i] != cells[i].count) { matches = false; break; }
                    if (matches) {
                        logLine(CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                            "HomeAutomation: seed warehouse start: already filled as configured");
                    } else {
                        c.applyTarget = chosen;
                        c.applyCounts = counts;
                        c.applyIndex = 0;
                        c.applyWaiting = false;
                        c.applyNext = now;
                        c.applyDeadline = now + kWarehouseRefillDeadlineMs;
                        {
                            std::scoped_lock lock(c.mutex);
                            c.cabinLogAdded.clear();
                            c.cabinLogSkipped.clear();
                        }
                        c.applyBusy.store(true);
                        c.applyStage = cells.empty() ? 2 : 1;
                    }
                }
            }
            // Stage 1 confirms the exact GUID. Farming Kibos can consume another cell at any time.
            if (c.applyStage == 1) {
                const auto advance = [&](bool removed) {
                    if (removed) ++c.applyRemovedCount;
                    c.applyWaiting = false;
                    c.applyNext = now + kWarehouseRequestGapMs;
                    if (c.applySimple && ++c.applyIndex == c.applyRemovals.size()) {
                        c.applyIndex = 0;
                        c.applyStage = 2;
                    }
                };
                if (now >= c.applyDeadline) {
                    abortWarehouse("HomeAutomation: seed warehouse removal timed out");
                } else if (c.applyWaiting) {
                    if (readable && std::none_of(cells.begin(), cells.end(),
                        [&](const auto& cell) { return cell.guid == c.applyPendingGuid; })) {
                        advance(true);
                    } else if (now >= c.applyStepDeadline) {
                        abortWarehouse("HomeAutomation: seed warehouse removal confirmation timed out");
                    }
                } else if (readable && now >= c.applyNext) {
                    const auto remove = [&](const WarehouseSlot& cell) {
                        home::RemoveSeedWarehouseCell(runtime, cell);
                        c.applyPendingGuid = cell.guid;
                        c.applyWaiting = true;
                        c.applyStepDeadline = now + kWarehouseStepTimeoutMs;
                    };
                    if (c.applySimple) {
                        const auto [item, guid] = c.applyRemovals[c.applyIndex];
                        const auto target = std::find_if(cells.begin(), cells.end(),
                            [=](const auto& cell) { return cell.item == item && cell.guid == guid; });
                        const bool onlyStack = c.applyDuplicateKeep.contains(item) && std::count_if(cells.begin(), cells.end(),
                            [item](const auto& cell) { return cell.item == item; }) <= 1;
                        if (target == cells.end() || onlyStack) advance(false);
                        else if (plotsStable && bagStable) remove(*target);
                    } else if (cells.empty()) {
                        if (c.applyTarget.empty()) {
                            logLine(CABBIRD_CORE_LOG_LEVEL_V1_INFO, "HomeAutomation: seed warehouse clear done: removed " +
                                    std::to_string(c.applyRemovedCount) + " cells");
                            ResetWarehouseApply(c);
                        } else {
                            c.applyStage = 2;
                        }
                    } else if (cells.size() > 1 || cellsStable) {
                        remove(cells.back());
                    }
                }
            }
            // A new warehouse GUID need not match the bag GUID. Wait for both sides of the transfer.
            if (c.applyStage == 2) {
                if (c.applyWaiting) {
                    const bool gained = std::any_of(cells.begin(), cells.end(), [&](const auto& cell) {
                        if (cell.item != c.applyPendingItem) return false;
                        if (c.applyPendingGuid)
                            return cell.guid == c.applyPendingGuid && cell.count > c.applyPendingCount;
                        return cell.guid != 0 && !c.applyPendingOldGuids.contains(cell.guid) && cell.count > 0;
                    });
                    if (readable && gained && (c.applyPendingGuid ||
                        home::SeedBagDecreased(runtime, c.applyPendingItem, c.applyPendingBagCount))) {
                        auto seed = home::DescribeSeed(runtime, c.applyPendingItem);
                        std::scoped_lock lock(c.mutex);
                        c.cabinLogAdded.push_back({std::move(seed), c.applyPendingActual, c.applyPendingConfigured});
                        c.applyWaiting = false;
                        c.applyNext = now + kWarehouseRequestGapMs;
                    } else if (now >= c.applyStepDeadline) {
                        auto seed = home::DescribeSeed(runtime, c.applyPendingItem);
                        {
                            std::scoped_lock lock(c.mutex);
                            c.cabinLogSkipped.push_back({std::move(seed), 0, c.applyPendingConfigured, CabinSkipReason::Rejected});
                        }
                        abortWarehouse("HomeAutomation: seed warehouse write unconfirmed for item " +
                                       std::to_string(c.applyPendingItem) + "; refill stopped");
                    }
                } else if (now >= c.applyDeadline) {
                    abortWarehouse("HomeAutomation: seed warehouse refill timed out; stopped");
                } else if (readable && bagStable && now >= c.applyNext && c.applyIndex < c.applyTarget.size()) {
                    const int item = c.applyTarget[c.applyIndex];
                    const int configured = c.applyCounts[c.applyIndex];
                    const WarehouseSlot* existing{};
                    c.applyPendingOldGuids.clear();
                    for (const auto& cell : cells) {
                        if (cell.item != item) continue;
                        c.applyPendingOldGuids.insert(cell.guid);
                        if (!existing) existing = &cell;
                    }
                    if (!existing && cells.size() >= home::kSeedWarehouseSlots) {
                        auto seed = home::DescribeSeed(runtime, item);
                        {
                            std::scoped_lock lock(c.mutex);
                            c.cabinLogSkipped.push_back({std::move(seed), 0, configured, CabinSkipReason::Full});
                        }
                        abortWarehouse("HomeAutomation: seed warehouse full; refill stopped before item " + std::to_string(item));
                    } else {
                        c.applyPendingGuid = existing ? existing->guid : 0;
                        const int actual = home::AddSeedWarehouseOne(runtime, item, configured, c.applyPendingGuid,
                                                                     c.applyPendingBagCount);
                        ++c.applyIndex;
                        c.applyNext = now + kWarehouseRequestGapMs;
                        if (actual > 0) {
                            c.applyPendingItem = item;
                            c.applyPendingConfigured = configured;
                            c.applyPendingActual = actual;
                            c.applyPendingCount = existing ? existing->count : 0;
                            c.applyWaiting = true;
                            c.applyStepDeadline = now + kWarehouseStepTimeoutMs;
                        } else {
                            auto seed = home::DescribeSeed(runtime, item);
                            std::scoped_lock lock(c.mutex);
                            c.cabinLogSkipped.push_back({std::move(seed), 0, configured});
                        }
                    }
                }
                if (c.applyStage == 2 && c.applyIndex >= c.applyTarget.size() && !c.applyWaiting && readable) {
                    finishWarehouse();
                }
            }
            if (readable) {
                std::scoped_lock lock(c.mutex);
                c.warehouseSlots = *snapshot;
            }
        } catch (...) {
            if (c.applySimple) c.seedSyncBlocked.store(true);
            ResetWarehouseApply(c);
            c.manualSeedUntil = 0;
            c.nextSeedSync = now + 30000;
            throw;
        }
        c.initialized = c.native.owner != 0;
        c.lastError.clear();
        { std::scoped_lock lock(c.mutex); c.reading = reading; }
        return Ok();
    } catch (const std::exception& e) {
        Failure(c, e.what());
        return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
    } catch (...) {
        Failure(c, "Home action failed");
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

void CABBIRD_CALL Update(void* raw, double delta) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        if (!c.running.load()) return;
        if (c.care) kibo_care_embed::Update(c.care, delta);
        c.mill.Update(c.il2cpp);
        c.workshop.Update(c.il2cpp);
        CabbirdWindowStateV1 state{sizeof(state)};
        if (c.windows->state && Succeeded(c.windows->state(c.windows->user, c.window, &state)) && !state.open) {
            c.visible.store(false);
            c.farmingVisible.store(false);
            c.hotkeys.CancelCapture();
        }
        { std::scoped_lock lock(c.mutex); c.effective = c.settings; }
        c.muteRewards.store(c.muteSetting.load());
        if (!c.voiceSetting.load()) c.voiceMute.Disable();
        c.hotkeys.Update();
        const auto nowMs = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        const auto hasRecent = [nowMs](const auto& map) {
            for (const auto& [key, deadline] : map)
                if (nowMs < deadline + 10000ULL) return true;
            return false;
        };
        bool active{}, onlySimpleSeedSettings{};
        {
            std::scoped_lock lock(c.mutex);
            active = c.effective.Active() || hasRecent(c.native.harvest) ||
                     hasRecent(c.native.ranch) || hasRecent(c.native.drops);
            onlySimpleSeedSettings = !c.effective.water && !c.effective.harvest && !c.effective.replant &&
                                     !c.effective.ranch && !c.effective.collect &&
                                     (c.effective.simpleSeedWarehouse || c.manualSeedUntil);
        }
        const bool voiceChanged = c.voiceRevision.load() != c.voiceHandled.load();
        if (!active && !c.visible.load() && !c.collectRequested.load() && !c.farmRequested.load() &&
            !c.inventoryRequested.load() && !voiceChanged && !c.sellRequest.load() && !c.sellRunning.load() &&
            !WarehouseBusy(c) && !c.manualSeedUntil) {
            c.plotsStableSinceMs = c.warehouseStableSinceMs = 0;
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now < c.next) return;
        const bool warehouseBusy = c.applyBusy.load();
        const bool onlySimpleSeeds = !c.visible.load() && !WarehouseBusy(c) && !c.sellRunning.load() &&
            !c.collectRequested.load() && !c.farmRequested.load() && !c.inventoryRequested.load() && onlySimpleSeedSettings;
        c.next = now + (c.sellRunning.load() ? std::chrono::milliseconds(60)
                                             : warehouseBusy ? std::chrono::milliseconds(kWarehouseRequestGapMs)
                                             : onlySimpleSeeds ? std::chrono::milliseconds(1500)
                                                               : std::chrono::milliseconds(400));
        static_cast<void>(c.il2cpp->with_runtime_v2(c.il2cpp->user, GameWork, &c));
    } catch (...) { Failure(c, "Home update failed"); }
}

CabbirdStatusV1 CABBIRD_CALL Cleanup(void* raw) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        c.running.store(false);
        // Every part is cleaned up, even after one of them failed.
        const bool holds = c.hotkeys.ReleaseHolds();
        c.collectRequested.store(false); c.farmRequested.store(false); c.inventoryRequested.store(false); c.sellRequest.store(false); c.sellRunning.store(false);
        c.sellScanRequest.store(false);
        c.clearWarehouseRequested.store(false);
        c.syncSeeds.store(false);
        c.manualSeedUntil = 0;
        c.seedSyncBlocked.store(false);
        c.farmingVisible.store(false);
        c.applyWarehouseRequested.store(false);
        ResetWarehouseApply(c);
        c.next = {};
        c.nextSeedSync = 0;
        c.lastPlantMs = 0;
        c.warehouseStableSinceMs = 0;
        c.plotsStableSinceMs = 0;
        c.lastCropCounts = {};
        c.lastWarehouseCounts.clear();
        c.knownSeeds.clear();
        {
            std::scoped_lock lock(c.mutex);
            c.reading = {};
            c.seedCatalog.clear();
            c.seedOptions.clear();
            c.warehouseSlots.clear();
            c.cabinLogAdded.clear();
            c.cabinLogSkipped.clear();
            c.sellPhase = 0;
            c.sellNext = c.sellDeadline = c.sellCloseUntil = {};
            c.sellNotice.clear();
        }
        const bool hooks = c.mute.Stop();
        const bool voiceHooks = c.voiceMute.Stop();
        bool parts = true;
        const auto clean = [&](auto&& step) { try { step(); } catch (...) { parts = false; } };
        clean([&] { c.native.Clear(); });
        clean([&] { c.mill.Cleanup(); });
        clean([&] { c.workshop.Cleanup(); });
        c.initialized = false;
        return holds && hooks && voiceHooks && parts ? Ok() : Status(CABBIRD_STATUS_V1_FAILED);
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}

void DrawSellSection(const CabbirdUiServiceV1* ui, Context& c) {
    if (!ui->separator || !ui->slider_float || !ui->begin_child || !ui->end_child || !ui->text || !ui->button_enabled) return;
    Settings settings;
    std::vector<cabbird::plugins::home::SellEntry> items;
    std::string notice;
    bool valid;
    { std::scoped_lock lock(c.mutex); settings = c.settings; items = c.sellItems; notice = c.sellNotice; valid = c.sellValid; }
    ui->separator(ui->user);
    ui->text(ui->user, StringView(c.text.Text("sell.title", "Auto sell goods")));
    if (ui->button_enabled(ui->user, StringView(c.text.Text("sell.scan", "Scan sellable goods")), 0, 0, !c.sellRunning.load()))
        c.sellScanRequest.store(true);
    if (!valid && notice.empty()) ui->text(ui->user, StringView(c.text.Text("sell.scan_hint", "Click Scan to read the sellable goods list.")));
    ui->text(ui->user, StringView(c.text.Text("sell.hint2", "Sorted by today's change, highest first; tick goods and press Sell the ticked goods now to submit.")));
    if (!notice.empty()) ui->text(ui->user, StringView(notice));
    if (ui->button_enabled(ui->user, StringView(c.text.Text("sell.action", "Sell the ticked goods now")), 0, 0, valid && !c.sellRunning.load()))
        c.sellRequest.store(true);
    const bool listOpen = ui->begin_child(ui->user, StringView("home-auto-sell-list"), 0, 260, 0);
    if (listOpen) {
        for (const auto& item : items) {
            if (item.num <= 0) continue;
            std::int32_t chosen = std::find(settings.sellGoods.begin(), settings.sellGoods.end(), item.id) != settings.sellGoods.end();
            const std::string sign = item.change > 0 ? "+" : "";
            const double factor = static_cast<double>(100 + item.change) / 100.0;
            const long long unit = item.price > 0 ? std::llround(static_cast<double>(item.price) * factor) : 0;
            const long long total = unit * static_cast<long long>(item.num);
            std::string label = item.name + "  x" + std::to_string(item.num);
            if (item.price > 0) {
                const std::string unitText = std::to_string(unit), totalText = std::to_string(total);
                const std::string_view priceArgs[]{unitText, totalText};
                label += c.text.Format("sell.item.prices", "  Unit price today {0}  Estimated total {1}", priceArgs);
            }
            const std::string changeText = sign + std::to_string(item.change) + "%";
            const std::string_view changeArgs[]{changeText};
            label += "  " + c.text.Format("sell.item.change", "Change {0}", changeArgs) + "###home-sell-" + std::to_string(item.id);
            if (ui->checkbox(ui->user, StringView(label), &chosen)) {
                std::scoped_lock lock(c.mutex);
                auto& goods = c.settings.sellGoods;
                auto at = std::find(goods.begin(), goods.end(), item.id);
                if (chosen) { if (at == goods.end()) goods.push_back(item.id); }
                else if (at != goods.end()) goods.erase(at);
                c.config.Queue(Json(c.settings));
            }
        }
    }
    ui->end_child(ui->user);
}

void DrawCabin(Context& c, const CabbirdUiServiceV1* ui, bool simple) {
    if (!ui->text || !ui->button || !ui->button_enabled || !ui->same_line) return;
    using cabbird::plugins::home::CabinLogEntry;
    using cabbird::plugins::home::WarehouseSlot;
    std::vector<WarehouseSlot> slots;
    std::vector<CabinLogEntry> logAdded, logSkipped;
    {
        std::scoped_lock lock(c.mutex);
        slots = c.warehouseSlots;
        logAdded = c.cabinLogAdded;
        logSkipped = c.cabinLogSkipped;
    }
    const bool busy = WarehouseBusy(c);
    const auto& text = c.text;
    const auto star = [&](int value) {
        const std::string number = std::to_string(value);
        const std::string_view arguments[]{number};
        return text.Format("cabin.star", "{0} star", arguments);
    };
    const auto joinLog = [&](const std::vector<CabinLogEntry>& list, bool added) {
        if (list.empty()) return std::string(text.Text("cabin.log_none", "None"));
        std::string joined;
        for (const auto& entry : list) {
            const auto& seed = entry.seed;
            const std::string grade = seed.star > 0 ? " " + star(seed.star) : std::string{};
            std::string item = seed.name + grade;
            if (added) {
                item += " ×" + std::to_string(entry.actual);
                if (entry.configured > entry.actual) {
                    const std::string configured = std::to_string(entry.configured);
                    const std::string_view arguments[]{configured};
                    item += text.Format("cabin.log_capped", " (configured {0}, capped by owned)", arguments);
                }
            } else {
                if (entry.configured > 0) item += " ×" + std::to_string(entry.configured);
                using Reason = CabinLogEntry::CabinSkipReason;
                switch (entry.reason) {
                case Reason::Missing: item += text.Text("cabin.log_missing", " (not in bag)"); break;
                case Reason::Full: item += text.Text("cabin.log_full", " (warehouse full)"); break;
                case Reason::Rejected: item += text.Text("cabin.log_rejected", " (write unconfirmed)"); break;
                }
            }
            joined += (joined.empty() ? "" : ", ") + item;
        }
        return joined;
    };
    ui->text(ui->user, StringView(text.Text("cabin.title", "Seed warehouse")));
    // Live view of the game's seed warehouse: 12 cells laid out in two rows of six.
    const bool canTable = ui->begin_table && ui->table_next_row && ui->table_next_column && ui->end_table;
    if (canTable && ui->begin_table(ui->user, StringView("cabin-warehouse-grid"), 6,
            CABBIRD_UI_TABLE_V1_SIZING_STRETCH_PROP, 0, 0)) {
        for (int slot = 0; slot < cabbird::plugins::home::kSeedWarehouseSlots; ++slot) {
            if (slot % 6 == 0) ui->table_next_row(ui->user);
            if (!ui->table_next_column(ui->user)) continue;
            std::string cell = std::to_string(slot + 1) + ".";
            if (static_cast<std::size_t>(slot) < slots.size()) {
                const auto& entry = slots[static_cast<std::size_t>(slot)];
                cell += " " + entry.name;
                if (entry.star > 0) cell += " " + star(entry.star);
                cell += " ×" + std::to_string(entry.count);
            } else {
                cell += " " + std::string(text.Text("cabin.slot_empty", "Empty"));
            }
            ui->text(ui->user, StringView(cell));
        }
        ui->end_table(ui->user);
    } else {
        std::string row;
        for (int slot = 0; slot < cabbird::plugins::home::kSeedWarehouseSlots; ++slot) {
            if (slot % 6 == 0 && slot > 0) { ui->text(ui->user, StringView(row)); row.clear(); }
            std::string cell = std::to_string(slot + 1) + ".";
            if (static_cast<std::size_t>(slot) < slots.size()) {
                const auto& entry = slots[static_cast<std::size_t>(slot)];
                cell += " " + entry.name;
                if (entry.star > 0) cell += " " + star(entry.star);
                cell += " ×" + std::to_string(entry.count);
            } else {
                cell += " " + std::string(text.Text("cabin.slot_empty", "Empty"));
            }
            row += (row.empty() ? "" : "  |  ") + cell;
        }
        if (!row.empty()) ui->text(ui->user, StringView(row));
    }
    if (ui->button_enabled(ui->user, StringView(text.Text("cabin.start", "Start")), 0, 0, !busy && !simple))
        c.applyWarehouseRequested.store(true);
    if (busy) {
        ui->same_line(ui->user, 0, -1);
        ui->text(ui->user, StringView(text.Text("cabin.applying", "Writing the seed warehouse...")));
    }
    if (ui->separator) ui->separator(ui->user);
    ui->text(ui->user, StringView(text.Text("cabin.log", "Seed warehouse log")));
    ui->text(ui->user, StringView(std::string(text.Text("cabin.log_added", "Added: ")) + joinLog(logAdded, true)));
    ui->text(ui->user, StringView(std::string(text.Text("cabin.log_failed", "Failed: ")) + joinLog(logSkipped, false)));
}


void DrawSimpleSeeds(Context& c, const CabbirdUiServiceV1* ui, Settings& settings) {
    const auto& text = c.text;
    int enabled = settings.simpleSeedWarehouse;
    if (ui->checkbox(ui->user, StringView(text.Text("seed.auto", "Simple mode")), &enabled)) {
        settings.simpleSeedWarehouse = enabled != 0;
        SetToggle(c, &Settings::simpleSeedWarehouse, settings.simpleSeedWarehouse, false);
    }
    if (enabled) c.replantSeedsExpanded = false;
    const auto fixed = c.replantSeedsExpanded
        ? text.Text("settings.replant_seeds_collapse", "Collapse seed settings")
        : text.Text("settings.replant_seeds_expand", "Expand seed settings");
    if (ui->button_enabled(ui->user, StringView(fixed), 0, 0, !enabled))
        c.replantSeedsExpanded = !c.replantSeedsExpanded;
    ui->same_line(ui->user, 0, -1);
    const auto fold = c.simpleExpanded ? text.Text("seed.hide", "Collapse simple settings")
                                       : text.Text("seed.show", "Simple mode settings");
    if (ui->button(ui->user, StringView(fold), 0, 0)) c.simpleExpanded = !c.simpleExpanded;
    if (!c.simpleExpanded) return;
    home::SeedCatalog catalog;
    { std::scoped_lock lock(c.mutex); catalog = c.seedCatalog; }
    bool changed{};
    auto& order = settings.simpleSeedStarOrder;
    const auto label = order ? text.Text("seed.low", "Low stars first") : text.Text("seed.high", "High stars first");
    if (ui->button(ui->user, StringView(label), 0, 0)) {
        order = 1 - order;
        changed = true;
    }
    ui->same_line(ui->user, 0, -1);
    const auto syncLabel = text.Text("seed.sync", "Refill farming cabin now");
    if (ui->button_enabled(ui->user, StringView(syncLabel), 0, 0,
                           !WarehouseBusy(c))) c.syncSeeds.store(true);
    const auto legend = text.Text("seed.stock", "(Bag / stored)");
    const auto& fields = c.seedFields;
    if (fields.TextWidth(label) + fields.TextWidth(legend) +
        fields.TextWidth(syncLabel) + 48 * fields.scale <= fields.available)
        ui->same_line(ui->user, 0, -1);
    ui->text(ui->user, StringView(legend));
    const auto check = ui->struct_size >= offsetof(CabbirdUiServiceV1, checkbox_square) + sizeof(ui->checkbox_square) &&
                       ui->checkbox_square ? ui->checkbox_square : ui->checkbox;
    const auto stock = [](const home::SeedStock& entry) {
        return " (" + std::to_string(entry.bag) + "/" + std::to_string(entry.stored) + ")";
    };
    const auto stockCheck = [&](const std::string& name, const std::string& counts, const std::string& id, int& value) {
        // Keep both numbers in their own star column even when zoom leaves no room beside the check.
        const bool wrap = !counts.empty() && fields.TextWidth(name + counts) + 36 * fields.scale > fields.available / 6;
        const bool toggled = check(ui->user, StringView(name + (wrap ? "" : counts) + id), &value) != 0;
        if (wrap) ui->text(ui->user, StringView(counts));
        return toggled;
    };
    auto& crops = settings.simpleSeedCrops;
    if (ui->begin_table && ui->table_next_row && ui->table_next_column && ui->end_table &&
        ui->begin_table(ui->user, StringView("simple-seed-stocks"), 6, CABBIRD_UI_TABLE_V1_NONE, 0, 0)) {
        for (const auto& [id, stars] : catalog) {
            const auto suffix = "###crop-" + std::to_string(id);
            auto it = std::find_if(crops.begin(), crops.end(), [id](const auto& entry) { return entry.cropId == id; });
            int availableMask{};
            for (const auto& entry : stars) availableMask |= 1 << (entry.first - 1);
            int selected = it != crops.end();
            ui->table_next_row(ui->user);
            if (ui->table_next_column(ui->user)) {
                const auto& first = stars.begin()->second;
                if (stockCheck(first.seed.name, stars.size() == 1 ? stock(first) : "", suffix, selected)) {
                    if (selected) it = crops.insert(crops.end(), {id, 0x1F});
                    else { crops.erase(it); it = crops.end(); }
                    changed = true;
                }
            }
            for (int star = 1; star <= 5; ++star) {
                if (!ui->table_next_column(ui->user) || stars.size() == 1) continue;
                const auto entry = stars.find(star);
                if (entry == stars.end()) continue;
                const int bit = 1 << (star - 1);
                int checked = selected && (it->starsMask & bit);
                const auto number = std::to_string(star);
                if (stockCheck(number + "★", stock(entry->second), suffix + "-" + number, checked)) {
                    if (!selected) { it = crops.insert(crops.end(), {id, 0}); selected = 1; }
                    it->starsMask ^= bit;
                    if (!(it->starsMask & availableMask)) { crops.erase(it); it = crops.end(); selected = 0; }
                    changed = true;
                }
            }
        }
        ui->end_table(ui->user);
    }
    if (changed) {
        std::scoped_lock lock(c.mutex);
        c.settings.simpleSeedStarOrder = order;
        c.settings.simpleSeedCrops = std::move(crops);
        c.seedSyncBlocked.store(false);
        c.config.Queue(Json(c.settings));
    }
}

std::string SeedGroupName(const std::string& name) {
    static constexpr std::array<std::string_view, 5> prefixes{  // i18n-data: seed quality prefixes in game item names
        "普通", "优质", "卓越", "完美", "臻品"};  // i18n-data: seed quality prefixes in game item names
    for (const auto prefix : prefixes)
        if (name.size() > prefix.size() && name.compare(0, prefix.size(), prefix.data(), prefix.size()) == 0)
            return name.substr(prefix.size());
    return name;
}

template<class Features, class Farming, class Care>
void DrawHomeTabs(Context& c, const CabbirdUiServiceV1* ui, Features&& features, Farming&& farming, Care&& care) {
    if (!ui->begin_tab_bar || !ui->end_tab_bar || !ui->begin_tab_item || !ui->end_tab_item) return;
    if (!ui->begin_tab_bar(ui->user, StringView("home-automation-tabs"), 0)) return;
    struct EndBar { const CabbirdUiServiceV1* ui; ~EndBar() { ui->end_tab_bar(ui->user); } } bar{ui};
    const auto tab = [&](std::string title, auto&& body) {
        const auto label = title + "###" + title;
        if (ui->begin_tab_item(ui->user, StringView(label), nullptr, 0, 1)) {
            struct EndItem { const CabbirdUiServiceV1* ui; ~EndItem() { ui->end_tab_item(ui->user); } } item{ui};
            body();
        }
    };
    tab(std::string(c.text.Text("tab.features", "Features")), features);
    tab(std::string(c.text.Text("mill.title", "Stone mill")), [&] { c.mill.Draw(ui); });
    tab(std::string(c.text.Text("tab.farming", "Farming")), farming);
    tab(std::string(c.text.Text("workshop.title", "Workshop")), [&] { c.workshop.Draw(ui); });
    tab(std::string(c.text.Text("tab.care", "Kibo petting")), care);
    tab(std::string(c.text.Text("tab.auto-sell", "Auto sell")), [&] { DrawSellSection(ui, c); });
    bool hotkeysDrawn{};
    tab(std::string(c.text.Text("hotkeys.title", "Hotkeys")), [&] { hotkeysDrawn = true; c.hotkeys.Draw(ui, false); });
    if (!hotkeysDrawn) c.hotkeys.CancelCapture();
}

void CABBIRD_CALL Draw(void* raw, const CabbirdUiServiceV1* ui) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        if (!ui || ui->struct_size < offsetof(CabbirdUiServiceV1, set_next_item_width) + sizeof(ui->set_next_item_width) ||
            !ui->checkbox || !ui->button || !ui->button_enabled || !ui->same_line || !ui->text) return;
        const WindowFrame frame(c.windows, c.window);
        c.visible.store(static_cast<bool>(frame));
        if (!frame) {
            c.farmingVisible.store(false);
            c.hotkeys.CancelCapture();
            if (c.care) kibo_care_embed::WindowHidden(*c.care);
            return;
        }
        bool careDrawn{}, farmDrawn{};
        DrawHomeTabs(c, ui,
            [&] {
                Settings settings;
                Reading reading;
                { std::scoped_lock lock(c.mutex); settings = c.settings; reading = c.reading; }
                const auto toggle = [&](const char* key, const char* fallback, bool Settings::* member) {
                    std::int32_t selected = settings.*member;
                    if (ui->checkbox(ui->user, StringView(c.text.Text(key, fallback)), &selected))
                        SetToggle(c, member, selected != 0, false);
                };
                toggle("settings.ranch", "Auto collect ranch", &Settings::ranch);
                toggle("settings.collect", "Auto collect home rewards", &Settings::collect);
                std::int32_t mute = c.muteSetting.load();
                if (ui->checkbox(ui->user, StringView(c.text.Text("settings.mute", "No reward or EXP popups when claiming")), &mute))
                    SetMute(c, mute != 0, false);
                if (mute && c.muteFailed.load()) {
                    ui->text(ui->user, StringView(c.text.Text("mute.failed", "Reward or EXP popups cannot be muted; check the log")));
                } else if (mute) {
                    const auto blocked = std::to_string(cabbird::plugins::home::MuteWindow::Blocked());
                    const std::string_view argument[]{blocked};
                    ui->text(ui->user, StringView(c.text.Format("mute.count", "Reward windows muted: {0}", argument)));
                    const auto experience = std::to_string(cabbird::plugins::home::MuteWindow::ExperienceBlocked());
                    const std::string_view experienceArgument[]{experience};
                    ui->text(ui->user, StringView(c.text.Format("mute.exp_count", "Home EXP popups muted: {0}", experienceArgument)));
                }
                if (ui->button_enabled(ui->user, StringView(c.text.Text("action.collect", "Collect home rewards")), 0, 0, reading.valid))
                    c.collectRequested.store(true);
                if (reading.valid) {
                    const auto now = std::chrono::duration_cast<std::chrono::seconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count();
                    if (reading.ranchDrops || reading.eggs) {
                        const auto drops = std::to_string(reading.ranchDrops), eggs = std::to_string(reading.eggs);
                        const std::string_view arguments[]{drops, eggs};
                        ui->text(ui->user, StringView(c.text.Format("ranch.counts", "Ranch drops {0} / Eggs {1}", arguments)));
                    }
                    for (const auto& product : reading.production) {
                        const auto amount = std::to_string(product.amount), total = std::to_string(product.total);
                        auto status = product.claimable ? std::string(c.text.Text("production.claimable", "Ready to collect")) : std::string{};
                        if (status.empty()) {
                            if (product.finish) {
                                const auto remaining = product.finish > static_cast<std::uint64_t>(now) ? product.finish - now : 0;
                                char display[48]{};
                                std::snprintf(display, sizeof(display), "%llu:%02llu:%02llu", remaining / 3600,
                                    (remaining / 60) % 60, remaining % 60);
                                status = display;
                            } else status = c.text.Text("production.active", "Producing");
                        }
                        const std::string_view arguments[]{product.name, amount, total, status};
                        ui->text(ui->user, StringView(c.text.Format("production.row", "{0} / {1} of {2} / {3}", arguments)));
                    }
                }
                if (reading.failed) ui->text(ui->user,
                    StringView(c.text.Text("action.failed", "Cannot run home actions; check the log")));
            },
            [&] {
                farmDrawn = true;
                Settings settings;
                Reading reading;
                std::set<std::string> seedGroupsOpen;
                { std::scoped_lock lock(c.mutex); settings = c.settings; reading = c.reading; seedGroupsOpen = c.seedGroupsOpen; }
                const auto toggle = [&](const char* key, const char* fallback, bool Settings::* member) {
                    std::int32_t selected = settings.*member;
                    if (ui->checkbox(ui->user, StringView(c.text.Text(key, fallback)), &selected))
                        SetToggle(c, member, selected != 0, false);
                };
                toggle("settings.water", "Auto water", &Settings::water);
                toggle("settings.harvest", "Auto harvest", &Settings::harvest);
                std::int32_t replantOn = settings.replant ? 1 : 0;
                if (ui->checkbox(ui->user, StringView(c.text.Text("settings.replant", "Auto replant")), &replantOn))
                    SetToggle(c, &Settings::replant, replantOn != 0, false);
                ui->same_line(ui->user, 0, -1);
                if (ui->button_enabled(ui->user, StringView(c.text.Text("settings.clear_seed_warehouse", "Clear seed warehouse")), 0, 0,
                        !WarehouseBusy(c)))
                    c.clearWarehouseRequested.store(true);
                c.seedFields.Measure(ui);
                DrawSimpleSeeds(c, ui, settings);
                if (c.replantSeedsExpanded) {
                    std::vector<cabbird::plugins::home::SeedOption> options;
                    std::vector<int> selected, quantities;
                    {
                        std::scoped_lock lock(c.mutex);
                        options = c.seedOptions;
                        selected = c.settings.replantSeeds;
                        quantities = c.settings.replantCounts;
                    }
                    ui->text(ui->user, StringView(c.text.Text("settings.replant_seeds_hint",
                        "Fixed replant: enter how many to replant for each seed (0 or empty = not used; used in the order entered; all 0 = original automatic choice)")));
                    std::vector<std::pair<std::string, std::vector<cabbird::plugins::home::SeedOption>>> groups;
                    for (const auto& option : options) {
                        const auto group = SeedGroupName(option.name);
                        auto at = std::find_if(groups.begin(), groups.end(),
                            [&](const auto& entry) { return entry.first == group; });
                        if (at == groups.end()) {
                            groups.push_back({group, {}});
                            at = std::prev(groups.end());
                        }
                        at->second.push_back(option);
                    }
                    for (const auto& [group, members] : groups) {
                        const auto picked = std::count_if(members.begin(), members.end(), [&](const auto& option) {
                            return std::find(selected.begin(), selected.end(), option.itemId) != selected.end();
                        });
                        std::string label = group + " (" + std::to_string(picked) + "/" + std::to_string(members.size()) + ")";
                        label += seedGroupsOpen.count(group) ? " ▲##farm-seed-group-" : " ▼##farm-seed-group-";
                        label += group;
                        if (ui->button(ui->user, StringView(label), 0, 0)) {
                            {
                                std::scoped_lock lock(c.mutex);
                                if (c.seedGroupsOpen.count(group)) c.seedGroupsOpen.erase(group);
                                else c.seedGroupsOpen.insert(group);
                            }
                            if (seedGroupsOpen.count(group)) seedGroupsOpen.erase(group);
                            else seedGroupsOpen.insert(group);
                        }
                        if (!seedGroupsOpen.count(group)) continue;
                        for (const auto& option : members) {
                            const auto at = std::find(selected.begin(), selected.end(), option.itemId);
                            int quantity = at != selected.end() &&
                                    static_cast<std::size_t>(at - selected.begin()) < quantities.size()
                                ? quantities[static_cast<std::size_t>(at - selected.begin())] : 0;
                            const auto seedLabel = option.name + " ×" + std::to_string(option.count);
                            auto& fields = c.seedFields;
                            const auto width = std::max(72.f * fields.scale, fields.digit * 6 + 20.f * fields.scale);
                            ui->text(ui->user, StringView(seedLabel));
                            if (fields.TextWidth(seedLabel) + width + 8 * fields.scale <= fields.available)
                                ui->same_line(ui->user, 0, -1);
                            const auto id = "##farm-seed-qty-" + std::to_string(option.itemId);
                            if (ui->input_text && ui->set_next_item_width) {
                                if (fields.Quantity(id, quantity, 999999999, width))
                                    SetReplantQuantity(c, option.itemId, quantity);
                            } else if (ui->input_uint32) {
                                auto value = static_cast<std::uint32_t>(quantity);
                                if (ui->set_next_item_width) ui->set_next_item_width(ui->user, fields.Input());
                                if (ui->input_uint32(ui->user, StringView(id), &value, 1, 10))
                                    SetReplantQuantity(c, option.itemId, static_cast<int>(std::min(value, 999999999u)));
                            }
                        }
                    }
                    if (options.empty())
                        ui->text(ui->user, StringView(c.text.Text("settings.replant_seeds_empty", "No seeds in the bag")));
                }
                if (settings.replant || c.replantSeedsExpanded || settings.simpleSeedWarehouse || c.simpleExpanded) {
                    if (ui->separator) ui->separator(ui->user);
                    DrawCabin(c, ui, settings.simpleSeedWarehouse);
                }
                std::int32_t voice = c.voiceSetting.load();
                if (ui->checkbox(ui->user, StringView(c.text.Text("settings.harvest-voice", "Mute automatic harvest voices")), &voice))
                    SetHarvestVoice(c, voice != 0);
                if (voice && c.voiceFailed.load())
                    ui->text(ui->user, StringView(c.text.Text("voice.failed", "Automatic harvest voices cannot be muted; check the log")));
                if (ui->button_enabled(ui->user, StringView(c.text.Text("action.farm", "Water, harvest and replant")), 0, 0, reading.valid))
                    c.farmRequested.store(true);
                if (ui->button_enabled(ui->user, StringView(c.text.Text("action.inventory", "Plant the most abundant inventory seed")), 0, 0, reading.valid))
                    c.inventoryRequested.store(true);
                if (reading.valid) {
                    std::array<std::string, 4> counts;
                    std::array<std::string_view, 4> countArguments;
                    for (std::size_t i{}; i < counts.size(); ++i) {
                        counts[i] = std::to_string(reading.crops[i]);
                        countArguments[i] = counts[i];
                    }
                    ui->text(ui->user, StringView(c.text.Format("farm.counts",
                        "Growing {0} / Dry {1} / Ready {2} / Empty {3}", countArguments)));
                    if (reading.nextCrop) {
                        const auto now = std::chrono::duration_cast<std::chrono::seconds>(
                            std::chrono::system_clock::now().time_since_epoch()).count();
                        const auto remaining = reading.nextCrop > static_cast<std::uint64_t>(now) ? reading.nextCrop - now : 0;
                        char display[48]{};
                        std::snprintf(display, sizeof(display), "%llu:%02llu:%02llu", remaining / 3600,
                            (remaining / 60) % 60, remaining % 60);
                        const std::string_view argument[]{std::string_view(display)};
                        ui->text(ui->user, StringView(c.text.Format("farm.next", "Next crop: {0}", argument)));
                    }
                }
                if (reading.failed) ui->text(ui->user,
                    StringView(c.text.Text("action.failed", "Cannot run home actions; check the log")));
            },
            [&] {
                careDrawn = true;
                if (c.care) kibo_care_embed::DrawTab(*c.care, ui);
            });
        c.farmingVisible.store(farmDrawn);
        if (!careDrawn && c.care) kibo_care_embed::WindowHidden(*c.care);
    } catch (...) {}
}

CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output) return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        c->core = Query<CabbirdCoreServiceV1>(host, CABBIRD_CORE_SERVICE_V1_ID);
        const auto invocation = Host(host).Query<CabbirdIl2CppServiceV2>(CABBIRD_IL2CPP_SERVICE_V2_ID, 2);
        c->il2cpp = invocation && invocation.get()->struct_size >= sizeof(CabbirdIl2CppServiceV2) ? invocation.get() : nullptr;
        c->windows = Query<CabbirdWindowServiceV1>(host, CABBIRD_WINDOW_SERVICE_V1_ID);
        c->lifecycle = Query<CabbirdGameLifecycleServiceV1>(host, CABBIRD_GAME_LIFECYCLE_SERVICE_V1_ID);
        if (!c->core || !c->core->log || !c->il2cpp || !c->il2cpp->with_runtime_v2 ||
            !c->windows || !c->windows->register_window || !c->windows->release_window ||
            !c->windows->begin || !c->windows->end || !c->lifecycle ||
            !c->lifecycle->register_stop_cleanup || !c->lifecycle->unregister_stop_cleanup)
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        const auto boolean = Json{{"type", "boolean"}};
        auto schema = ObjectSchema({
            {"water", boolean}, {"harvest", boolean}, {"replant", boolean},
            {"ranch", boolean}, {"collect", boolean}, {"autoSell", boolean},
            {"sellChange", {{"type", "integer"}, {"minimum", 0}, {"maximum", 100}}},
            {"sellGoods", {{"type", "array"}, {"maxItems", 2000}, {"items", {{"type", "integer"}, {"minimum", 1}, {"maximum", 2147483647}}}}},
            {"replantSeeds", {{"type", "array"}, {"maxItems", 1000}, {"items", {{"type", "integer"}, {"minimum", 1}, {"maximum", 2147483647}}}}},
            {"replantCounts", {{"type", "array"}, {"maxItems", 1000}, {"items", {{"type", "integer"}, {"minimum", 0}, {"maximum", 999999999}}}}}});
        auto& props = schema["properties"];
        props["simpleSeedWarehouse"] = boolean;
        props["simpleSeedStarOrder"] = {{"type", "integer"}, {"minimum", 0}, {"maximum", 1}};
        const auto crop = ObjectSchema({
            {"cropId", {{"type", "integer"}, {"minimum", 1}, {"maximum", INT32_MAX}}},
            {"starsMask", {{"type", "integer"}, {"minimum", 0}, {"maximum", 31}}}});
        props["simpleSeedCrops"] = {{"type", "array"}, {"maxItems", 1000}, {"items", crop}};
        auto configured = c->config.Bind(host, "home-automation-settings", schema);
        if (!Succeeded(configured)) return configured;
        try {
            if (const auto saved = c->config.Read()) {
                c->settings = saved->get<Settings>();
                std::erase_if(c->settings.simpleSeedCrops, [](const auto& entry) { return !entry.starsMask; });
                // Keep the two replant arrays aligned; old configs without quantities keep only
                // entries that have a positive amount (none => old automatic choice).
                auto& ids = c->settings.replantSeeds;
                auto& counts = c->settings.replantCounts;
                counts.resize(ids.size(), 0);
                std::vector<int> keptIds, keptCounts;
                std::size_t dropped = 0;
                for (std::size_t i = 0; i < ids.size(); ++i) {
                    if (counts[i] <= 0) { ++dropped; continue; }
                    keptIds.push_back(ids[i]);
                    keptCounts.push_back(counts[i]);
                }
                if (dropped > 0 && keptIds.empty())
                    c->core->log(c->core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                        StringView("HomeAutomation: fixed-replant seeds from an older config had no quantities; cleared, please enter quantities again"));
                ids = std::move(keptIds);
                counts = std::move(keptCounts);
            }
        } catch (...) { c->core->log(c->core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
            StringView("HomeAutomation: invalid saved settings; using defaults")); }
        c->effective = c->settings;
        configured = c->muteConfig.Bind(host, "home-automation-reward-windows", ObjectSchema({{"mute", boolean}}));
        if (!Succeeded(configured)) return configured;
        try { if (const auto saved = c->muteConfig.Read()) c->muteSetting.store(saved->at("mute").get<bool>()); } catch (...) {}
        configured = c->voiceConfig.Bind(host, "home-automation-harvest-voice", ObjectSchema({{"mute", boolean}}));
        if (!Succeeded(configured)) return configured;
        try { if (const auto saved = c->voiceConfig.Read()) c->voiceSetting.store(saved->at("mute").get<bool>()); } catch (...) {}
        const auto hookService = Query<CabbirdUnityMethodHookServiceV1>(host, CABBIRD_UNITY_METHOD_HOOK_SERVICE_V1_ID);
        c->mute.Bind(hookService);
        c->voiceMute.Bind(hookService);
        std::size_t size{};
        configured = c->core->plugin_directory(c->core->user, nullptr, &size);
        if (!Succeeded(configured) && configured.code != CABBIRD_STATUS_V1_BUFFER_TOO_SMALL) return configured;
        std::string directory(size, '\0');
        configured = c->core->plugin_directory(c->core->user, directory.data(), &size);
        if (!Succeeded(configured)) return configured;
        while (!directory.empty() && directory.back() == '\0') directory.pop_back();
        const auto namesPath = std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(directory.data()), directory.size())) / "assets" / "names.json";
        // Shared exposes lookup only. Enumerate seed IDs once at load, then resolve them on Game.
        if (home_names::Shared().Load(namesPath)) {
            std::ifstream input(namesPath, std::ios::binary);
            const auto names = Json::parse(input, nullptr, false);
            if (names.contains("zh-CN") && names["zh-CN"].contains("item")) {
                for (const auto& [key, name] : names["zh-CN"]["item"].items()) {
                    // i18n-data: seed suffix in the packaged Chinese item table
                    if (!name.is_string() || !name.get_ref<const std::string&>().ends_with("\u79cd\u5b50")) continue;
                    int id{};
                    const auto [end, error] = std::from_chars(key.data(), key.data() + key.size(), id);
                    if (error == std::errc{} && end == key.data() + key.size()) c->seedIds.push_back(id);
                }
            }
        }
        home_names::Shared().SetLocale(c->text.Locale());
        configured = c->mill.Bind(host, c->text, c->core, &c->materials);
        if (!Succeeded(configured)) return configured;
        configured = c->workshop.Bind(host, c->text, c->core, &c->materials);
        if (!Succeeded(configured)) return configured;
        configured = BindHotkeys(*c, host);
        if (!Succeeded(configured)) return configured;
        configured = c->lifecycle->register_stop_cleanup(c->lifecycle->user, Cleanup, c.get(), &c->cleanup);
        if (!Succeeded(configured)) return configured;
        void* careRaw{};
        const auto careStatus = kibo_care_embed::Load(host, &careRaw);
        if (!Succeeded(careStatus)) {
            static_cast<void>(c->lifecycle->unregister_stop_cleanup(c->lifecycle->user, c->cleanup));
            return careStatus;
        }
        c->care = static_cast<kibo_care_embed::Context*>(careRaw);
        *output = c.release();
        return Ok();
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}
CabbirdStatusV1 CABBIRD_CALL Start(void* raw) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        const auto title = c.text.Text("window.title", "Home Automation");
        CabbirdWindowSpecV1 spec{sizeof(spec)};
        spec.id = StringView("home-automation");
        spec.title = StringView(title);
        spec.initial_width = 960; spec.initial_height = 680;
        spec.minimum_width = 480; spec.minimum_height = 300;
        spec.maximum_width = 8192; spec.maximum_height = 8192; spec.default_open = 1;
        const auto status = c.windows->register_window(c.windows->user, &spec, &c.window);
        if (Succeeded(status)) {
            c.running.store(true);
            c.voiceRevision.fetch_add(2);  // reconcile the saved voice preference once the worker runs
            if (c.care) {
                const auto careStatus = kibo_care_embed::Start(c.care);
                if (!Succeeded(careStatus)) {
                    c.running.store(false);
                    static_cast<void>(c.windows->release_window(c.windows->user, c.window));
                    c.window = {};
                    return careStatus;
                }
            }
        }
        return status;
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}
CabbirdStatusV1 CABBIRD_CALL Stop(void* raw, std::uint32_t) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        c.running.store(false);
        bool careStopped = true;
        if (c.care) {
            careStopped = Succeeded(kibo_care_embed::Stop(c.care, 0));
        }
        const bool hotkeysSaved = c.hotkeys.Stop();
        const bool saved = c.config.Stop();
        const bool muteSaved = c.muteConfig.Stop();
        const bool voiceSaved = c.voiceConfig.Stop();
        const bool millSaved = c.mill.Stop();
        const bool workshopSaved = c.workshop.Stop();
        if (c.initialized || !careStopped || !hotkeysSaved || !saved || !muteSaved || !voiceSaved || !millSaved || !workshopSaved) return Status(CABBIRD_STATUS_V1_FAILED);
        if (c.cleanup.id) {
            const auto status = c.lifecycle->unregister_stop_cleanup(c.lifecycle->user, c.cleanup);
            if (!Succeeded(status) && status.code != CABBIRD_STATUS_V1_NOT_FOUND) return status;
            c.cleanup = {};
        }
        if (c.window.id) {
            const auto status = c.windows->release_window(c.windows->user, c.window);
            if (!Succeeded(status) && status.code != CABBIRD_STATUS_V1_NOT_FOUND) return status;
            c.window = {};
        }
        return Ok();
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}
void CABBIRD_CALL Unload(void* raw) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        if (c.care) {
            kibo_care_embed::Unload(c.care);
            c.care = nullptr;
        }
        delete &c;
    } catch (...) {}
}
} // namespace

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1* descriptor) {
    if (!descriptor || descriptor->struct_size < sizeof(*descriptor) ||
        descriptor->api_major != CABBIRD_PLUGIN_API_V1_MAJOR) return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *descriptor = {sizeof(*descriptor), CABBIRD_PLUGIN_API_V1_MAJOR, CABBIRD_PLUGIN_API_V1_MINOR,
        StringView("cabbird.home-automation"), StringView("Home Automation"),
        StringView("Cabbird / Sakuya / YuFermion (Kibo Care)"), StringView("1.4.5"),
        Load, Start, Stop, Unload, Update, Draw};
    return Ok();
}
