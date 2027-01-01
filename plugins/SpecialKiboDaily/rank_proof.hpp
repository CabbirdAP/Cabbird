// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "draw_summary.hpp"
#include "reward_upload.hpp"

namespace skd_rank {

// A V2 report proves the totals. These optional markers only retain the
// first verified interval and the strongest actual ten-pull in that report.
// No account, record IDs, exact timestamps or sequence of pulls are sent.
// Ten scalar facts plus, if present, the sorted SSR item IDs of the
// best verified ten-pull. The list does not encode their draw order.
using Marker = std::vector<int>;
using Markers = std::map<std::string, std::map<std::array<int, 3>, Marker>>;
inline Markers DrawMarkers(const gachatracker::Store& store, const gachatracker::Infos& infos,
                           int zone, std::int64_t now) {
    Markers out;
    if (zone < -12 || zone > 14) return out;
    for (const auto& [type, records] : store) {
        if (!records || !type || type >= skd_share::MemoryType) continue;
        int previous{}, since{}, pool{}, carry = -1, before{}, origin{};
        std::set<int> seen;
        bool continuous = true;
        std::int64_t last{};
        const auto stats = gachatracker::Compute(*records, infos);
        for (const auto& p : stats.pulls) {
            const auto& r = *p.record;
            const auto utc = gachatracker::Seconds(r.time);
            if (!r.recordId || !r.poolId || r.poolId > INT32_MAX || r.gachaType != type ||
                !p.item.id || p.item.id > INT32_MAX || utc <= 0 || utc > now || utc < last ||
                p.rarity <= 0 || p.rarity > gachatracker::kSsr) { continuous = false; break; }
            last = utc;
            const auto found = infos.pools.find(r.poolId);
            if (found != infos.pools.end() && found->second.gachaType && found->second.gachaType != type) {
                continuous = false;
                break;
            }
            const auto pid = static_cast<int>(r.poolId);
            if (pid != pool) {
                // Alternating concurrent pools cannot prove an uninterrupted
                // start. Their ordinary totals still go through V2.
                if (!seen.insert(pid).second) { continuous = false; break; }
                pool = pid;
                carry = previous && since < 10000 ? since : -1;
                origin = carry < 0 ? 0 : previous;
                before = 0;
            }
            const std::time_t adjusted = utc + (zone - 4) * 3600LL;
            std::tm clock{};
            char day[16]{};
            if (gmtime_s(&clock, &adjusted) || !std::strftime(day, sizeof(day), "%Y-%m-%d", &clock) ||
                std::string_view(day) < "2026-11-26") { continuous = false; break; }
            const std::array<int,3> key{static_cast<int>(type),pool,clock.tm_hour >= 20 ? 1 : 0};
            auto& m = out[day].try_emplace(key, Marker{key[0],pool,key[2],before,carry,0,0,origin,0,0}).first->second;
            ++before;
            if (p.rarity == gachatracker::kSsr) {
                if (m[5] == 0) {
                    m[5] = before - m[3];
                    m[6] = static_cast<int>(p.item.id);
                }
                previous = pool;
                since = 0;
                carry = -1;
                origin = 0;
            } else ++since;
        }
        if (!continuous) {
            for (auto& [_, entries] : out)
                std::erase_if(entries, [type](const auto& kv){ return kv.first[0] == static_cast<int>(type); });
            continue;
        }
        // The SDK stores each genuine batch in one record. Never splice
        // consecutive single pulls, even if their timestamps are identical.
        for (const auto& r : *records) {
            int n{};
            std::vector<int> awarded;
            for (const auto& i : r.items) {
                if (!gachatracker::IsPull(i.type)) continue;
                ++n;
                const auto it = infos.items.find(gachatracker::Key(i.type,i.id));
                if (it != infos.items.end() && it->second.rarity == gachatracker::kSsr)
                    awarded.push_back(static_cast<int>(i.id));
            }
            if (n != 10) continue;
            const std::time_t adjusted = gachatracker::Seconds(r.time) + (zone - 4) * 3600LL;
            std::tm clock{};
            char day[16]{};
            if (gmtime_s(&clock,&adjusted) || !std::strftime(day,sizeof(day),"%Y-%m-%d",&clock)) continue;
            auto group = out.find(day);
            if (group == out.end()) continue;
            auto it = group->second.find({static_cast<int>(type),static_cast<int>(r.poolId),clock.tm_hour >= 20 ? 1 : 0});
            if (it == group->second.end()) continue;
            const int gold = static_cast<int>(awarded.size());
            if (gold > it->second[8]) {
                std::ranges::sort(awarded);
                it->second.resize(10);
                it->second[8] = gold;
                it->second.insert(it->second.end(), awarded.begin(), awarded.end());
            }
            ++it->second[9];
        }
    }
    return out;
}

struct Source {
    int channel{};
    std::string day;
    skd_share::Delivery delivery;
    std::shared_ptr<const skd_share::DaySummary> frozen;
    int total{};
    std::string Slot() const { return day + "/" + std::to_string(channel); }
};

inline bool Settled(const skd_share::Delivery& d, int zone) {
    return d.sent && !d.conflict && !d.rejected && !d.tooLarge && d.revision > 0 &&
           skd_share::ValidId(d.id) && zone >= -12 && zone <= 14 && d.zone == zone;
}
inline nlohmann::json Document(const Source& src, const std::string& client, const skd_share::DrawRows* rows,
                               const Markers* markers) {
    const skd_share::Report* report{};
    skd_share::Report reward;
    if (!src.channel) {
        if (!src.frozen || !src.frozen->report.draws.empty()) return {};
        report = &src.frozen->report;
    } else {
        if (!rows || rows->empty() || !skd_share::ValidDraws(*rows) ||
            skd_share::RewardQueue::Count(*rows) != src.total) return {};
        reward.drawsOnly = true;
        reward.draws = *rows;
        report = &reward;
    }
    auto proof = skd_share::Payload(client,src.day,*report,&src.delivery);
    if (proof.empty()) return {};
    auto result = nlohmann::json{{"receipt",nlohmann::json::parse(proof)}};
    if (!src.channel) src.frozen->comparisons.Attach(result,*report);
    if (src.channel==2 && src.frozen) src.frozen->batches.Attach(result,src.frozen->memories);
    if (src.channel == 1 && markers) {
        const auto it = markers->find(src.day);
        if (it != markers->end())
            for (const auto& [_, mark] : it->second) result["draws"].push_back(mark);
    }
    return result;
}

} // namespace skd_rank
