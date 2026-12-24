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
#include <cstddef>
#include <cstdio>
#include <mutex>
#include <set>

namespace cabbird::plugins::home {
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Settings, water, harvest, replant, ranch, collect, autoSell, sellChange, sellGoods, replantSeeds, replantCounts)
}

namespace {
using namespace cabbird::plugins;
using namespace cabbird::plugins::automation;
using cabbird::sdk::Host;
using cabbird::sdk::Localizer;
using cabbird::sdk::Ok;

using Settings = cabbird::plugins::home::Settings;
using Reading = cabbird::plugins::home::Reading;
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
    std::mutex mutex;
    Settings settings, effective;
    Reading reading;
    std::vector<cabbird::plugins::home::SeedOption> seedOptions;
    std::set<std::string> seedGroupsOpen;
    bool replantSeedsExpanded{};  // master fold for the seed quantity list (default collapsed)
    // Our own seed-warehouse feature state.
    std::atomic_bool clearSeedWarehouseRequested{}, startSeedWarehouseRequested{}, seedWarehouseBusy{}, replantArmed{};
    int seedApplyStage{};  // 0 idle, 1 waiting for the warehouse to empty, 2 adding
    std::int64_t seedApplyDeadline{};
    std::vector<int> seedApplyItems, seedApplyAmounts;
    std::vector<std::string> seedApplyLabels, seedWarehouseLogAdded, seedWarehouseLogFailed;
    std::vector<cabbird::plugins::home::SeedWarehouseSlot> seedWarehouseSlots;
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
            if (list.size() >= static_cast<std::size_t>(cabbird::plugins::home::kSeedWarehouseSlots)) return;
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
        else if (auto* name = home_names::Shared().Find(home_names::Item, e.id)) e.name = *name;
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
                auto change = r.Read<int>(item, "finalPriceChangePercent", "System.Int32");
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
        if (!settings.replant) c.replantArmed.store(false);
        c.native.replantArmed = c.replantArmed.load() && settings.replant;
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
        const bool farm = c.farmRequested.exchange(false);
        const bool inventory = c.inventoryRequested.exchange(false);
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
        const auto reading = cabbird::plugins::home::Tick(runtime, c.native, settings,
            static_cast<std::uint64_t>(now), farm, collect, inventory, c.visible.load(), mute, voiceAllowed);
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
        try {
            auto options = cabbird::plugins::home::ListSeeds(runtime, settings.replantSeeds);
            std::scoped_lock lock(c.mutex);
            c.seedOptions = std::move(options);
        } catch (...) {}

