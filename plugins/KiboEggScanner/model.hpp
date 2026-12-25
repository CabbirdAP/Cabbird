// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <algorithm>
#include "cabbird/plugin_support/world_hud_data.hpp"
#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace eggs {
struct Info {
    std::string name;
    int rarity{}, element{};
    void intersect(const Info &other) {
        if (element != other.element)
            element = 0;
        if (rarity != other.rarity)
            rarity = 0;
        if (name != other.name)
            name.clear();
    }
};
struct Candidates {
    enum Source : unsigned { Map = 1, Cache = 2, Unit = 4, City = 8, NativeList = 16, Dynamic = 32 };
    std::map<int, unsigned> ids;
    void add(const std::vector<int> &list, Source source) {
        for (int id : list)
            if (id > 0)
                ids[id] |= source;
    }
    unsigned source(int id) const {
        auto it = ids.find(id);
        return it == ids.end() ? 0u : it->second;
    }
};
enum class Evidence { Live, Map, Cache, Candidate };
struct Identity {
    int map{}, id{}, spawn{};
    uint64_t generation{}, player{}, sceneToken{};
    bool operator==(const Identity &) const = default;
};
struct Row {
    Identity key;
    int entitySlot{-1};
    bool nativeListed{}, nativeOnly{};
    Info info;
    std::string label;
    enum class Group { Special, Elemental, Unclassified, Ordinary };
    Group category{Group::Unclassified};
    Evidence evidence{};
    double x{}, y{}, z{}, distance{};
};
inline bool valid(const Row &row) {
    return row.key.id > 0 && row.key.map > 0 && row.key.player && (row.x || row.y || row.z) && std::abs(row.x) <= 1e6 &&
           std::abs(row.y) <= 1e6 && std::abs(row.z) <= 1e6;
}
inline bool sameTarget(const Row &old, const Row &now) {
    if (!valid(old) || !valid(now) || old.key != now.key)
        return false;
    if (old.evidence != Evidence::Candidate && now.evidence == Evidence::Candidate)
        return false;
    if (old.evidence != Evidence::Cache && old.evidence != Evidence::Candidate && now.evidence == Evidence::Cache)
        return false;
    // A record replaced in situ or moved to a different nest needs a new click.
    return std::hypot(old.x - now.x, old.y - now.y, old.z - now.z) <= 8.0;
}
// Game-localized item names, not UI translations. A spawn name takes precedence
// over the fallback template, which may be shared across different spawners.
inline bool elementalSuffix(std::string_view name) {
    auto i = name.rfind("\u86CB");
    if (i == name.npos)
        return false;
    auto suffix = name.substr(i + std::string_view("\u86CB").size());
    for (auto token :
         {"\u706B", "\u51B0", "\u96F7", "\u5730", "\u6C34", "\u98CE", "\u98A8", "\u5149", "\u6697", "\u6728",
          "\u8349", "\u5CA9", "\u7535", "\u96FB", "\u571F", "\u94A2", "\u92FC", "\u91D1", "\u708E", "\u6C37"})
        if (suffix.find(token) != suffix.npos)
            return true;
    return false;
}
inline Row::Group classify(std::string_view label, const Info &info = {}) {
    using namespace cabbird::plugins::world_hud;
    label = TrimEgg(label);
    auto alt = TrimEgg(info.name);
    if (label.empty())
        label = alt;
    auto ordinary = [](std::string_view name) {
        for (auto word : {"\u666E\u901A", "\u901A\u5E38", "\u4E00\u822C", "Normal ", "Common ", "Ordinary "})
            if (name.starts_with(word))
                return true;
        return false;
    };
    if (IsSpecialEgg(label))
        return Row::Group::Special;
    if (!ordinary(label)) {
        if (IsSpecialEgg(alt))
            return Row::Group::Special;
        if (!ordinary(alt))
            return Row::Group::Unclassified;
        label = alt;
    }
    // A named regional egg can share an elemental template. Its own name wins.
    const bool generic = label == "\u666E\u901A\u5947\u6CE2\u86CB" || label == "\u666E\u901A\u7684\u5947\u6CE2\u86CB" ||
                         label == "\u666E\u901A\u86CB" || label == "Normal Kibo Egg";
    if (elementalSuffix(label) || (generic && (info.element > 0 || elementalSuffix(alt))))
        return Row::Group::Elemental;
    return Row::Group::Ordinary;
}
inline bool before(const Row &a, const Row &b) {
    if (a.category != b.category)
        return a.category < b.category;
    if (a.distance != b.distance)
        return a.distance < b.distance;
    return a.key.id < b.key.id;
}
} // namespace eggs
