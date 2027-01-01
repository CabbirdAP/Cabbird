#pragma once

#include "community.hpp"
#include "rank_observation.hpp"

namespace skd_share {

struct DaySummary {
    Memories memories;
    Report report;
    std::array<std::uint64_t, 5> exact{};
    std::array<std::uint64_t, 3> ordinary{}, kills{};
    std::array<std::uint64_t, 2> excluded{};
    bool baseline{}, details{}, unreadable{};
    Comparisons comparisons;
    OpeningProof batches;
};

inline constexpr unsigned MaxDays = 60;
inline constexpr std::size_t MaxBody = 256u * 1024u;

struct OutgoingDay {
    std::string day;
    std::shared_ptr<const DaySummary> summary;
    Delivery receipt;
};
struct Envelope {
    std::string body;
    std::vector<std::string> dates;
};

// The worker receives immutable summaries and per-day tokens only.
// The local character key never enters the wire format.
inline Envelope Pack(std::string_view client, std::string_view today,
                     const std::vector<OutgoingDay>& candidates) {
    Envelope out;
    if (!KnownClient(client) || candidates.empty()) return out;
    std::string packed = R"({"v":2,"region":")" + std::string(client) + R"(","days":[)";
    for (const auto& [date, summary, delivery] : candidates) {
        if (!summary || !EligibleDay(date, today) || delivery.sent ||
            (!out.dates.empty() && date <= out.dates.back())) return {};
        if (candidates.size() == 1) {
            out.body = Payload(client, date, summary->report, &delivery);
            out.dates.push_back(date);
            return out;
        }
        auto member = Payload(client, date, summary->report, &delivery, true);
        if (member.empty() || packed.size() + member.size() + 3 > MaxBody) break;
        if (!out.dates.empty()) packed.push_back(',');
        packed += member;
        out.dates.push_back(date);
        if (out.dates.size() == MaxDays) break;
    }
    if (out.dates.size() < 2) {
        const auto& first = candidates.front();
        out.dates = {first.day};
        out.body = Payload(client, first.day, first.summary->report, &first.receipt);
    } else {
        packed += "]}";
        out.body = std::move(packed);
    }
    return out;
}

inline nlohmann::json Receipt(const Delivery& r) {
    return {{"id", r.id}, {"series", r.series}, {"revision", r.revision}, {"sent", r.sent}, {"conflict", r.conflict},
            {"tooLarge", r.tooLarge}, {"rejected", r.rejected}, {"zone", r.zone},
            {"next", r.next}, {"failures", r.failures}};
}

inline std::string SerializeDay(std::string_view date, const DaySummary& day) {
    const auto& report = day.report;
    auto snapshot = Receipt(report);
    snapshot["rows"] = Rows(report.totals);
    report.timing.Write(snapshot);
    WriteAcquisitionDetails(snapshot, report.totals);
    if (!report.draws.empty()) snapshot["draws"] = report.draws;
    if (report.drawsOnly) snapshot["drawsOnly"] = true;
    if (report.field) snapshot["field"] = *report.field;
    if (!report.pairs.empty()) snapshot["pairs"] = report.pairs;
    if (!report.focus.empty()) snapshot["focus"] = report.focus;
    nlohmann::json saved{{"version", 1}, {"day", date}, {"summary", std::move(snapshot)},
        {"memories", day.memories}, {"exact", day.exact}, {"ordinary", day.ordinary}, {"kills", day.kills}, {"excluded", day.excluded},
        {"baseline", day.baseline}, {"details", day.details}};
    day.comparisons.Write(saved);
    if (!day.batches.spans.empty()) saved["batches"]=day.batches.Save();
    return saved.dump();
}

inline std::shared_ptr<const DaySummary> ParseDay(const std::string& date, nlohmann::json& doc,
                                                   const nlohmann::json& receipt) {
    if (doc.at("version") != 1 || doc.at("day") != date || !Date(date)) return {};
    auto result = std::make_shared<DaySummary>();
    if (doc.contains("memories")) doc.at("memories").get_to(result->memories);
    auto state = LocalState(Book{});
    state["reports"][date] = std::move(doc.at("summary"));
    // Use exactly the same row and range checks as the active journal.
    auto book = Restore(state);
    if (book.unreadable || book.reports.size() != 1) return {};
    result->report = std::move(book.reports.begin()->second);
    const auto& r = result->report;
    if (receipt.at("id") != r.id || receipt.value("series", "") != r.series || receipt.at("zone") != r.zone ||
        receipt.at("revision") != r.revision) return {};
    doc.at("exact").get_to(result->exact);
    doc.at("ordinary").get_to(result->ordinary);
    doc.at("kills").get_to(result->kills);
    if (doc.contains("excluded")) doc.at("excluded").get_to(result->excluded);
    doc.at("baseline").get_to(result->baseline);
    doc.at("details").get_to(result->details);
    result->comparisons.Read(doc);
    if (doc.contains("batches")) result->batches.Load(doc.at("batches"));
    return result;
}

// The index changes only on a transition (close, attempt or acknowledgement).
// A busy live day never serializes yesterday's counts or individual details.
struct History {
    std::map<std::string, std::shared_ptr<const DaySummary>> days;
    std::map<std::string, Delivery> deliveries;
    std::set<std::string> additions;
    std::vector<std::string> batch;
    unsigned limit{MaxDays};
    // Deletion intent remains indexed until both the live day and the
    // physical files have been updated. Sent tombstones contain dates only.
    std::set<std::string> removing, sentDates, drawExcluded;
    std::string clearDate;
    unsigned clearSerial{};
    std::uint64_t revision{}, saved{};
    std::size_t remaining{};
    bool reserved{};

