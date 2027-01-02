#pragma once

constexpr auto eggBag = "Protocal.Cs.PetEggBagInfo";
constexpr auto eggData = "Lens.Gameplay.UI.PetEggData";
constexpr auto eggStore = "Lens.Gameplay.UI.PetStore";
constexpr auto poolSync = "Protocal.Cs.SCIncubationInfoSync";
constexpr auto poolsInfo = "Protocal.Cs.IncubationInfo";

int AffixMask(rt::Runtime& r, rt::Object* egg) noexcept {
    try {
        auto* list = r.Read<rt::Object*>(egg, "affixList", "System.Collections.Generic.List<System.UInt32>");
        if (!list) return -1;
        int mask{};
        for (auto* value : r.Items(list, 64)) {
            const auto affix = r.Value<std::uint32_t>(value);
            // The v2 schema is limited to JP egg_affix ids 1..12. Keep
            // unread distinct from a verified empty list. Do not substitute
            // triggeredAffixIds: that is a subset of the actual modifiers.
            if (!affix || affix > 12) return -1;
            mask |= 1 << (affix - 1);
        }
        return mask;
    } catch (...) { return -1; }
}

bool ResolveEgg(Context& c, rt::Runtime& r, int id) {
    {
        std::scoped_lock lock(c.mutex);
        if (c.eggNames.contains(id)) return true;
    }
    const auto* get = r.Method("Azur.Gameplay.Table.TDPetEggTable", "GetData",
        "Azur.Gameplay.Table.TDPetEgg", {"System.Int32", "System.Boolean"}, true);
    bool show{};
    auto* row = r.Invoke(get, nullptr, {&id, &show});
    if (!row || r.PropertyValue<std::int32_t>(row, "id") != id) return false;
    auto name = TableName(r, row);
    std::scoped_lock lock(c.mutex);
    c.eggNames.emplace(id, std::move(name));
    return true;
}

skd_share::Egg EggDetails(Context& c, rt::Runtime& r, rt::Object* egg) {
    const auto id = r.Read<std::uint32_t>(egg, "configId", "System.UInt32");
    if (!id || !std::in_range<int>(id) || !ResolveEgg(c, r, static_cast<int>(id))) return {};
    return {static_cast<int>(id), AffixMask(r, egg)};
}

rt::Object* OwnEgg(rt::Runtime& r, rt::Object* store, std::uint32_t guid) {
    bool create{};
    auto* egg = r.Invoke(r.Method(eggStore, "GetEggData", eggData, {"System.UInt32", "System.Boolean"}),
                         store, {&guid, &create});
    return egg && r.Read<std::uint32_t>(egg, "guid", "System.UInt32") == guid ? egg : nullptr;
}

skd_share::Egg ReadLiveEgg(Context& c, rt::Runtime& r, rt::Object* mine, std::uint32_t guid) noexcept {
    if (guid) try {
        if (auto* egg = OwnEgg(r, r.GetProperty(mine, "petData", eggStore), guid))
            return EggDetails(c, r, egg);
    } catch (...) {}
    return {};
}

// Never join by species, order, nearest time or which item disappeared.
// Keep only exact local identifiers for eggs actually in incubation. A
// short-lived pre-removal snapshot also handles reversed callback order.
skd_share::Egg FindEgg(Context& c, rt::Runtime& r, rt::Object* mine, std::uint32_t guid) {
    if (!guid) return {};
    const auto fresh = ReadLiveEgg(c, r, mine, guid);
    std::scoped_lock lock(c.mutex);
    auto saved = c.incubating.find(guid);
    if (saved != c.incubating.end()) {
        if (fresh.id && saved->second.id != fresh.id) return {};
        if (!fresh.id || fresh.mask < 0) return saved->second;
    }
    auto recent = c.hatching.removed.find(guid);
    if (!fresh.id && recent != c.hatching.removed.end() && recent->second.second > HatchSession::Clock::now())
        return recent->second.first;
    return fresh;
}

void StoreEggs(Context& c, const std::string& key,
               const std::map<std::uint32_t, skd_share::Egg>& changes, bool removed) {
    std::scoped_lock lock(c.mutex);
    if (c.waiting || c.account != key) return;
    const auto now = HatchSession::Clock::now();
    std::erase_if(c.hatching.removed, [&](const auto& item) { return item.second.second <= now; });
    bool changed{};
    for (const auto& [guid, egg] : changes) {
        if (removed || !egg.id) {
            if (removed && egg.id) c.hatching.removed[guid] = {egg, now + std::chrono::minutes(2)};
            changed |= c.incubating.erase(guid) != 0;
        } else {
            c.hatching.removed.erase(guid);
            auto& current = c.incubating[guid];
            if (current == egg || (current.id == egg.id && egg.mask < 0)) continue;
            current = egg;
            changed = true;
        }
    }
    if (changed) SavePlayer(c);
}

