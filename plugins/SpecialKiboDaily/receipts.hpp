#pragma once

// Only retain copied numeric values. Pooled messages and game objects stay
// in their original Game callback, with the host's generation lease held.
enum class EventKind : unsigned { Capture, EggFinish, EggBatch, EggOut, Inventory, EggInventory,
                                  Pools, Request, Result };
std::array<DailyCallback, std::tuple_size_v<decltype(Context::receiptHooks)>> receiptCallbacks{};

struct ReceiptEvent {
    EventKind kind;
    rt::Object* self{};
    const CabbirdMethodInfoV1* method{};
    rt::Object* reply{};
    std::uint64_t guid{};
    bool beforeRemoval{};
};

constexpr auto battleParser = "Lens.Gameplay.UI.BattleParser";
constexpr auto petStore = "Lens.Gameplay.UI.PetStore";
constexpr auto petBagInfo = "Protocal.Cs.PetBagInfo";
constexpr auto petBaseInfo = "Protocal.Cs.PetbaseInfo";
constexpr auto catchPet = "Protocal.Cs.SCCatchPet";
constexpr auto hatchFinish = "Protocal.Cs.SCHatchFinish";
constexpr auto batchResult = "Protocal.Cs.BatchHatchResult";
constexpr auto hatchOut = "Protocal.Cs.SCHatchOutPetEggRsp";
constexpr auto netCallbacks = "Lens.Framework.Managers.NetMessage";
constexpr auto netEvent = "Azur.Gameplay.Core.Net.INetMsg";
constexpr auto netCallback = "Azur.Gameplay.Core.Net.OnNetMsgCallback";

const CabbirdMethodInfoV1* ResolveReceipt(rt::Runtime& r, EventKind kind) {
    switch (kind) {
        case EventKind::Capture:
            return r.Method(battleParser, "OnSocket_10714", "System.Void", {"System.Int32", catchPet});
        case EventKind::EggFinish: return r.Method(hatchFinish, "get_petGuid", "System.UInt64");
        case EventKind::EggBatch: return r.Method(batchResult, "get_petGuid", "System.UInt64");
        case EventKind::EggOut: return r.Method(hatchOut, "get_pet", petBaseInfo);
        case EventKind::Inventory: return r.Method(petStore, "SyncPetBaseInfo", "System.Void", {petBagInfo});
        case EventKind::EggInventory: return r.Method(petStore, "SyncPetEggBaseInfo", "System.Void", {eggBag});
        case EventKind::Pools: return r.Method(poolSync, "get_incubationInfos", poolsInfo);
        case EventKind::Request: return r.Method(netCallbacks, "AddListenerOnce", "System.Void", {netEvent, netCallback});
        case EventKind::Result: return r.Method(netCallbacks, "ReceiveNetMsg", "System.Void", {netEvent});
    }
    return nullptr;
}

// Both the successful catch packet and the inventory addition have a
// verifiable scene. A target may already be despawning when SCCatchPet
// arrives. Its lifetime cannot invalidate an independently verified map.
skd_share::Place CapturePlace(rt::Runtime& r, std::uint64_t& map) noexcept {
    using skd_share::Place;
    try {
        const auto world = skd_wild::IsOverworld(r, &map);
        if (world) return *world ? Place::World : Place::Instance;
    } catch (...) {}
    return Place::Unverified;
}

