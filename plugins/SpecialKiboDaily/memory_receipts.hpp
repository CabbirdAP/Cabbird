// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

// JP common_item links these sealed memories to drop groups 930001..930003.
// Crafting one is not opening it. The batch response is a flat reward list,
// so a mixture of different boxes cannot be attributed to individual pools.
struct MemoryOpen {
    int item{};
    int count{};
    bool operator==(const MemoryOpen&) const = default;

    bool Add(std::uint32_t id, std::uint32_t amount) {
        if (id < 1810001 || id > 1810003 || (item && static_cast<int>(id) != item) ||
            !amount || !std::in_range<int>(amount) || count > INT_MAX - static_cast<int>(amount)) return false;
        item = static_cast<int>(id);
        count += static_cast<int>(amount);
        return true;
    }
};

bool ReadMemoryOpen(rt::Runtime& r, rt::Object* data, bool batch, MemoryOpen& box) {
    const auto add = [&](rt::Object* use) {
        return use && r.TypeName(use) == "Protocal.Cs.CSUseItem" &&
            box.Add(r.PropertyValue<std::uint32_t>(use, "itemid"), r.PropertyValue<std::uint32_t>(use, "num"));
    };
    if (!batch) return add(data);
    auto* list = r.GetProperty(data, "items", "System.Collections.Generic.List<Protocal.Cs.CSUseItem>");
    for (auto* use : r.Items(list, 4096)) if (!add(use)) return false;
    return box.count > 0;
}

struct MemoryDrops {
    std::map<int, int> souls;
    int count{};

    bool Add(const MemoryOpen& box, const gachatracker::Item& item) {
        if (item.type != gachatracker::kSoul || !item.id || !std::in_range<int>(item.id) ||
            !item.num || item.num > static_cast<unsigned>(box.count - count)) return false;
        count += static_cast<int>(item.num);
        souls[static_cast<int>(item.id)] += static_cast<int>(item.num);
        return true;
    }
};

std::string TableName(rt::Runtime& r, rt::Object* row) noexcept;

gachatracker::ItemInfo MemorySoulInfo(rt::Runtime& r, int id) noexcept {
    gachatracker::ItemInfo info;
    try {
        bool show{};
        auto* row = r.Invoke(r.Method("Azur.Gameplay.Table.TDSoulessenceTable", "GetData",
            "Azur.Gameplay.Table.TDSoulessence", {"System.Int32", "System.Boolean"}, true), nullptr, {&id, &show});
        if (row && r.PropertyValue<int>(row, "id") == id) {
            info.name = TableName(r, row);
            const auto rank = r.PropertyValue<int>(row, "rarity");
            if (rank >= 2 && rank <= 4) info.rarity = rank;
        }
    } catch (...) {}
    return info;
}

MemoryDrops ReadMemoryDrops(rt::Runtime& r, rt::Object* rewards, const MemoryOpen& box) {
    MemoryDrops result;
    std::set<std::uint64_t> guids;
    auto* list = r.GetProperty(rewards, "rewards", "System.Collections.Generic.List<Protocal.Cs.CommonItem>");
    for (auto* row : r.Items(list, 4096)) {
        if (!row || r.TypeName(row) != "Protocal.Cs.CommonItem") return {};
        const auto guid = r.PropertyValue<std::uint64_t>(row, "guid");
        if (guid && !guids.insert(guid).second) return {};
        if (!result.Add(box, {r.PropertyValue<std::uint32_t>(row, "itemtype"),
            r.PropertyValue<std::uint32_t>(row, "itemid"), r.PropertyValue<std::uint32_t>(row, "itemnum")})) return {};
    }
    return result;
}