void UpdateEggs(Context& c, rt::Runtime& r, rt::Object* mine, const std::string& key,
                rt::Object* store, rt::Object* bag, bool before) {
    if (!store || !bag || r.TypeName(bag) != eggBag || store != r.GetProperty(mine, "petData", eggStore)) return;
    std::map<std::uint32_t, skd_share::Egg> changes;
    if (before) {
        for (auto* id : r.Items(r.GetProperty(bag, "guids", "System.UInt32[]"), 100000)) {
            const auto guid = r.Value<std::uint32_t>(id);
            if (guid) changes[guid] = FindEgg(c, r, mine, guid);
        }
    } else {
        const auto normal = r.Enum("Protocal.Cs.PetEggHatchState", "PehsNormal");
        auto* list = r.GetProperty(bag, "eggs", "System.Collections.Generic.List<Protocal.Cs.PetEggbaseInfo>");
        for (auto* info : r.Items(list, 100000)) {
            if (!info) continue;
            const auto guid = r.PropertyValue<std::uint32_t>(info, "guid");
            if (!guid) continue;
            if (r.PropertyValue<std::uint32_t>(info, "hatchState") == static_cast<unsigned>(normal) &&
                !r.PropertyValue<std::uint32_t>(info, "hatchBuildGuid")) {
                changes[guid] = {};
                continue;
            }
            if (auto* egg = OwnEgg(r, store, guid))
                if (const auto sample = EggDetails(c, r, egg); sample.id) changes[guid] = sample;
        }
    }
    StoreEggs(c, key, changes, before);
}

void LoadEggQueue(Context& c, rt::Runtime& r, rt::Object* mine, const std::string& key) {
    std::set<int> known;
    {
        std::scoped_lock lock(c.mutex);
        if (c.hatching.scanned) return;
        c.hatching.scanned = true;
        for (const auto& item : c.community.totals) if (item.first.egg.id) known.insert(item.first.egg.id);
        for (const auto& item : c.incubating) known.insert(item.second.id);
    }
    for (auto id : known) ResolveEgg(c, r, id);
    const auto normal = r.Enum("Protocal.Cs.PetEggHatchState", "PehsNormal");
    auto* store = r.GetProperty(mine, "petData", eggStore);
    auto* all = r.Invoke(r.Method(eggStore, "GetAllEgg",
        "System.Collections.Generic.Dictionary<System.UInt32,Lens.Gameplay.UI.PetEggData>"), store);
    std::map<std::uint32_t, skd_share::Egg> changes;
    for (auto* egg : r.Items(all, 100000)) {
        if (!egg) continue;
        const auto guid = r.Read<std::uint32_t>(egg, "guid", "System.UInt32");
        if (!guid) continue;
        if (r.Read<std::int32_t>(egg, "hatchState", "Protocal.Cs.PetEggHatchState") == normal &&
            !r.Read<std::uint32_t>(egg, "hatchBuildGuid", "System.UInt32")) {
            std::scoped_lock lock(c.mutex);
            if (c.incubating.contains(guid)) changes[guid] = {};
        } else if (const auto sample = EggDetails(c, r, egg); sample.id) changes[guid] = sample;
    }
    StoreEggs(c, key, changes, false);
}

void IncubationPools(Context& c, rt::Runtime& r, rt::Object* info) {
    if (!info || r.TypeName(info) != poolsInfo) return;
    auto* list = r.GetProperty(info, "incubationPoolInfos", "System.Collections.Generic.List<Protocal.Cs.IncubationPoolInfo>");
    std::map<std::uint32_t, std::uint32_t> pools, finishes;
    for (auto* pool : r.Items(list, 4096)) {
        if (!pool) continue;
        const auto id = r.PropertyValue<std::uint32_t>(pool, "guid");
        const auto egg = r.PropertyValue<std::uint32_t>(pool, "eggGuid");
        if (!id) continue;
        if (!pools.emplace(id, egg).second) pools[id] = 0;
        else if (egg) finishes[id] = r.PropertyValue<std::uint32_t>(pool, "finishTime");
    }
    std::scoped_lock lock(c.mutex);
    c.hatching.pools = std::move(pools);
    c.hatching.poolFinish = std::move(finishes);
}