// PetBagInfo contains updates as well as additions. Check the live own-pet
// dictionary before counting anything, including the pre-removal snapshot.
void CheckInventoryEvent(rt::Runtime& r, Context& c, const ReceiptEvent& event, rt::Object* mine,
                         ReceiptBatch& batch, std::map<std::uint64_t, CaptureEntry>& captures) {
    auto* store = r.GetProperty(mine, "petData", petStore);
    if (!store || store != event.self || !event.reply || r.TypeName(event.reply) != petBagInfo) return;
    const auto* dictionary = r.Method(petStore, "GetOwnPetDic",
        "System.Collections.Generic.Dictionary<System.UInt64,Lens.Gameplay.UI.PetData>");
    auto* own = r.Invoke(dictionary, store);
    if (!own) return;
    const auto* contains = r.Method(r.ClassOf(own), "ContainsKey", "System.Boolean", {"System.UInt64"});
    const auto* get = r.Method(r.ClassOf(own), "get_Item", "Lens.Gameplay.UI.PetData", {"System.UInt64"});
    std::map<std::uint64_t, rt::Object*> candidates;
    auto* ids = r.GetProperty(event.reply, event.beforeRemoval ? "guids" : "addGuids", "System.UInt64[]");
    for (auto* id : r.Items(ids, 4096u)) {
        const auto guid = r.Value<std::uint64_t>(id);
        if (!guid) continue;
        candidates.try_emplace(guid, nullptr);
        if (!event.beforeRemoval) batch.added.insert(guid);
    }
    if (!event.beforeRemoval) {
        auto* list = r.GetProperty(event.reply, "pets", "System.Collections.Generic.List<Protocal.Cs.PetbaseInfo>");
        for (auto* info : r.Items(list, 4096u)) {
            if (!info || r.TypeName(info) != petBaseInfo) continue;
            const auto guid = r.PropertyValue<std::uint64_t>(info, "guid");
            if (guid) candidates[guid] = info;
        }
    }
    {
        std::scoped_lock lock(c.mutex);
        std::erase_if(candidates, [&](const auto& item) {
            const auto id = item.first;
            if (!InventoryKnown(c)) return !c.pendingSources.contains(id);
            if (const auto it = c.community.observations.find(id); it != c.community.observations.end())
                return !batch.added.contains(id) && (event.beforeRemoval || it->second.group.source != 0);
            return c.normalSeen.contains(id) || c.ledger.seen.contains(id);
        });
    }
    for (const auto& [key, info] : candidates) {
        try {
            auto guid = key;
            if (!r.Value<bool>(r.Invoke(contains, own, {&guid}))) continue;
            auto* pet = r.Invoke(get, own, {&guid});
            if (!pet || r.Read<std::uint64_t>(pet, "guid", "System.UInt64") != guid) continue;
            const auto special = r.Read<std::int32_t>(pet, "special", "Protocal.Cs.PetSpecialType");
            if (special < 0 || special > 5) continue;
            if (info) {
                if (r.PropertyValue<bool>(info, "isInitialPartner")) batch.sources[guid] = AcquisitionSource::Other;
                if (!r.Value<bool>(r.Invoke(r.Method(petBaseInfo, "ShouldSerializeSuppressLv", "System.Boolean"), info)))
                    batch.missingSuppress.insert(guid);
                else batch.providedSuppress.insert(guid);
                if (r.PropertyValue<std::uint32_t>(info, "mutationTimes")) batch.mutated.insert(guid);
            }
            auto entry = ReadCapture(r, {guid, static_cast<std::uint32_t>(special), pet}, true,
                info && batch.added.contains(guid) && !batch.mutated.contains(guid));
            if (entry.configId > 0) captures.emplace(guid, std::move(entry));
        } catch (...) {}
    }
}

// JP uses the pair (msgId, seqNo) for the one-shot callback. Match both
// and the exact result type. No bytes, player IDs, callback objects, or
// payload fields of unrelated operations are read or retained.
struct HatchCallback {
    HatchSession::RequestKey key;
    HatchSession::Request request;
    rt::Object* data{};
};