    void Add(const std::string& date, std::shared_ptr<DaySummary> day) {
        if (sentDates.contains(date) || removing.contains(date) || !days.emplace(date, day).second) return;
        auto& delivery = deliveries[date];
        delivery = day->report;
        delivery.durable = false;
        if (!ValidTotals(day->report.totals)) delivery.tooLarge = true;
        additions.insert(date);
        ++revision;
    }

    bool Prepare(std::string_view scope) {
        for (const auto& date : additions) {
            auto& delivery = deliveries.at(date);
            if (!delivery.id.empty()) continue;
            if (!delivery.Prepare(scope, date, Channel::Kibo)) return false;
            auto copy = std::make_shared<DaySummary>(*days.at(date));
            static_cast<Delivery&>(copy->report) = delivery;
            days[date] = std::move(copy);
        }
        return true;
    }

    std::string Index(std::string_view client, const Book& book) const {
        auto dates = nlohmann::json::object();
        for (const auto& [date, r] : deliveries) dates[date] = Receipt(r);
        return nlohmann::json{{"version", 1}, {"client", client}, {"dates", std::move(dates)},
            {"batch", batch}, {"limit", limit}, {"lastDay", book.lastDay},
            {"removing", removing}, {"sentDates", sentDates}, {"drawExcluded", drawExcluded}, {"clearDate", clearDate}, {"clearSerial", clearSerial},
            {"lastAt", book.lastAt}, {"lastStatus", book.lastStatus},
            {"limitedUntil", book.limitedUntil}, {"origin", book.origin}}.dump();
    }

    bool RestoreDelivery(const std::string& date, const nlohmann::json& value) {
        Delivery delivery;
        value.at("id").get_to(delivery.id);
        delivery.series = value.value("series", "");
        if (!delivery.series.empty() && !ValidId(delivery.series)) return false;
        value.at("revision").get_to(delivery.revision);
        value.at("zone").get_to(delivery.zone);
        value.at("sent").get_to(delivery.sent);
        value.at("conflict").get_to(delivery.conflict);
        value.at("tooLarge").get_to(delivery.tooLarge);
        value.at("rejected").get_to(delivery.rejected);
        value.at("next").get_to(delivery.next);
        value.at("failures").get_to(delivery.failures);
        if (delivery.failures > 6 || !ValidId(delivery.id) || delivery.revision < 1) return false;
        delivery.durable = true;
        deliveries.emplace(date, std::move(delivery));
        days.emplace(date, nullptr);
        ++remaining;
        return true;
    }

    void Finish(Book& book, unsigned status, std::int64_t now, unsigned retryAfter) {
        if (batch.empty()) return;
        // The server commits all dates or none. Split a rejected group only
        // after backing off. Isolate the offending date without losing others.
        const bool split = batch.size() > 1 &&
            (status == 409 || status == 413 || status == 422 || status == 429);
        const bool terminal = status == 204 || status == 409 || status == 413 || status == 422;
        for (const auto& date : batch) {
            auto& receipt = deliveries.at(date);
            book.Finish(date, receipt, receipt.revision, status, now, retryAfter);
            if (split) receipt.conflict = receipt.tooLarge = receipt.rejected = false;
        }
        if (split) limit = static_cast<unsigned>(batch.size() / 2);
        else if (terminal) limit = MaxDays;
        if (terminal || split) batch.clear();
        reserved = false;
        ++revision;
    }
};

} // namespace skd_share
