#pragma once

#include "history.hpp"

namespace skd_share {

// Each source has its own per-day receipt. A successful revision
// acknowledges only the pulls in that request, even when new pulls arrive
// while the Worker is waiting for an HTTP response.
enum class RewardSource { Pulls, Memories };
struct RewardDay {
    Delivery receipt;
    DrawRows rows;
    int total{}, acknowledged{}, goal{};
    bool Pending() const { return total > acknowledged && !receipt.conflict && !receipt.rejected && !receipt.tooLarge; }
};

struct RewardBatch {
    struct Part {
        std::string date, id;
        int revision{}, count{};
    };
    RewardSource source{};
    std::vector<Part> parts;
    std::vector<OutgoingDay> days;
    bool today{};
};

struct RewardQueue {
    std::map<std::string, RewardDay> days;
    bool started{};
    // The verified history callback can arrive after the player has resumed
    // sharing. Include its first complete snapshot, even below the normal
    // threshold. Persist this intent across a restart during synchronization.
    bool resumeSync{};
    unsigned limit{MaxDays};
    unsigned lastStatus{};

    static int Count(const DrawRows& rows) {
        int total{};
        for (const auto& row : rows) total += row.back();
        return total;
    }
    bool Put(const std::string& day, const DrawRows& rows, int zone) {
        if (rows.empty() || !ValidDraws(rows) || zone == 99 || !Date(day)) return false;
        const auto count = Count(rows);
        auto& entry = days[day];
        auto& r = entry.receipt;
        // A re-read, changing the display language or a shorter history
        // window cannot create new pulls or subtract accepted ones.
        if (count <= entry.total || r.revision == MaxRevision) return false;
        if (entry.total) ++r.revision;
        entry.total = count;
        entry.rows = rows;
        r.zone = zone;
        r.sent = r.durable = false;
        return true;
    }
    std::uint64_t Waiting() const {
        std::uint64_t total{};
        for (const auto& [date, entry] : days)
            if (entry.Pending()) total += entry.total - entry.acknowledged;
        return total;
    }
    // Set all targets together before the first batch. A 60-day batch
    // boundary must not strand a remaining group of fewer than 50 pulls.
    bool Plan(RewardSource source, const std::string& today, bool force = false) {
        if (!force && source == RewardSource::Pulls && started && Waiting() < 50) return false;
        bool changed = false;
        for (auto& [date, entry] : days) {
            if (!entry.Pending() || date > today || entry.goal >= entry.total ||
                (!force && source == RewardSource::Memories && date == today)) continue;
            entry.goal = entry.total;
            entry.receipt.durable = false;
            changed = true;
        }
        return changed;
    }
    bool AfterSync(const std::string& today, bool enabled) {
        const bool resume = enabled && std::exchange(resumeSync, false);
        return Plan(RewardSource::Pulls, today, resume) || resume;
    }
    bool Prepare(std::string_view scope, Channel channel) {
        for (auto& [date, entry] : days) {
            auto& receipt = entry.receipt;
            if (receipt.durable) continue;
            // A complete draw history has a reproducible monotonic revision.
            // The same pulls read on a new install must get the same revision.
            if (channel == Channel::Pulls && (receipt.id.empty() || receipt.id == DailyId(scope, date, channel)))
                receipt.revision = entry.total;
            if (!receipt.Prepare(scope, date, channel)) return false;
        }
        return true;
    }
    void Saved(const RewardQueue& written) {
        for (const auto& [date, saved] : written.days) {
            auto it = days.find(date);
            if (it == days.end()) continue;
            auto& current = it->second;
            if (current.receipt.id == saved.receipt.id && current.receipt.revision == saved.receipt.revision &&
                current.goal == saved.goal && current.acknowledged == saved.acknowledged)
                current.receipt.durable = true;
        }
    }
    bool Ready(const RewardDay& entry, int zone, std::int64_t now) const {
        const auto& r = entry.receipt;
        return entry.Pending() && r.zone == zone && r.durable && now >= r.next && entry.goal > entry.acknowledged;
    }
    RewardBatch Pick(RewardSource source, const std::string& today, int zone, std::int64_t now) const {
        RewardBatch out;
        out.source = source;
        for (const auto& [date, entry] : days) {
            if (date > today || (date == today && !out.days.empty())) break;
            if (!Ready(entry, zone, now)) continue;
            const auto& r = entry.receipt;
            auto data = std::make_shared<DaySummary>();
            static_cast<Delivery&>(data->report) = r;
            data->report.drawsOnly = true;
            data->report.draws = entry.rows;
            out.today = date == today;
            out.parts.push_back({date, r.id, r.revision, entry.total});
            out.days.push_back({date, std::move(data), r});
            if (out.days.size() >= limit) break;
        }
        return out;
    }
    void Finish(Book& book, const RewardBatch& batch, unsigned status, std::int64_t now, unsigned retryAfter,
                const std::string& today) {
        const bool split = batch.parts.size() > 1 &&
            (status == 409 || status == 413 || status == 422 || status == 429);
        for (const auto& part : batch.parts) {
            auto it = days.find(part.date);
            if (it == days.end() || it->second.receipt.id != part.id) continue;
            auto& entry = it->second;
            auto& r = entry.receipt;
            book.Finish(part.date, r, part.revision, status, now, retryAfter);
            lastStatus = status;
            if (split) r.conflict = r.tooLarge = r.rejected = false;
            if (status == 204) {
                started = true;
                entry.acknowledged = (std::max)(entry.acknowledged, part.count);
                // Pulls arriving during a request start a fresh threshold.
                // An explicit resume can have raised the target while this
                // older request was in flight. Acknowledge only that request.
                if (batch.source == RewardSource::Memories && part.date < today)
                    entry.goal = entry.total;
                else entry.goal = (std::max)(entry.goal, entry.acknowledged);
                if (entry.total == entry.acknowledged) entry.rows.clear();
            }
            r.durable = false;
        }
        if (batch.source == RewardSource::Pulls && status == 204 && Waiting() >= 50)
            Plan(batch.source, today);
        if (split) limit = static_cast<unsigned>(batch.parts.size() / 2);
        else if (status == 204) limit = MaxDays;
    }
    nlohmann::json State() const {
        auto entries = nlohmann::json::object();
        for (const auto& [date, entry] : days)
            entries[date] = {Receipt(entry.receipt), entry.total, entry.acknowledged, entry.goal, entry.rows};
        return {{"started", started}, {"resumeSync", resumeSync}, {"limit", limit}, {"status", lastStatus}, {"days", std::move(entries)}};
    }
    bool Read(const nlohmann::json& doc, RewardSource source) {
        started = doc.at("started").get<bool>();
        resumeSync = source == RewardSource::Pulls && doc.value("resumeSync", false);
        limit = doc.at("limit").get<unsigned>();
        lastStatus = doc.value("status", 0u);
        if (!limit || limit > MaxDays || !doc.at("days").is_object()) return false;
        History parsed;
        for (const auto& [date, data] : doc.at("days").items()) {
            if (!Date(date) || !parsed.RestoreDelivery(date, data.at(0))) return false;
            auto& entry = days[date];
            entry.receipt = parsed.deliveries.at(date);
            data.at(1).get_to(entry.total);
            data.at(2).get_to(entry.acknowledged);
            data.at(3).get_to(entry.goal);
            data.at(4).get_to(entry.rows);
            if (entry.total <= 0 || entry.total > 100000 || entry.acknowledged < 0 ||
                entry.acknowledged > entry.goal || entry.goal > entry.total ||
                !ValidDraws(entry.rows) || (entry.total != entry.acknowledged &&
                Count(entry.rows) != entry.total)) return false;
            for (const auto& row : entry.rows)
                if ((row[0] == MemoryType) != (source == RewardSource::Memories)) return false;
        }
        return true;
    }
};

} // namespace skd_share