bool CheckHatchCallback(Context& c, rt::Runtime& r, const ReceiptEvent& event, HatchCallback& receipt) {
    const bool incoming = event.kind == EventKind::Result;
    const auto now = HatchSession::Clock::now();
    if (incoming) {
        std::scoped_lock lock(c.mutex);
        if (c.hatching.pending.empty()) return false;
        std::erase_if(c.hatching.pending, [&](const auto& item) { return item.second.until <= now; });
        if (c.hatching.pending.empty()) return false;
    }
    auto* envelope = event.reply;
    if (!envelope || r.TypeName(envelope) != "NetMsgData") return false;
    if (!incoming) {
        receipt.data = r.Read<rt::Object*>(envelope, "protoData", "ProtoBuf.IExtensible");
        if (!receipt.data) return false;
        const auto type = r.TypeName(receipt.data);
        receipt.request.pool = type == "Protocal.Cs.CSHatchOutPetEgg";
        if (!receipt.request.pool && type != "Protocal.Cs.CSHatchOperator") return false;
    }
    receipt.key = {r.PropertyValue<std::uint16_t>(envelope, "msgId"),
                   r.Read<std::uint32_t>(envelope, "seqNo", "System.UInt32")};
    if (!receipt.key.first || !receipt.key.second) return false;
    if (!incoming) {
        const auto id = r.PropertyValue<std::uint32_t>(receipt.data, receipt.request.pool ? "guid" : "eggGuid");
        if (!id) return false;
        receipt.request.egg = id;
        if (receipt.request.pool) {
            std::scoped_lock lock(c.mutex);
            const auto pool = c.hatching.pools.find(id);
            if (pool == c.hatching.pools.end() || !pool->second) return false;
            receipt.request.egg = pool->second;
        }
        receipt.request.until = now + std::chrono::minutes(2);
        return true;
    }
    {
        std::scoped_lock lock(c.mutex);
        auto pending = c.hatching.pending.extract(receipt.key);
        if (pending.empty()) return false;
        receipt.request = pending.mapped();
    }
    if (!receipt.request.egg || r.Read<std::uint16_t>(envelope, "errorId", "System.UInt16")) return false;
    receipt.data = r.Read<rt::Object*>(envelope, "protoData", "ProtoBuf.IExtensible");
    return receipt.data && r.TypeName(receipt.data) == (receipt.request.pool ? hatchOut : hatchFinish);
}

CabbirdStatusV1 CABBIRD_CALL ReceiptRuntime(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    try {
        if (!api || api->api_version != 2u || !raw) return Ok();
        auto* c = Context::active.load(std::memory_order_acquire);
        if (!c) return Ok();
        const auto& event = *static_cast<ReceiptEvent*>(raw);
        rt::Runtime r(*api);
        const auto& callback = receiptCallbacks[static_cast<unsigned>(event.kind)];
        if (callback.interpreted.load() && (!event.method || ResolveReceipt(r, event.kind) != event.method)) return Ok();
        HatchCallback match;
        if ((event.kind == EventKind::Request || event.kind == EventKind::Result) &&
            !CheckHatchCallback(*c, r, event, match)) return Ok();
        rt::Object* mine{};
        const auto key = CurrentPlayer(r, mine);
        const auto today = c->clock.Day();
        {
            std::scoped_lock lock(c->mutex);
            if (key.empty() || c->account != key || c->waiting) return Ok();
            if (RollDailyRecords(*c, today)) SavePlayer(*c);
            if (!SessionReady(*c) || c->community.Early(c->ledger.date)) return Ok();
        }
        ReceiptBatch batch;
        std::map<std::uint64_t, CaptureEntry> captures;
        auto guid = event.guid;
        switch (event.kind) {
            case EventKind::EggInventory:
                UpdateEggs(*c, r, mine, key, event.self, event.reply, event.beforeRemoval);
                return Ok();
            case EventKind::Pools:
                IncubationPools(*c, r, event.reply);
                return Ok();
            case EventKind::Request: {
                auto& request = match.request;
                request.sample = FindEgg(*c, r, mine, request.egg);
                std::scoped_lock lock(c->mutex);
                auto& pending = c->hatching.pending;
                const auto now = HatchSession::Clock::now();
                std::erase_if(pending, [&](const auto& item) { return item.second.until <= now; });
                const auto [it, added] = pending.emplace(match.key, request);
                if (!added && (it->second.egg != request.egg || it->second.pool != request.pool))
                    it->second.egg = 0;
                return Ok();
            }
            case EventKind::Result: {
                if (match.request.pool) {
                    auto* pet = r.GetProperty(match.data, "pet", petBaseInfo);
                    if (pet) guid = r.PropertyValue<std::uint64_t>(pet, "guid");
                } else guid = r.PropertyValue<std::uint64_t>(match.data, "petGuid");
                PairEgg(*c, r, mine, key, batch, guid, match.request.egg, match.request.sample);
                break;
            }
            case EventKind::Inventory:
                CheckInventoryEvent(r, *c, event, mine, batch, captures);
                if (!batch.added.empty()) {
                    const auto place = CapturePlace(r, batch.captureMap);
                    for (const auto id : batch.added) batch.places.emplace(id, place);
                }
                break;
            case EventKind::Capture:
                if (!event.reply || r.TypeName(event.reply) != catchPet ||
                    !r.PropertyValue<bool>(event.reply, "success")) return Ok();
                guid = r.PropertyValue<std::uint64_t>(event.reply, "guid");
                if (guid) {
                    batch.places.emplace(guid, CapturePlace(r, batch.captureMap));
                    try { batch.captureTarget = r.PropertyValue<std::uint64_t>(event.reply, "tarId"); }
                    catch (...) {} // Missing target must not discard a successful catch.
                }
                break;
            case EventKind::EggFinish:
                if (!event.self || r.TypeName(event.self) != hatchFinish) return Ok();
                break;
            case EventKind::EggBatch: {
                if (!event.self || r.TypeName(event.self) != batchResult) return Ok();
                const auto egg = r.PropertyValue<std::uint32_t>(event.self, "eggGuid");
                if (!egg) return Ok();
                PairEgg(*c, r, mine, key, batch, guid, egg);
                break;
            }
            case EventKind::EggOut:
                if (!event.self || r.TypeName(event.self) != hatchOut ||
                    !event.reply || r.TypeName(event.reply) != petBaseInfo) return Ok();
                guid = r.PropertyValue<std::uint64_t>(event.reply, "guid");
                break;
        }
        if (guid) batch.sources[guid] = event.kind == EventKind::Capture ?
            AcquisitionSource::ConfirmedCapture : AcquisitionSource::ConfirmedHatch;
        if ((!batch.sources.empty() || !captures.empty()) && key == CurrentPlayer(r, mine) && today == c->clock.Day())
            ApplyScan(*c, key, today, captures, {}, &batch);
    } catch (...) {}
    return Ok();
}

