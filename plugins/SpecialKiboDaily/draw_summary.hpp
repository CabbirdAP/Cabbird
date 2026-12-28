#pragma once

#include "../GachaTracker/gacha_data.hpp"
#include "community.hpp"

namespace skd_share {

// The original store already de-duplicates history pages (type, record ID).
// Only count actual pull items. Extras, pity counters and exchanges aren't pulls.
inline std::map<std::string, DrawRows> DrawDays(const gachatracker::Store& store, const gachatracker::Infos& infos,
                                                int zone, std::int64_t now) {
    std::map<std::string, std::map<DrawRow, int>> blocks;
    if (zone < -12 || zone > 14) return {};
    for (const auto& [type, records] : store) {
        if (!records || !type || type >= MemoryType) continue;
        bool priorSsr = false;
        for (const auto& p : gachatracker::Compute(*records, infos).pulls) {
            const auto& r = *p.record;
            const auto utc = gachatracker::Seconds(r.time);
            if (!r.recordId || !r.poolId || r.poolId > INT32_MAX || r.gachaType != type ||
                !p.item.id || p.item.id > INT32_MAX || utc <= 0 || utc > now) {
                priorSsr = false;
                continue;
            }
            const auto pool = infos.pools.find(r.poolId);
            if (pool != infos.pools.end() && pool->second.gachaType && pool->second.gachaType != type) {
                priorSsr = false;
                continue;
            }
            const std::time_t adjusted = utc + (zone - 4) * 3600LL;
            std::tm clock{};
            if (gmtime_s(&clock, &adjusted)) continue;
            char day[16]{};
            if (!std::strftime(day, sizeof(day), "%Y-%m-%d", &clock) || std::string_view(day) < "2026-11-26") {
                priorSsr = false;
                continue;
            }
            const int rank = p.rarity >= 1 && p.rarity <= 4 ? p.rarity : 0;
            int gap = 0, featured = -1;
            if (rank == gachatracker::kSsr) {
                // A truncated history starts with an unknown previous SSR.
                if (priorSsr && p.gap > 0 && p.gap <= 10000) gap = p.gap;
                priorSsr = true;
                if (pool != infos.pools.end() && !pool->second.up.empty()) featured = p.lost ? 0 : 1;
            } else if (!rank) priorSsr = false;
            ++blocks[day][{static_cast<int>(type), static_cast<int>(r.poolId), static_cast<int>(p.item.type),
                          static_cast<int>(p.item.id), rank, featured, gap, (clock.tm_hour + 4) % 24, 0}];
        }
    }
    std::map<std::string, DrawRows> days;
    for (const auto& [day, groups] : blocks) {
        auto& rows = days[day];
        rows.reserve(groups.size());
        for (const auto& [key, n] : groups) {
            rows.push_back(key);
            rows.back().back() = n;
        }
        if (!ValidDraws(rows)) days.erase(day);
    }
    return days;
}

} // namespace skd_share