        if (reading.valid && !reading.failed) {
            try {
                using cabbird::plugins::home::SeedWarehouseSlot;
                const auto samePlan = [](const std::vector<SeedWarehouseSlot>& cells,
                                         const std::vector<int>& items, const std::vector<int>& amounts) {
                    if (cells.size() != items.size() || cells.size() != amounts.size()) return false;
                    for (std::size_t i = 0; i < cells.size(); ++i)
                        if (cells[i].item != items[i] || cells[i].count != amounts[i]) return false;
                    return true;
                };
                const auto logLine = [&](CabbirdCoreLogLevelV1 level, const std::string& message) {
                    if (c.core && c.core->log) c.core->log(c.core->user, level, StringView(message));
                };
                if (c.clearSeedWarehouseRequested.exchange(false)) {
                    const auto cleared = cabbird::plugins::home::ClearSeedWarehouse(runtime);
                    logLine(CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                        "HomeAutomation: seed warehouse cleared " + std::to_string(cleared) + " cells");
                }
                if (c.startSeedWarehouseRequested.exchange(false) && c.seedApplyStage == 0) {
                    std::vector<int> items, amounts;
                    std::vector<std::string> labels;
                    {
                        std::scoped_lock lock(c.mutex);
                        const auto& seeds = c.settings.replantSeeds;
                        const auto& counts = c.settings.replantCounts;
                        for (std::size_t i = 0; i < seeds.size(); ++i) {
                            if (i >= counts.size() || counts[i] <= 0) continue;
                            items.push_back(seeds[i]); amounts.push_back(counts[i]);
                        }
                    }
                    if (items.size() > static_cast<std::size_t>(cabbird::plugins::home::kSeedWarehouseSlots)) {
                        items.resize(cabbird::plugins::home::kSeedWarehouseSlots);
                        amounts.resize(cabbird::plugins::home::kSeedWarehouseSlots);
                    }
                    for (const int item : items)
                        labels.push_back(cabbird::plugins::home::SeedItemName(runtime, item));
                    if (items.empty()) {
                        c.replantArmed.store(true);
                        logLine(CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                            "HomeAutomation: automatic replant armed (no fixed seed quantity)");
                    } else {
                        const auto current = cabbird::plugins::home::SeedWarehouseSnapshot(runtime);
                        if (samePlan(current, items, amounts)) {
                            c.replantArmed.store(true);
                            logLine(CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                                "HomeAutomation: seed warehouse already matches; replant armed");
                        } else {
                            c.seedApplyItems = items;
                            c.seedApplyAmounts = amounts;
                            c.seedApplyLabels = std::move(labels);
                            c.seedApplyDeadline = now + 15000;
                            c.seedWarehouseBusy.store(true);
                            if (!current.empty()) {
                                const auto cleared = cabbird::plugins::home::ClearSeedWarehouse(runtime);
                                logLine(CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                                    "HomeAutomation: seed warehouse cleared for refill: " + std::to_string(cleared));
                                c.seedApplyStage = 1;
                            } else {
                                c.seedApplyStage = 2;
                            }
                        }
                    }
                }
                if (c.seedApplyStage == 1) {
                    const auto current = cabbird::plugins::home::SeedWarehouseSnapshot(runtime);
                    if (current.empty()) c.seedApplyStage = 2;
                    else if (now >= c.seedApplyDeadline) {
                        logLine(CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                            "HomeAutomation: seed warehouse did not clear in time; order not applied");
                        c.seedApplyStage = 0;
                        c.seedWarehouseBusy.store(false);
                        c.seedApplyItems.clear(); c.seedApplyAmounts.clear(); c.seedApplyLabels.clear();
                    }
                }
                if (c.seedApplyStage == 2) {
                    std::vector<int> applied, appliedAmounts;
                    try {
                        cabbird::plugins::home::AddSeedWarehouse(runtime, c.seedApplyItems, c.seedApplyAmounts,
                            &applied, &appliedAmounts);
                    } catch (const std::exception& e) {
                        logLine(CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                            std::string("HomeAutomation: adding seeds failed: ") + e.what());
                    }
                    std::vector<std::string> added, failed;
                    for (std::size_t i = 0; i < c.seedApplyItems.size(); ++i) {
                        const bool ok = std::find(applied.begin(), applied.end(), c.seedApplyItems[i]) != applied.end();
                        (ok ? added : failed).push_back(i < c.seedApplyLabels.size()
                            ? c.seedApplyLabels[i] : std::string("#") + std::to_string(c.seedApplyItems[i]));
                    }
                    {
                        std::scoped_lock lock(c.mutex);
                        c.seedWarehouseLogAdded = std::move(added);
                        c.seedWarehouseLogFailed = std::move(failed);
                    }
                    c.replantArmed.store(true);
                    c.seedWarehouseBusy.store(false);
                    c.seedApplyStage = 0;
                    c.seedApplyItems.clear(); c.seedApplyAmounts.clear(); c.seedApplyLabels.clear();
                }
                try {
                    auto slots = cabbird::plugins::home::SeedWarehouseSnapshot(runtime);
                    std::scoped_lock lock(c.mutex);
                    c.seedWarehouseSlots = std::move(slots);
                } catch (...) {}
            } catch (...) {}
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
            c.hotkeys.CancelCapture();
        }
        { std::scoped_lock lock(c.mutex); c.effective = c.settings; }
        c.muteRewards.store(c.muteSetting.load());
        if (!c.voiceSetting.load()) c.voiceMute.Disable();
        c.hotkeys.Update();
        bool active;
        { std::scoped_lock lock(c.mutex); active = c.effective.Active(); }
        const bool voiceChanged = c.voiceRevision.load() != c.voiceHandled.load();
        if (!active && !c.visible.load() && !c.collectRequested.load() && !c.farmRequested.load() &&
            !c.inventoryRequested.load() && !voiceChanged && !c.sellRequest.load() && !c.sellRunning.load() &&
            !c.clearSeedWarehouseRequested.load() && !c.startSeedWarehouseRequested.load() &&
            !c.seedWarehouseBusy.load()) return;
        const auto now = std::chrono::steady_clock::now();
        if (now < c.next) return;
        c.next = now + (c.sellRunning.load() ? std::chrono::milliseconds(60) : std::chrono::milliseconds(400));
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
        c.clearSeedWarehouseRequested.store(false);
        c.startSeedWarehouseRequested.store(false);
        c.seedWarehouseBusy.store(false);
        c.replantArmed.store(false);
        c.seedApplyStage = 0;
        c.seedApplyItems.clear(); c.seedApplyAmounts.clear(); c.seedApplyLabels.clear();
        {
            std::scoped_lock lock(c.mutex);
            c.seedWarehouseSlots.clear(); c.seedWarehouseLogAdded.clear(); c.seedWarehouseLogFailed.clear();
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
        if (!ui || ui->struct_size < sizeof(*ui) || !ui->checkbox || !ui->button_enabled || !ui->text) return;
        const WindowFrame frame(c.windows, c.window);
        c.visible.store(static_cast<bool>(frame));
        if (!frame) {
            c.hotkeys.CancelCapture();
            if (c.care) kibo_care_embed::WindowHidden(*c.care);
            return;
        }
        bool careDrawn{};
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
                toggle("settings.replant", "Auto replant", &Settings::replant);
                if (settings.replant) {
                    std::vector<cabbird::plugins::home::SeedOption> options;
                    std::vector<int> order, amounts;
                    std::vector<cabbird::plugins::home::SeedWarehouseSlot> slots;
                    std::vector<std::string> logAdded, logFailed;
                    {
                        std::scoped_lock lock(c.mutex);
                        options = c.seedOptions;
                        order = c.settings.replantSeeds;
                        amounts = c.settings.replantCounts;
                        slots = c.seedWarehouseSlots;
                        logAdded = c.seedWarehouseLogAdded;
                        logFailed = c.seedWarehouseLogFailed;
                    }
                    const auto quantityOf = [&](int item) {
                        const auto it = std::find(order.begin(), order.end(), item);
                        if (it == order.end()) return 0;
                        const auto index = static_cast<std::size_t>(it - order.begin());
                        return index < amounts.size() ? amounts[index] : 0;
                    };
                    const auto noLog = std::string(c.text.Text("seedwarehouse.log_none", "None"));
                    const auto joinLabels = [&](const std::vector<std::string>& values) {
                        if (values.empty()) return noLog;
                        std::string joined;
                        for (const auto& value : values) joined += (joined.empty() ? "" : ", ") + value;
                        return joined;
                    };
                    ui->text(ui->user, StringView(c.text.Text("settings.replant_seeds_hint",
                        "Enter a replant quantity for each seed (0 or blank = not used; up to 12, in the order entered). Click Start to apply and arm replanting.")));
                    const bool canInput = ui->input_text != nullptr;
                    const std::string foldLabel = c.replantSeedsExpanded
                        ? c.text.Text("settings.replant_seeds_collapse", "Collapse seed settings")
                        : c.text.Text("settings.replant_seeds_expand", "Expand seed settings");
                    if (ui->button(ui->user, StringView(foldLabel), 0, 0))
                        c.replantSeedsExpanded = !c.replantSeedsExpanded;
                    if (c.replantSeedsExpanded) {
                        std::vector<std::pair<std::string, std::vector<const cabbird::plugins::home::SeedOption*>>> groups;
                        for (const auto& option : options) {
                            const auto group = SeedGroupName(option.name);
                            auto at = std::find_if(groups.begin(), groups.end(),
                                [&](const auto& entry) { return entry.first == group; });
                            if (at == groups.end()) {
                                groups.push_back({group, {}});
                                at = std::prev(groups.end());
                            }
                            at->second.push_back(&option);
                        }
                        for (const auto& [group, members] : groups) {
                            const auto filled = std::count_if(members.begin(), members.end(),
                                [&](const auto* option) { return quantityOf(option->itemId) > 0; });
                            std::string label = group + " (" + std::to_string(filled) + "/" +
                                std::to_string(members.size()) + ")";
                            const bool opened = seedGroupsOpen.count(group) != 0;
                            label += opened ? "  ▼##replant-group-" : "  ▶##replant-group-";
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
                            for (const auto* option : members) {
                                const int quantity = quantityOf(option->itemId);
                                ui->text(ui->user, StringView(option->name + "  x" + std::to_string(option->count)));
                                if (canInput) {
                                    char buffer[32]{};
                                    if (quantity > 0) std::snprintf(buffer, sizeof(buffer), "%d", quantity);
                                    ui->same_line(ui->user, 0.0f, -1.0f);
                                    const auto key = "##replant-qty-" + std::to_string(option->itemId);
                                    if (ui->input_text(ui->user, StringView(key), buffer, sizeof(buffer), 0u)) {
                                        int value = 0;
                                        if (std::sscanf(buffer, "%d", &value) != 1) value = 0;
                                        if (value < 0) value = 0;
                                        if (value != quantity) SetReplantQuantity(c, option->itemId, value);
                                    }
                                }
                            }
                        }
                    }
                    if (options.empty())
                        ui->text(ui->user, StringView(c.text.Text("settings.replant_seeds_empty", "No seeds in the bag")));
                    if (ui->button_enabled(ui->user,
                            StringView(c.text.Text("settings.clear_seed_warehouse", "Clear seed warehouse")),
                            0, 0, !c.seedWarehouseBusy.load()))
                        c.clearSeedWarehouseRequested.store(true);
                    ui->same_line(ui->user, 0.0f, -1.0f);
                    if (ui->button_enabled(ui->user, StringView(c.text.Text("seedwarehouse.start", "Start")),
                            0, 0, !c.seedWarehouseBusy.load()))
                        c.startSeedWarehouseRequested.store(true);
                    ui->same_line(ui->user, 0.0f, -1.0f);
                    ui->text(ui->user, StringView(c.text.Text(
                        c.replantArmed.load() ? "seedwarehouse.armed" : "seedwarehouse.not_started",
                        c.replantArmed.load() ? "Replanting started" : "Not started: click Start to enable replanting")));
                    if (c.seedWarehouseBusy.load())
                        ui->text(ui->user, StringView(c.text.Text("seedwarehouse.applying", "Writing the seed warehouse...")));
                    if (ui->separator) ui->separator(ui->user);
                    ui->text(ui->user, StringView(c.text.Text("seedwarehouse.title", "Seed warehouse")));
                    const bool table = ui->begin_table && ui->table_next_row && ui->table_next_column && ui->end_table;
                    const auto cellText = [&](int slot) {
                        std::string cell = std::to_string(slot + 1) + ". ";
                        if (static_cast<std::size_t>(slot) < slots.size()) {
                            cell += slots[static_cast<std::size_t>(slot)].name;
                            if (slots[static_cast<std::size_t>(slot)].star > 0) {
                                const std::string number = std::to_string(slots[static_cast<std::size_t>(slot)].star);
                                const std::string_view args[]{number};
                                cell += " " + c.text.Format("seedwarehouse.star", "{0} star", args);
                            }
                            cell += " x" + std::to_string(slots[static_cast<std::size_t>(slot)].count);
                        } else {
                            cell += c.text.Text("seedwarehouse.empty_slot", "Empty");
                        }
                        return cell;
                    };
                    if (table && ui->begin_table(ui->user, StringView("seedwarehouse-grid"), 6, 0u, 0.0f, 0.0f)) {
                        for (int slot = 0; slot < cabbird::plugins::home::kSeedWarehouseSlots; ++slot) {
                            if (slot % 6 == 0) ui->table_next_row(ui->user);
                            if (!ui->table_next_column(ui->user)) continue;
                            ui->text(ui->user, StringView(cellText(slot)));
                        }
                        ui->end_table(ui->user);
                    } else {
                        std::string row;
                        for (int slot = 0; slot < cabbird::plugins::home::kSeedWarehouseSlots; ++slot) {
                            if (slot % 6 == 0 && slot > 0) { ui->text(ui->user, StringView(row)); row.clear(); }
                            row += (row.empty() ? "" : "  |  ") + cellText(slot);
                        }
                        if (!row.empty()) ui->text(ui->user, StringView(row));
                    }
                    ui->text(ui->user, StringView(c.text.Text("seedwarehouse.log_title", "Seed warehouse log")));
                    ui->text(ui->user, StringView(std::string(c.text.Text("seedwarehouse.log_added", "Added: ")) + joinLabels(logAdded)));
                    ui->text(ui->user, StringView(std::string(c.text.Text("seedwarehouse.log_failed", "Failed: ")) + joinLabels(logFailed)));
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
        auto configured = c->config.Bind(host, "home-automation-settings", ObjectSchema({
            {"water", boolean}, {"harvest", boolean}, {"replant", boolean},
            {"ranch", boolean}, {"collect", boolean}, {"autoSell", boolean},
            {"sellChange", {{"type", "integer"}, {"minimum", 0}, {"maximum", 100}}},
            {"sellGoods", {{"type", "array"}, {"maxItems", 2000}, {"items", {{"type", "integer"}, {"minimum", 1}, {"maximum", 2147483647}}}}},
            {"replantSeeds", {{"type", "array"}, {"maxItems", 1000}, {"items", {{"type", "integer"}, {"minimum", 1}, {"maximum", 2147483647}}}}},
            {"replantCounts", {{"type", "array"}, {"maxItems", 1000}, {"items", {{"type", "integer"}, {"minimum", 0}, {"maximum", 999999999}}}}}}));
        if (!Succeeded(configured)) return configured;
        try { if (const auto saved = c->config.Read()) c->settings = saved->get<Settings>(); }
        catch (...) { c->core->log(c->core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
            StringView("HomeAutomation: invalid saved settings; using defaults")); }
        {
            // 1.4.3 uses replantSeeds as the ordered (positive-count) plan. Older configs stored
            // a checkbox list without counts; entries without a positive count are unused.
            auto& seeds = c->settings.replantSeeds;
            auto& counts = c->settings.replantCounts;
            std::vector<int> keptSeeds, keptCounts;
            const auto aligned = std::min(seeds.size(), counts.size());
            for (std::size_t i = 0; i < aligned && keptSeeds.size() <
                     static_cast<std::size_t>(cabbird::plugins::home::kSeedWarehouseSlots); ++i) {
                if (seeds[i] > 0 && counts[i] > 0) {
                    keptSeeds.push_back(seeds[i]);
                    keptCounts.push_back(counts[i]);
                }
            }
            if (keptSeeds != seeds || keptCounts != counts) {
                seeds = std::move(keptSeeds);
                counts = std::move(keptCounts);
                c->config.Queue(Json(c->settings));
            }
        }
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
        home_names::Shared().Load(std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(directory.data()), directory.size())) / "assets" / "names.json");
        home_names::Shared().SetLocale(c->text.Locale());
        configured = c->mill.Bind(host, c->text, c->core);
        if (!Succeeded(configured)) return configured;
        configured = c->workshop.Bind(host, c->text, c->core);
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
        spec.initial_width = 480; spec.initial_height = 520;
        spec.minimum_width = 100; spec.minimum_height = 100;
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
        StringView("Cabbird / Sakuya / YuFermion (Kibo Care)"), StringView("1.4.3"),
        Load, Start, Stop, Unload, Update, Draw};
    return Ok();
}