void PairEgg(Context& c, rt::Runtime& r, rt::Object* mine, const std::string& key,
             ReceiptBatch& batch, std::uint64_t pet, std::uint32_t guid, skd_share::Egg snapshot = {}) {
    if (!guid || !pet) return;
    auto egg = snapshot;
    if (!egg.id || egg.mask < 0) {
        const auto latest = FindEgg(c, r, mine, guid);
        if (!egg.id || egg.id == latest.id) egg = latest;
    }
    if (egg.Valid()) batch.eggs[pet] = egg;
    std::scoped_lock lock(c.mutex);
    if (c.account != key || c.waiting) return;
    c.hatching.removed.erase(guid);
    std::erase_if(c.hatching.pools, [=](const auto& item) { return item.second == guid; });
    if (c.incubating.erase(guid)) SavePlayer(c);
}

// HomeAutomation collects a completed egg with ReqProductFinishByPGuidList,
// just as it collects other products. Only a validated hatch stake can
// provide hatch evidence. Snapshot the exact queue entry before it vanishes.
bool ReadHatchProduct(rt::Runtime& r, rt::Object* ops, HatchSession::Request& request) {
    constexpr auto storeType = "Lens.Gameplay.UI.Home.HomeStore";
    const bool direct = request.egg != 0;
    auto building = r.PropertyValue<std::uint32_t>(ops, direct ? "buildGuid" : "guid");
    if (!building) return false;
    auto* store = r.Invoke(r.Method(storeType, "GetStore", storeType, {}, true), nullptr);
    if (!store) return false;
    auto* build = r.Invoke(r.Method(storeType, "GetBuildData", "Lens.Gameplay.UI.Home.HomeBuildData",
                                  {"System.UInt32"}), store, {&building});
    if (!build || r.Read<std::uint32_t>(build, "guid", "System.UInt32") != building) return false;
    constexpr auto kind = "Protocal.Cs.WorldMapBuildType";
    if (r.Value<std::int32_t>(r.Invoke(r.Method(r.ClassOf(build), "GetBuildType", kind), build)) !=
        r.Enum(kind, "WmbtHatch")) return false;
    std::uint32_t product{};
    if (!direct) {
        request.building = building;
        if (r.PropertyValue<bool>(ops, "isAll")) return true;
        const auto products = r.Items(r.GetProperty(ops, "productGuids", "System.UInt32[]"), 4096);
        if (products.size() != 1) return !products.empty();
        product = r.Value<std::uint32_t>(products.front());
        if (!product) return false;
    }
    auto* queue = r.Read<rt::Object*>(build, "products",
        "System.Collections.Generic.List<Lens.Gameplay.UI.Home.HomeBuildProductData>");
    for (auto* row : r.Items(queue, 256)) {
        if (!row) continue;
        const auto egg = r.Read<std::uint32_t>(row, "specialGuid", "System.UInt32");
        if (direct ? egg != request.egg : r.Read<std::uint32_t>(row, "guid", "System.UInt32") != product)
            continue;
        request.egg = egg;
        request.times[0] = r.Read<std::uint32_t>(row, "startTime", "System.UInt32");
        request.times[1] = r.Read<std::uint32_t>(row, "finishTime", "System.UInt32");
        break;
    }
    return true;
}

std::set<std::uint64_t> HatchProductPets(rt::Runtime& r, rt::Object* reply, std::uint32_t building) {
    auto* build = r.GetProperty(reply, "build", "Protocal.Cs.WorldMapHomeBuild");
    if (build && r.PropertyValue<std::uint32_t>(build, "guid") != building) return {};
    const auto petType = r.Enum("Azur.Gameplay.Modules.EItemType", "Pet");
    std::set<std::uint64_t> result;
    for (auto* field : {"reward", "specialReward"}) {
        auto* reward = r.GetProperty(reply, field, "Protocal.Cs.Rewards");
        if (!reward) continue;
        auto* items = r.GetProperty(reward, "rewards", "System.Collections.Generic.List<Protocal.Cs.CommonItem>");
        for (auto* item : r.Items(items, 4096)) {
            if (!item || r.PropertyValue<std::uint32_t>(item, "itemtype") != static_cast<unsigned>(petType)) continue;
            if (const auto guid = r.PropertyValue<std::uint64_t>(item, "guid")) result.insert(guid);
        }
    }
    return result;
}