struct ReceiptLease {
    DailyCallback& callback;
    MethodHookLease lease;
    ReceiptEvent event;
    ReceiptLease(EventKind kind, rt::Object* self, const CabbirdMethodInfoV1* method) noexcept
        : callback(receiptCallbacks[static_cast<unsigned>(kind)]),
          lease(callback.service.load(std::memory_order_acquire), callback.handle.load(std::memory_order_acquire)),
          event{kind, self, method} {}
    void Inspect() noexcept {
        if (lease)
            static_cast<void>(lease.service->with_runtime(lease.service->user, lease.lease, ReceiptRuntime, &event));
    }
};

void CABBIRD_CALL CaptureReceipt(rt::Object* self, std::int32_t error, rt::Object* response,
                                 const CabbirdMethodInfoV1* method) noexcept {
    ReceiptLease read(EventKind::Capture, self, method);
    auto original = reinterpret_cast<decltype(&CaptureReceipt)>(read.callback.original);
    if (!original) return;
    if (!error && response) {
        read.event.reply = response;
        read.Inspect();
    }
    original(self, error, response, method);
}

template<EventKind Kind>
std::uint64_t CABBIRD_CALL EggReceipt(rt::Object* self, const CabbirdMethodInfoV1* method) noexcept {
    ReceiptLease read(Kind, self, method);
    auto original = reinterpret_cast<decltype(&EggReceipt<Kind>)>(read.callback.original);
    if (!original) return 0;
    const auto guid = original(self, method);
    if (guid) {
        read.event.guid = guid;
        read.Inspect();
    }
    return guid;
}

template<EventKind Kind>
rt::Object* CABBIRD_CALL EggOutReceipt(rt::Object* self, const CabbirdMethodInfoV1* method) noexcept {
    ReceiptLease read(Kind, self, method);
    auto original = reinterpret_cast<decltype(&EggOutReceipt<Kind>)>(read.callback.original);
    if (!original) return nullptr;
    auto* result = original(self, method);
    if (result) {
        read.event.reply = result;
        read.Inspect();
    }
    return result;
}

