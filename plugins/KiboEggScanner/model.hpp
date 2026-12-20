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
    int rarity{};
    void intersect(const Info& other) {
        if (rarity != other.rarity)
            rarity = 0;
        if (name != other.name)
            name.clear();
    }
};
struct Candidates {
    enum Source : unsigned { Map = 1, Cache = 2, Unit = 4 };
    std::map<int, unsigned> ids;
    void add(const std::vector<int>& list, Source source) {
        for (int id : list)
            if (id > 0)
                ids[id] |= source;
    }
    unsigned source(int id) const {
        auto it = ids.find(id);
        return it == ids.end() ? 0u : it->second;
    }
};
enum class Evidence { Live, Map, Cache };
struct Identity {
    int map{}, id{}, spawn{};
    uint64_t generation{}, player{}, sceneToken{};
    bool operator==(const Identity&) const = default;
};
struct Row {
    Identity key;
    Info info;
    std::string label;
    enum class Group { Special, Unclassified, Ordinary };
    Group category{Group::Unclassified};
    Evidence evidence{};
    double x{}, y{}, z{}, distance{};
};
inline bool valid(const Row& row) {
    return row.key.id > 0 && row.key.map > 0 && row.key.player && (row.x || row.y || row.z) && std::abs(row.x) <= 1e6 &&
           std::abs(row.y) <= 1e6 && std::abs(row.z) <= 1e6;
}
inline bool sameTarget(const Row& old, const Row& now) {
    if (!valid(old) || !valid(now) || old.key != now.key)
        return false;
    if (old.evidence != Evidence::Cache && now.evidence == Evidence::Cache)
        return false;
    // A record replaced in situ or moved to a different nest needs a new click.
    return std::hypot(old.x - now.x, old.y - now.y, old.z - now.z) <= 8.0;
}
// Game-localized item names, not UI translations. A spawn name takes precedence
// over the fallback template, which may be shared across different spawners.
inline Row::Group classify(std::string_view label) {
    using namespace cabbird::plugins::world_hud;
    label = TrimEgg(label);
    if (IsSpecialEgg(label))
        return Row::Group::Special;
    for (auto word : {"\u666e\u901a", "\u901a\u5e38", "\u4e00\u822c", "Normal ", "Common ", "Ordinary "})
        if (label.starts_with(word))
            return Row::Group::Ordinary;
    return Row::Group::Unclassified;
}
inline bool before(const Row& a, const Row& b) {
    if (a.category != b.category)
        return a.category < b.category;
    if (a.distance != b.distance)
        return a.distance < b.distance;
    return a.key.id < b.key.id;
}
} // namespace eggs
