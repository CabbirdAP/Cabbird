#pragma once
// The work (home job) scores of the kibo in the spawn catalog, from AzurPromiliaData
// (pet_home_talent), embedded at build time as assets/data/work_kibo.tsv. Pure data.
#include "azur/work_data.hpp"
#include "azur/kibo_points.hpp"
#include "../RouteCapture/settings.hpp"

#include <algorithm>
#include <charconv>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace route_capture {
struct WorkKibo {
    int job{}, species{}, low{}, high{}, size{};
    std::string name_tw, name_zh, name_ja;
    std::map<std::int32_t, int> points, bosses;  // spawn points and boss points by map
    [[nodiscard]] int Pick() const { return WorkPick(job, species); }
    // The scores are drawn higher in a higher world: what counts is the highest unlocked world
    // level when the kibo is caught (worlds 4 to 7 are the same). A fixed score stays.
    [[nodiscard]] int Low(int world) const { return low == high ? low : low + (world >= 4 ? 15 : world == 3 ? 9 : world == 2 ? 2 : 0); }
    [[nodiscard]] int High(int world) const { return low == high ? high : high + (world >= 4 ? 18 : world == 3 ? 11 : world == 2 ? 3 : 0); }
    [[nodiscard]] int Points(std::int32_t map, bool without_bosses) const {
        const auto count = [&](const auto& of) { const auto found = of.find(map); return found == of.end() ? 0 : found->second; };
        return count(points) + (without_bosses ? 0 : count(bosses));
    }
    // 0 the best, 3 the worst, by the middle of the range: a score drawn between 10 and 70 is mostly a poor one.
    [[nodiscard]] int Tier() const { return low + high >= 120 ? 0 : low + high >= 100 ? 1 : low + high >= 80 ? 2 : 3; }
    [[nodiscard]] bool BossOnly() const { return points.empty() && !bosses.empty(); }
};

// By job, the best tier and scores first.
inline std::vector<WorkKibo> LoadWorkKibo(const azur::KiboCatalog& catalog) {
    std::vector<WorkKibo> rows;
    std::string_view table = azur::work_sources::work_kibo;
    while (!table.empty()) {
        const auto end = table.find('\n');
        auto line = table.substr(0, end);
        table.remove_prefix(end == std::string_view::npos ? table.size() : end + 1);
        WorkKibo row;
        bool valid = true;
        for (auto* value : {&row.job, &row.species, &row.low, &row.high, &row.size}) {
            const auto tab = line.find('\t');
            if (tab == std::string_view::npos) { valid = false; break; }
            const auto parsed = std::from_chars(line.data(), line.data() + tab, *value);
            if (parsed.ec != std::errc{} || parsed.ptr != line.data() + tab) { valid = false; break; }
            line.remove_prefix(tab + 1);
        }
        if (!valid) continue;
        row.name_tw = line;
        for (const auto& point : catalog.Points()) {
            if (point.species != row.species) continue;
            row.name_zh = point.name_zh;
            row.name_ja = point.name_ja;
            ++(point.kind == azur::kKiboBoss ? row.bosses : row.points)[point.scene];
        }
        if (!row.points.empty() || !row.bosses.empty()) rows.push_back(std::move(row));
    }
    std::stable_sort(rows.begin(), rows.end(), [](const WorkKibo& a, const WorkKibo& b) {
        if (a.job != b.job) return a.job < b.job;
        if (a.Tier() != b.Tier()) return a.Tier() < b.Tier();
        return a.high != b.high ? a.high > b.high : a.low > b.low;
    });
    return rows;
}
}
