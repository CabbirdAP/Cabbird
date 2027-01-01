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
    std::set<std::uint64_t> eligible, received, recorded;
    {
        std::scoped_lock lock(c.mutex);
        std::erase_if(candidates, [&](const auto& item) {
            const auto id = item.first;
            if (!event.beforeRemoval && !c.community.observations.contains(id) &&
                c.pendingSources.contains(id) && RecentAcquisition(c, id)) received.insert(id);
            if (!event.beforeRemoval && item.second && batch.added.contains(id) &&
                ((!c.community.observations.contains(id) && !c.pendingSources.contains(id)) ||
                 RecentAcquisition(c, id))) eligible.insert(id);
            if (!InventoryKnown(c)) return !c.pendingSources.contains(id);
            if (const auto it = c.community.observations.find(id); it != c.community.observations.end()) {
                recorded.insert(id);
                return !batch.added.contains(id) && (event.beforeRemoval || it->second.group.source != 0);
            }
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
                eligible.contains(guid) && !batch.mutated.contains(guid),
                received.contains(guid) && !batch.mutated.contains(guid), recorded.contains(guid));
            if (entry.configId > 0) captures.emplace(guid, std::move(entry));
        } catch (...) {}
    }
}

// JP uses the pair (msgId, seqNo) for the one-shot callback. Match both
// and the exact result type. The local owner key only guards this short-lived
// request against character changes. No network objects or bytes are kept.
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
        receipt.request.batch = type == "Protocal.Cs.CSBatchHatchOut";
        if (type == "Protocal.Cs.CSUseItem" || type == "Protocal.Cs.CSBatchUseItem") {
            if (!ReadMemoryOpen(r, receipt.data, type == "Protocal.Cs.CSBatchUseItem", receipt.request.memory)) return false;
        } else if (receipt.request.batch) {
            if (!r.PropertyValue<std::uint32_t>(receipt.data, "buildGuid")) return false;
        } else if (type == "Protocal.Cs.CSProductsOps") {
            if (!ReadHatchProduct(r, receipt.data, receipt.request)) return false;
        } else if (!receipt.request.pool && type != "Protocal.Cs.CSHatchOperator") return false;
    }
    receipt.key = {r.PropertyValue<std::uint16_t>(envelope, "msgId"),
                   r.Read<std::uint32_t>(envelope, "seqNo", "System.UInt32")};
    if (!receipt.key.first || !receipt.key.second) return false;
    if (!incoming) {
        receipt.request.until = now + std::chrono::minutes(2);
        if (receipt.request.building || receipt.request.batch || receipt.request.memory.item) return true;
        const auto id = r.PropertyValue<std::uint32_t>(receipt.data, receipt.request.pool ? "guid" : "eggGuid");
        if (!id) return false;
        receipt.request.egg = id;
        if (receipt.request.pool) {
            std::scoped_lock lock(c.mutex);
            const auto pool = c.hatching.pools.find(id);
            if (pool == c.hatching.pools.end() || !pool->second) return false;
            receipt.request.egg = pool->second;
            if (const auto time = c.hatching.poolFinish.find(id); time != c.hatching.poolFinish.end())
                receipt.request.times[1] = time->second;
        } else {
            // The explicit hatch protocol pairs the egg even when no
            // workshop queue is available for its optional schedule.
            try { ReadHatchProduct(r, receipt.data, receipt.request); } catch (...) {}
        }
        return true;
    }
    {
        std::scoped_lock lock(c.mutex);
        auto pending = c.hatching.pending.extract(receipt.key);
        if (pending.empty()) return false;
        receipt.request = pending.mapped();
    }
    if ((!receipt.request.egg && !receipt.request.building && !receipt.request.batch && !receipt.request.memory.item) ||
        r.Read<std::uint16_t>(envelope, "errorId", "System.UInt16")) return false;
    receipt.data = r.Read<rt::Object*>(envelope, "protoData", "ProtoBuf.IExtensible");
    // BagManager exposes Action<Rewards>. A bare SCUseItem.ret contains no
    // outcome, nor does the receipt of a crafted box, so neither can count.
    const auto type = receipt.request.memory.item ? "Protocal.Cs.Rewards" :
        receipt.request.batch ? "Protocal.Cs.SCBatchHatchOutRsp" :
        receipt.request.building ? "Protocal.Cs.SCProductFinish" :
        receipt.request.pool ? hatchOut : hatchFinish;
    return receipt.data && r.TypeName(receipt.data) == type;
}