template<EventKind Kind>
void CABBIRD_CALL InventoryReceipt(rt::Object* self, rt::Object* bag, const CabbirdMethodInfoV1* method) noexcept {
    ReceiptLease read(Kind, self, method);
    auto original = reinterpret_cast<decltype(&InventoryReceipt<Kind>)>(read.callback.original);
    if (!original) return;
    read.event.reply = bag;
    read.event.beforeRemoval = true;
    read.Inspect();
    original(self, bag, method);
    read.event.beforeRemoval = false;
    read.Inspect();
}

void CABBIRD_CALL HatchRequest(rt::Object* self, rt::Object* msg, rt::Object* callback,
                               const CabbirdMethodInfoV1* method) noexcept {
    ReceiptLease read(EventKind::Request, self, method);
    auto original = reinterpret_cast<decltype(&HatchRequest)>(read.callback.original);
    if (!original) return;
    if (msg && callback) {
        read.event.reply = msg;
        read.Inspect();
    }
    original(self, msg, callback, method);
}

void CABBIRD_CALL HatchResponse(rt::Object* self, rt::Object* msg, const CabbirdMethodInfoV1* method) noexcept {
    ReceiptLease read(EventKind::Result, self, method);
    auto original = reinterpret_cast<decltype(&HatchResponse)>(read.callback.original);
    if (!original) return;
    if (msg) {
        read.event.reply = msg;
        read.Inspect();
    }
    original(self, msg, method);
}

template<class Install>
void InstallReceipts(Context& c, const Install& install) {
    install("OnSocket_10714", "cabbird.special-kibo-daily.capture", c.receiptHooks[0], receiptCallbacks[0],
        reinterpret_cast<void*>(&CaptureReceipt), battleParser, "System.Void",
        {StringView("System.Int32"), StringView(catchPet)});
    install("get_petGuid", "cabbird.special-kibo-daily.hatch", c.receiptHooks[1], receiptCallbacks[1],
        reinterpret_cast<void*>(&EggReceipt<EventKind::EggFinish>), hatchFinish, "System.UInt64", {});
    install("get_petGuid", "cabbird.special-kibo-daily.batch-hatch", c.receiptHooks[2], receiptCallbacks[2],
        reinterpret_cast<void*>(&EggReceipt<EventKind::EggBatch>), batchResult, "System.UInt64", {});
    install("get_pet", "cabbird.special-kibo-daily.egg-out", c.receiptHooks[3], receiptCallbacks[3],
        reinterpret_cast<void*>(&EggOutReceipt<EventKind::EggOut>), hatchOut, petBaseInfo, {});
    install("SyncPetBaseInfo", "cabbird.special-kibo-daily.inventory", c.receiptHooks[4], receiptCallbacks[4],
        reinterpret_cast<void*>(&InventoryReceipt<EventKind::Inventory>), petStore, "System.Void", {StringView(petBagInfo)});
    install("SyncPetEggBaseInfo", "cabbird.special-kibo-daily.eggs", c.receiptHooks[5], receiptCallbacks[5],
        reinterpret_cast<void*>(&InventoryReceipt<EventKind::EggInventory>), petStore, "System.Void", {StringView(eggBag)});
    install("get_incubationInfos", "cabbird.special-kibo-daily.pools", c.receiptHooks[6], receiptCallbacks[6],
        reinterpret_cast<void*>(&EggOutReceipt<EventKind::Pools>), poolSync, poolsInfo, {});
    install("AddListenerOnce", "cabbird.special-kibo-daily.egg-request", c.receiptHooks[7], receiptCallbacks[7],
        reinterpret_cast<void*>(&HatchRequest), netCallbacks, "System.Void", {StringView(netEvent), StringView(netCallback)});
    install("ReceiveNetMsg", "cabbird.special-kibo-daily.egg-result", c.receiptHooks[8], receiptCallbacks[8],
        reinterpret_cast<void*>(&HatchResponse), netCallbacks, "System.Void", {StringView(netEvent)});
}
