#pragma once

#include "community.hpp"
#include <array>
#include <map>
#include <numeric>
#include <optional>
#include <vector>

namespace skd_share {

// The same public selection a reader can make on the website. today is
// local cache scope only. Individual measurements never enter this key.
struct PeerKey {
    std::string region, today;
    int period{}, source{}, species{}, egg{}, affix{-2};
    auto operator<=>(const PeerKey&) const = default;
    bool Hatch() const { return source >= -7 && source <= -5; }
    bool Valid() const {
        return KnownClient(region) && Date(today) && (period == 1 || period == 7 || period == 30) &&
               (Hatch() || source == -4 || source == -2 || source == 1 || source == 5) && species >= 0 && egg >= 0 &&
               (species || egg) && (!egg || source == -5) && affix >= -2 && affix <= 4095 && (egg || affix == -2);
    }
    std::string Params() const {
        if (!Valid()) return {};
        std::string q =
            "?region=" + region + "&period=" + std::to_string(period) + "&source=" + std::to_string(source);
        if (species) q += "&species=" + std::to_string(species);
        if (egg) q += "&egg=" + std::to_string(egg) + "&affix=" + std::to_string(affix);
        return q;
    }
    std::wstring Path() const {
        const auto q = Params();
        return q.empty() ? std::wstring{} : L"/v2/peers" + std::wstring(q.begin(), q.end());
    }
};

using PeerCount = std::uint64_t;
struct PeerBand {
    std::array<PeerCount, 9> grades{};
    std::array<PeerCount, 6> crowns{};
    std::array<std::array<PeerCount, 9>, 6> axes{};
    std::map<int, std::map<int, PeerCount>> jobs;
    PeerCount reads{};
    std::map<int, PeerCount> talents;
};
struct Outcome {
    int species{};
    std::array<PeerCount, 6> counts{};
    std::array<std::string, 3> labels;
};
struct Comparison {
    std::string through;
    bool published{}, more{}, incomplete{};
    std::uint64_t expires{};
    std::array<PeerCount, 6> counts{};
    // 0 ordinary, 1..5 original variants. 6 is a separate, broader sample.
    std::array<PeerBand, 7> bands;
    std::vector<Outcome> outcomes;
};

template <class Range> inline PeerCount MeasuredCount(const Range& values) {
    return std::accumulate(values.begin(), values.end(), PeerCount{});
}

struct Relative {
    PeerCount sample{}, same{}, higher{};
};
template <std::size_t N> inline Relative CompareAt(const std::array<PeerCount, N>& values, int grade) {
    if (grade < 1 || grade > int(N)) return {};
    return {MeasuredCount(values), values[grade - 1],
            std::accumulate(values.begin() + grade, values.end(), PeerCount{})};
}
inline Relative CompareJob(const std::map<int, PeerCount>& scores, int score) {
    Relative r;
    if (!LaborScore(score)) return r;
    for (auto [value, count] : scores) {
        r.sample += count;
        if (value > score) r.higher += count;
        if (value == score) r.same = count;
    }
    return r;
}

namespace peer_details {
using Json = nlohmann::json;
inline PeerCount Number(const Json& n) {
    if (!n.is_number_integer() || n < 0 || n > 1000000000000LL) throw std::invalid_argument("peer count");
    return n.get<PeerCount>();
}
template <std::size_t N> inline void Bins(const Json& a, std::array<PeerCount, N>& out) {
    if (!a.is_array() || a.size() != N) throw std::invalid_argument("peer bins");
    for (std::size_t i = 0; i < N; ++i) out[i] = Number(a[i]);
}
inline int Index(const Json& value, int maximum) {
    const auto n = Number(value);
    if (n > static_cast<PeerCount>(maximum)) throw std::invalid_argument("peer index");
    return static_cast<int>(n);
}
inline bool Row(const Json& a, std::size_t n) {
    return a.is_array() && a.size() == n;
}

inline bool Outcomes(const Json& doc, Comparison& c) {
    const auto& rows = doc.at("outcomes");
    if (!rows.is_array() || rows.size() > 32) return false;
    auto remaining = c.counts;
    std::set<int> seen;
    for (const auto& row : rows) {
        if (!Row(row, 3) || !Row(row.at(2), 3)) return false;
        auto& o = c.outcomes.emplace_back();
        o.species = Index(row[0], INT_MAX);
        if (!o.species || !seen.insert(o.species).second) return false;
        Bins(row[1], o.counts);
        for (std::size_t i = 0; i < remaining.size(); ++i) {
            if (remaining[i] < o.counts[i]) return false;
            remaining[i] -= o.counts[i];
        }
        for (int i = 0; i < 3; ++i) {
            auto& name = o.labels[i];
            row[2][i].get_to(name);
            if (name.size() > 120 || name.find_first_of("<>{}%#") != name.npos ||
                std::ranges::any_of(name, [](unsigned char b) { return b < 32 || b == 127; }))
                return false;
        }
    }
    c.more = doc.value("more", false) || MeasuredCount(remaining) > 0;
    return true;
}

inline bool Bands(const Json& doc, Comparison& result) {
    const auto& rows = doc.at("bands");
    if (!rows.is_array() || rows.size() > 7) return false;
    std::array<bool, 7> seen{};
    for (const auto& row : rows) {
        if (!Row(row, 4) || !Row(row[3], 6)) return false;
        const auto k = Index(row[0], 6);
        if (std::exchange(seen[k], true)) return false;
        auto& group = result.bands[k];
        Bins(row[1], group.grades);
        Bins(row[2], group.crowns);
        for (int axis = 0; axis < 6; ++axis) {
            Bins(row[3][axis], group.axes[axis]);
            if (MeasuredCount(group.axes[axis]) != MeasuredCount(group.axes.front())) return false;
        }
    }
    for (const bool jobs : {true, false}) {
        const auto& series = doc.at(jobs ? "jobs" : "traits");
        if (!series.is_array() || series.size() > (jobs ? 54u : 6u)) return false;
        for (const auto& row : series) {
            if (!Row(row, 3) || !row[2].is_array()) return false;
            const int kind = Index(row[0], 5);
            auto& group = result.bands[kind];
            const int job = jobs ? Index(row[1], 11) : 0;
            if (jobs) {
                if (!LaborJob(job) || group.jobs.contains(job)) return false;
            } else {
                if (group.reads) return false;
                group.reads = Number(row[1]);
                if (!group.reads) return false;
                result.bands[6].reads += group.reads;
            }
            auto& hist = jobs ? group.jobs[job] : group.talents;
            auto& combined = jobs ? result.bands[6].jobs[job] : result.bands[6].talents;
            PeerCount carriers{};
            for (const auto& pair : row[2]) {
                if (!Row(pair, 2)) return false;
                const int value = Index(pair[0], INT_MAX);
                const auto n = Number(pair[1]);
                if (!n || (jobs ? !LaborScore(value) : (!TalentId(value) || n > group.reads)) ||
                    !hist.emplace(value, n).second)
                    return false;
                combined[value] += n;
                carriers += n;
            }
            if (!jobs && (carriers < group.reads || carriers > group.reads * 16)) return false;
        }
    }
    result.incomplete = doc.value("jobsOmitted", false) || doc.value("traitsOmitted", false);
    return true;
}
} // namespace peer_details

inline std::optional<Comparison> ParsePeers(const PeerKey& key, std::string_view body) noexcept {
    try {
        if (!key.Valid() || body.empty() || body.size() > 65536) return {};
        const auto doc = nlohmann::json::parse(body, [](int depth, auto, const auto&) {
            if (depth > 6) throw std::invalid_argument("peer depth");
            return true;
        });
        if (doc.at("v") != 1 || doc.at("region") != key.region || doc.at("source") != key.source ||
            doc.at("period") != key.period || doc.at("species") != key.species || doc.at("egg") != key.egg ||
            doc.at("affix") != key.affix)
            return {};
        Comparison out;
        doc.at("day").get_to(out.through);
        const auto end = Date(out.through);
        if (!end || *end + std::chrono::days{1} != *Date(key.today)) return {};
        doc.at("published").get_to(out.published);
        peer_details::Bins(doc.at("counts"), out.counts);
        if (!out.published) return MeasuredCount(out.counts) ? std::nullopt : std::optional{out};
        if (!(key.species ? peer_details::Bands(doc, out) : peer_details::Outcomes(doc, out))) return {};
        return out;
    } catch (...) {
        return {};
    }
}
} // namespace skd_share