bool RecordMemoryDrops(Context& c, const HatchSession::Request& request, const MemoryDrops& rewards,
                       const std::map<int, gachatracker::ItemInfo>& items) {
    if (!request.memory.count || request.memory.count != rewards.count) return false;
    std::scoped_lock lock(c.mutex);
    if (!SessionReady(c) || request.owner != c.account || !c.clock.Synced() ||
        c.community.Cleared(c.ledger.date)) return false;
    const auto wall = c.clock.Wall();
    if (ReportDate(wall) != c.ledger.date) return false;
    int high{};
    bool read=true;
    for (const auto& [soul, amount] : rewards.souls) {
        const auto info = items.find(soul);
        if (info != items.end() && !info->second.name.empty()) c.soulNames[soul] = info->second.name;
        const int rarity=info==items.end() ? 0 : info->second.rarity;
        if (rarity==4) high+=amount;
        if (!rarity) read=false;
        c.memories[{request.memory.item, soul, rarity, wall.wHour}] += amount;
    }
    c.batches.Record(request.memory.item,wall.wHour<4,rewards.count,read ? high : -1);
    RefreshRewards(c);
    SavePlayer(c);
    return true;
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
        if (key.empty() || (event.kind == EventKind::Result && match.request.owner != key)) return Ok();
        const auto today = c->clock.Day();
        bool ready{};
        {
            std::scoped_lock lock(c->mutex);
            if (!c->running.load()) return Ok();
            if (c->account == key && !c->waiting) {
                if (RollDailyRecords(*c, today)) SavePlayer(*c);
                if (c->community.Cleared(c->ledger.date)) return Ok();
                ready = SessionReady(*c);
            }
        }
        if (!ready && event.kind != EventKind::Request && event.kind != EventKind::Result &&
            event.kind != EventKind::EggBatch && event.kind != EventKind::EggFinish &&
            event.kind != EventKind::EggOut) return Ok();
        std::set<std::uint64_t> hatched;
        std::map<std::uint64_t, std::uint32_t> paired;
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
                request.owner = key;
                if (request.memory.item) {
                    if (!ready) return Ok();
                } else {
                    request.sample = ready ? FindEgg(*c, r, mine, request.egg) :
                        ReadLiveEgg(*c, r, mine, request.egg);
                }
                std::scoped_lock lock(c->mutex);
                auto& pending = c->hatching.pending;
                const auto now = HatchSession::Clock::now();
                std::erase_if(pending, [&](const auto& item) { return item.second.until <= now; });
                const auto [it, added] = pending.emplace(match.key, request);
                if (!added && (it->second.egg != request.egg || it->second.pool != request.pool ||
                    it->second.building != request.building || it->second.batch != request.batch ||
                    it->second.memory != request.memory || it->second.owner != key)) it->second = {};
                return Ok();
            }
            case EventKind::Result: {
                if (match.request.memory.item) {
                    if (!ready) return Ok();
                    const auto drops = ReadMemoryDrops(r, match.data, match.request.memory);
                    std::map<int, gachatracker::ItemInfo> items;
                    for (const auto& [soul, amount] : drops.souls) items[soul] = MemorySoulInfo(r, soul);
                    RecordMemoryDrops(*c, match.request, drops, items);
                    return Ok();
                }
                if (match.request.batch) {
                    // The client may not read every result getter during
                    // automatic collection. The batch itself carries pairs.
                    auto* results = r.GetProperty(match.data, "results",
                        "System.Collections.Generic.List<Protocal.Cs.BatchHatchResult>");
                    for (auto* row : r.Items(results, 4096)) {
                        if (!row || r.TypeName(row) != batchResult) continue;
                        const auto pet = r.PropertyValue<std::uint64_t>(row, "petGuid");
                        if (!pet) continue;
                        hatched.insert(pet);
                        paired[pet] = r.PropertyValue<std::uint32_t>(row, "eggGuid");
                    }
                } else if (match.request.building) {
                    hatched = HatchProductPets(r, match.data, match.request.building);
                } else if (match.request.pool) {
                    auto* pet = r.GetProperty(match.data, "pet", petBaseInfo);
                    if (pet) guid = r.PropertyValue<std::uint64_t>(pet, "guid");
                } else guid = r.PropertyValue<std::uint64_t>(match.data, "petGuid");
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
                    if (batch.captureTarget && batch.places.at(guid)==skd_share::Place::World)
                        batch.capturePoint=skd_wild::CapturePoint(r,batch.captureMap,batch.captureTarget);
                }
                break;
            case EventKind::EggFinish:
                if (!event.self || r.TypeName(event.self) != hatchFinish) return Ok();
                break;
            case EventKind::EggBatch: {
                if (!event.self || r.TypeName(event.self) != batchResult) return Ok();
                const auto egg = r.PropertyValue<std::uint32_t>(event.self, "eggGuid");
                if (!egg) return Ok();
                match.request.egg = egg;
                break;
            }
            case EventKind::EggOut:
                if (!event.self || r.TypeName(event.self) != hatchOut ||
                    !event.reply || r.TypeName(event.reply) != petBaseInfo) return Ok();
                guid = r.PropertyValue<std::uint64_t>(event.reply, "guid");
                break;
        }
        if (guid && event.kind == EventKind::Capture) batch.sources[guid] = AcquisitionSource::ConfirmedCapture;
        else if (guid) hatched.insert(guid);
        if (!hatched.empty()) {
            // A shared reward collection does not specify which egg produced
            // which pet. Count verified pets, never zip two result lists.
            const auto exactEgg = [&](std::uint64_t id) {
                if (const auto it = paired.find(id); it != paired.end()) return it->second;
                return hatched.size() == 1 ? match.request.egg : 0u;
            };
            auto times = hatched.size() == 1 ? match.request.times : HatchTimes{};
            if (!ready) {
                const auto clock = ReadGameClock(r);
                if (!clock.Synced() || key != CurrentPlayer(r, mine)) return Ok();
                times[2] = static_cast<std::uint32_t>(clock.Now());
                const auto day = clock.Day();
                for (const auto pet : hatched) {
                    const auto egg = exactEgg(pet);
                    auto sample = match.request.sample;
                    if (egg && !sample.id) sample = ReadLiveEgg(*c, r, mine, egg);
                    std::scoped_lock lock(c->mutex);
                    QueueLoginHatch(*c, key, day, pet, {times, egg, sample});
                }
                return Ok();
            }
            for (const auto pet : hatched) {
                batch.sources[pet] = AcquisitionSource::ConfirmedHatch;
                if (times[1]) batch.hatchTimes[pet] = times;
                if (const auto egg = exactEgg(pet)) PairEgg(*c, r, mine, key, batch, pet, egg, match.request.sample);
            }
        }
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
    install("OnSocket_10714", CABBIRD_DAILY_ID ".capture", c.receiptHooks[0], receiptCallbacks[0],
        reinterpret_cast<void*>(&CaptureReceipt), battleParser, "System.Void",
        {StringView("System.Int32"), StringView(catchPet)});
    install("get_petGuid", CABBIRD_DAILY_ID ".hatch", c.receiptHooks[1], receiptCallbacks[1],
        reinterpret_cast<void*>(&EggReceipt<EventKind::EggFinish>), hatchFinish, "System.UInt64", {});
    install("get_petGuid", CABBIRD_DAILY_ID ".batch-hatch", c.receiptHooks[2], receiptCallbacks[2],
        reinterpret_cast<void*>(&EggReceipt<EventKind::EggBatch>), batchResult, "System.UInt64", {});
    install("get_pet", CABBIRD_DAILY_ID ".egg-out", c.receiptHooks[3], receiptCallbacks[3],
        reinterpret_cast<void*>(&EggOutReceipt<EventKind::EggOut>), hatchOut, petBaseInfo, {});
    install("SyncPetBaseInfo", CABBIRD_DAILY_ID ".inventory", c.receiptHooks[4], receiptCallbacks[4],
        reinterpret_cast<void*>(&InventoryReceipt<EventKind::Inventory>), petStore, "System.Void", {StringView(petBagInfo)});
    install("SyncPetEggBaseInfo", CABBIRD_DAILY_ID ".eggs", c.receiptHooks[5], receiptCallbacks[5],
        reinterpret_cast<void*>(&InventoryReceipt<EventKind::EggInventory>), petStore, "System.Void", {StringView(eggBag)});
    install("get_incubationInfos", CABBIRD_DAILY_ID ".pools", c.receiptHooks[6], receiptCallbacks[6],
        reinterpret_cast<void*>(&EggOutReceipt<EventKind::Pools>), poolSync, poolsInfo, {});
    install("AddListenerOnce", CABBIRD_DAILY_ID ".egg-request", c.receiptHooks[7], receiptCallbacks[7],
        reinterpret_cast<void*>(&HatchRequest), netCallbacks, "System.Void", {StringView(netEvent), StringView(netCallback)});
    install("ReceiveNetMsg", CABBIRD_DAILY_ID ".egg-result", c.receiptHooks[8], receiptCallbacks[8],
        reinterpret_cast<void*>(&HatchResponse), netCallbacks, "System.Void", {StringView(netEvent)});
}
