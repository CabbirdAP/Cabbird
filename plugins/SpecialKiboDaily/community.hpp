#pragma once

#include "wild_identity.hpp"
#include "wild_survey.hpp"

#include <windows.h>
#include <bcrypt.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <compare>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#ifndef CABBIRD_KIBO_STATS_ORIGIN
#define CABBIRD_KIBO_STATS_ORIGIN ""
#endif

namespace skd_share {

// This is a build setting, never a URL read from a player file or server response.
// The hosted journal moved with its receipts. Recognise only that exact
// historical destination when restoring saved state. An offline or custom
// build never adopts the hosted service's grants or pending deliveries.
inline constexpr std::string_view HostedOrigin = "https://kibo-daily-preview.go.altare.global";
inline constexpr std::string_view FormerOrigin = "https://kibo-daily-production.up.railway.app";
inline constexpr std::string_view Origin = std::string_view(CABBIRD_KIBO_STATS_ORIGIN) == FormerOrigin ?
    HostedOrigin : std::string_view(CABBIRD_KIBO_STATS_ORIGIN);
inline constexpr std::string_view StoredOrigin(std::string_view value) {
    return Origin == HostedOrigin && value == FormerOrigin ? HostedOrigin : value;
}
// Keep the v2 incident key stable across the move, including repeat logins
// from other devices. This namespace is never used to open a connection.
inline constexpr std::string_view IncidentNamespace = Origin == HostedOrigin ? FormerOrigin : Origin;
inline constexpr bool ValidOrigin(std::string_view url) {
    if (!url.starts_with("https://")) return false;
    url.remove_prefix(8);
    if (url.empty() || url.size() > 253 || url.ends_with('.') || url.find('.') == url.npos) return false;
    while (!url.empty()) {
        const auto dot = url.find('.');
        const auto label = url.substr(0, dot);
        if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
        for (char ch : label)
            if (!(ch >= 'a' && ch <= 'z') && !(ch >= 'A' && ch <= 'Z') &&
                !(ch >= '0' && ch <= '9') && ch != '-') return false;
        if (dot == url.npos) break;
        url.remove_prefix(dot + 1);
    }
    return true;
}
inline constexpr bool Configured = ValidOrigin(Origin);

inline bool KnownClient(std::string_view region) {
    return region == "jp" || region == "cn" || region == "global";
}

inline bool HasService(std::string_view region) {
    return Configured && KnownClient(region);
}

inline std::optional<std::chrono::sys_days> Date(std::string_view text) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') return {};
    const auto field = [&](unsigned first, unsigned last) {
        unsigned value{};
        auto result = std::from_chars(text.data() + first, text.data() + last, value);
        return result.ec == std::errc{} && result.ptr == text.data() + last ? value : 0u;
    };
    const std::chrono::year_month_day date{std::chrono::year{int(field(0, 4))},
        std::chrono::month{field(5, 7)}, std::chrono::day{field(8, 10)}};
    if (!date.ok() || int(date.year()) < 1) return {};
    return std::chrono::sys_days{date};
}

inline bool EligibleDay(std::string_view date, std::string_view today) {
    const auto a = Date(date), b = Date(today);
    return a && b && *a < *b;
}

inline bool ValidId(std::string_view id) {
    return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == id.npos;
}

inline std::string HexId(const UCHAR* bytes) {
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    result.reserve(32);
    for (std::size_t i = 0; i < 16; ++i) {
        result.push_back(hex[bytes[i] >> 4]);
        result.push_back(hex[bytes[i] & 15]);
    }
    return result;
}

// Worker only. The scope already includes the verified client and both
// local character keys. Neither the scope nor a reusable player ID goes on
// the wire. These are daily pseudonyms, not authentication credentials.
enum class Channel { Kibo, Pulls, Memories };

inline std::string DailyId(std::string_view scope, std::string_view date, Channel channel) {
    if (scope.empty() || !Date(date)) return {};
    const auto source = channel == Channel::Kibo ? "kibo" : channel == Channel::Pulls ? "pulls" : "memories";
    auto input = std::string("cabbird/daily/v1/") + source + "/" + std::string(date) + "/" + std::string(scope);
    std::array<UCHAR, 32> digest{};
    if (!BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
        reinterpret_cast<PUCHAR>(input.data()), static_cast<ULONG>(input.size()),
        digest.data(), static_cast<ULONG>(digest.size())))) return {};
    return HexId(digest.data());
}

inline std::string NewId() {
    std::array<UCHAR, 16> bytes{};
    if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()),
                                       BCRYPT_USE_SYSTEM_PREFERRED_RNG))) return {};
    return HexId(bytes.data());
}

// Source is the local journal's inference. PetData.catchLevel is populated
// from suppressLv, which can default to zero. It is not a hatch receipt.
enum class AcquisitionSource {
    Unknown = 0, Capture = 1, Hatch = 2, Other = 4, ConfirmedCapture = 5, ConfirmedHatch = 6
};

enum class Place { Unverified, World, Instance };
inline bool EncounterSource(int source) { return source == 3 || source == 8 || source == 9; }
inline bool DefeatSource(int source) { return source == 7; }
inline bool Flash(int special) { return special == 2 || special == 3 || special == 5; }
inline bool Caught(int source) { return source == 1 || source == 5; }
inline bool Hatched(int source) { return source == 2 || source == 6; }
inline bool Measured(int source) { return Caught(source) || Hatched(source); }

// One Kibo has at most eight distinct factors, at most one of them rainbow.
// ReadCapture matches each id to its live TDPetDna row. The row's
// rarity determines whether a newly added factor is rainbow.
inline std::optional<int> Classify(const std::map<int, int>& rarities) {
    if (rarities.empty() || rarities.size() > 8) return {};
    int rainbow{};
    for (const auto& [id, rarity] : rarities) {
        if (id <= 0 || rarity < 1 || rarity > 6) return {};
        if (rarity == 6) {
            if (rainbow) return {};
            rainbow = id;
        }
    }
    return rainbow;
}

// Only a validated pet_egg table id and a set of the twelve egg_affix
// entries are public. A missing affix list is different from an empty one.
struct Egg {
    int id{}, mask{-1};
    auto operator<=>(const Egg&) const = default;
    bool Valid() const {
        return id > 0 && mask >= -1 && mask <= 4095;
    }
};

struct Group {
    int species{}, source{}, special{};
    Egg egg{};
    auto operator<=>(const Group&) const = default;
    bool Valid() const {
        if (egg != Egg{} && (source != 6 || !egg.Valid())) return false;
        if (!species) return EncounterSource(source) && special >= 1 && special <= 5;
        return species > 0 && source >= 0 && source <= 9 && special >= 0 && special <= 5;
    }
    bool Included() const { return special != 0 || Measured(source) || DefeatSource(source); }
};
inline constexpr std::array<std::string_view, 9> Letters{"F","E","D","C","B","A","S","SS","SSS"};
// Protocol order, independent of the game's display order. IDs are from
// pet_learningenum, levels from pet_talent_upgrade, crown from pet_talent.
inline constexpr std::array<std::uint32_t, 6> Axes{5, 1, 3, 7, 230, 229};
struct Aptitudes {
    int crown{};
    std::array<int, 6> levels{};
    bool operator==(const Aptitudes&) const = default;
    bool Complete() const {
        return std::ranges::all_of(levels, [](int n) { return n >= 1 && n <= 9; });
    }
    bool Empty() const { return !crown && levels == std::array<int, 6>{}; }
    bool Valid() const {
        return crown >= 0 && crown <= 6 && (Complete() || levels == std::array<int, 6>{});
    }
};

// A blank or partial read never contributes a sample. A repeated talent
// on one acquisition contributes once, even when it has multiple work roles.
inline bool TalentId(int id) { return id >= 10000000 && id <= 99999999; }
inline std::vector<int> TalentSet(std::vector<int> ids) {
    if (ids.size() > 16 || !std::ranges::all_of(ids, TalentId)) return {};
    std::ranges::sort(ids);
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

inline constexpr std::array<int, 9> LaborJobs{1, 2, 3, 4, 5, 6, 7, 9, 11};
using LaborGrade = std::pair<int, int>;
using LaborGrades = std::vector<LaborGrade>;
inline bool LaborJob(int id) { return std::ranges::find(LaborJobs, id) != LaborJobs.end(); }
inline bool LaborScore(int score) { return score >= 1 && score <= 10000; }

// Proto rows can repeat. Two different scores for one job invalidate the
// entire read. Neither a first/last winner nor a zero is a measurement.
inline LaborGrades LaborSet(LaborGrades rows) {
    if (rows.size() > 16) return {};
    std::ranges::sort(rows);
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    int previous{};
    for (const auto& [id, score] : rows) {
        if (!LaborJob(id) || !LaborScore(score) || previous == id) return {};
        previous = id;
    }
    return rows;
}

struct Counts {
    int amount{};
    std::array<int, 9> grades{};
    int classified{}, colored{};
    std::map<int, int> factors;
    std::array<int, 6> crowns{};
    std::array<std::array<int, 9>, 6> axes{};
    int talentReads{};
    std::map<int, int> talents;
    int laborReads{};
    std::map<LaborGrade, int> labor;
    bool operator==(const Counts&) const = default;
    void Add(int grade, int amountChange = 1, std::optional<int> factor = {}, const Aptitudes& aptitude = {}) {
        amount += amountChange;
        if (grade > 0) grades[grade - 1] += amountChange;
        if (aptitude.crown) crowns[aptitude.crown - 1] += amountChange;
        if (aptitude.Complete())
            for (std::size_t i{}; i < axes.size(); ++i) axes[i][aptitude.levels[i] - 1] += amountChange;
        if (factor) {
            classified += amountChange;
            if (*factor) {
                colored += amountChange;
                if (!(factors[*factor] += amountChange)) factors.erase(*factor);
            }
        }
    }
    static bool Present(const auto& counts) {
        return std::ranges::any_of(counts, [](int n) { return n != 0; });
    }
};
using Totals = std::map<Group, Counts>;
inline constexpr int MaxRevision = 2147483647;
inline constexpr int MaxCount = 100000;
inline constexpr std::size_t MaxRows = 4096;

inline bool ValidTotals(const Totals& totals) {
    if (totals.size() > MaxRows) return false;
    int left = MaxCount;
    for (const auto& [group, count] : totals) {
        if (!group.Valid() || !group.Included() || count.amount <= 0 || count.amount > left) return false;
        left -= count.amount;
        const int measured = Measured(group.source) ? count.amount : 0;
        const auto samples = [measured](const auto& bins) {
            int total{};
            for (const int n : bins) {
                if (n < 0 || n > measured - total) return -1;
                total += n;
            }
            return total;
        };
        const int complete = samples(count.axes.front());
        if (samples(count.grades) < 0 || samples(count.crowns) < 0 || complete < 0) return false;
        for (const auto& bins : count.axes) if (samples(bins) != complete) return false;
        if (count.talentReads < 0 || count.talentReads > measured) return false;
        int slots = 16 * count.talentReads;
        for (const auto& [id, n] : count.talents) {
            if (!TalentId(id) || n < 1 || n > count.talentReads || n > slots) return false;
            slots -= n;
        }
        if (slots > 15 * count.talentReads) return false;
        if (count.laborReads < 0 || count.laborReads > measured) return false;
        int observations{}, job{}, carriers{};
        for (const auto& [grade, n] : count.labor) {
            const auto [id, score] = grade;
            if (id != job) { job = id; carriers = 0; }
            if (!LaborJob(id) || !LaborScore(score) || n < 1 || n > count.laborReads - carriers)
                return false;
            carriers += n;
            observations += n;
        }
        if (observations < count.laborReads) return false;
        const int eligible = Flash(group.special) ? measured : 0;
        if (count.colored < 0 || count.classified < count.colored || count.classified > eligible) return false;
        int remaining = count.colored;
        for (const auto& [id, n] : count.factors) {
            if (id <= 0 || n <= 0 || n > remaining) return false;
            remaining -= n;
        }
        if (remaining) return false;
    }
    return true;
}

// Optional side tables preserve the historical rows and hash when absent.
inline void WriteAcquisitionDetails(auto& document, const Totals& totals) {
    for (const auto& [g, c] : totals) {
        if (c.laborReads) {
            auto scores = nlohmann::json::array();
            for (const auto& [grade, n] : c.labor) scores.push_back({grade.first, grade.second, n});
            document["labor"].push_back({g.species, g.source, g.special, g.egg.id, g.egg.mask,
                                         c.laborReads, std::move(scores)});
        }
        if (!c.talentReads) continue;
        auto bins = nlohmann::json::array();
        for (const auto& [id, n] : c.talents) bins.push_back({id, n});
        document["talents"].push_back({g.species, g.source, g.special, g.egg.id, g.egg.mask,
                                       c.talentReads, std::move(bins)});
    }
}

inline nlohmann::json Rows(const Totals& totals) {
    auto rows = nlohmann::json::array();
    for (const auto& [group, count] : totals) {
        rows.push_back({group.species, group.source, group.special, count.amount});
        const bool crown = Counts::Present(count.crowns), axes = Counts::Present(count.axes.front());
        if (Counts::Present(count.grades)) rows.back().push_back(count.grades);
        else if (count.classified || crown || axes || group.egg.id) rows.back().push_back(nlohmann::json::array());
        if (count.classified) {
            auto factors = nlohmann::json::array();
            for (const auto& [id, n] : count.factors) factors.push_back({id, n});
            rows.back().push_back({count.classified, count.colored, std::move(factors)});
        } else if (crown || axes || group.egg.id) rows.back().push_back(nlohmann::json::array());
        if (crown || axes) {
            auto detail = nlohmann::json::array();
            detail.push_back(crown ? nlohmann::json(count.crowns) : nlohmann::json::array());
            for (const auto& bins : count.axes)
                detail.push_back(axes ? nlohmann::json(bins) : nlohmann::json::array());
            rows.back().push_back(std::move(detail));
        } else if (group.egg.id) rows.back().push_back(nlohmann::json::array());
        if (group.egg.id) rows.back().push_back({group.egg.id, group.egg.mask});
    }
    return rows;
}

struct Delivery {
    std::string id, series;
    int revision{1};
    bool sent{}, conflict{}, tooLarge{}, rejected{};
    int zone{99}; // Local only. An unknown/legacy day must not be sent.
    std::int64_t next{};
    unsigned failures{};
    // Runtime only. An id + revision must be on disk before the first POST.
    bool durable{}, unreadable{};

    unsigned Spread(unsigned window) const {
        unsigned salt{};
        if (ValidId(id)) std::from_chars(id.data(), id.data() + 8, salt, 16);
        return salt % window;
    }

    bool Prepare(std::string_view scope, std::string_view date, Channel channel) {
        // Preserve old random receipts and any in-flight retries verbatim.
        if (!id.empty()) return true;
        auto token = DailyId(scope, date, channel);
        if (token.empty()) return false;
        // A reinstall cannot replay incremental observations. Keep a separate
        // per-report nonce so a partial day cannot overwrite the first copy.
        if (channel != Channel::Pulls) {
            series = NewId();
            if (series.empty()) return false;
        }
        id = std::move(token);
        if (next) next += Spread(900);
        return true;
    }
};

// Keep minutes, individual IDs and marker identities in the local journal.
// Only the four public world labels and server clock hours reach the wire.
inline int PublicWorld(std::uint32_t world) {
    return world == 100 || world == 101 || world == 200 ? static_cast<int>(world) : 0;
}

struct Hourly {
    // species, source, variant, egg, affix mask, map, clock hour, evidence, count
    using Row = std::array<int, 9>;
    using Watch = std::array<int, 3>;
    std::vector<Row> hours;
    std::vector<Watch> watch;
    bool operator==(const Hourly&) const = default;

    template<class Json> void Write(Json& doc) const {
        if (!hours.empty()) doc["hours"] = hours;
        if (!watch.empty()) doc["watch"] = watch;
    }
    bool Read(const nlohmann::json& doc, const Totals& totals) {
        if (doc.contains("hours")) doc.at("hours").get_to(hours);
        if (doc.contains("watch")) doc.at("watch").get_to(watch);
        if (hours.size() > MaxRows || watch.size() > 512) return false;
        std::map<Group, int> amounts;
        for (const auto& [id, src, type, egg, mask, world, hour, basis, count] : hours) {
            const Group key{id, src, type, {egg, mask}};
            const auto found = totals.find(key);
            if (found == totals.end() || !(EncounterSource(src) || (src == 5 && type) || src == 6) ||
                world != PublicWorld(world) || (src == 6 && world) || hour < 0 || hour >= 24 ||
                basis < 0 || basis > (src == 6 ? 2 : 1) || count <= 0 ||
                count > found->second.amount - amounts[key]) return false;
            amounts[key] += count;
        }
        std::array<int, 24> seconds{};
        for (const auto& [world, hour, duration] : watch) {
            if (world != PublicWorld(world) || hour < 0 || hour >= 24 ||
                duration <= 0 || duration > 3600 - seconds[hour]) return false;
            seconds[hour] += duration;
        }
        return true;
    }
};

using DrawRow = std::array<int, 9>; // type, pool, item kind, item, rarity, featured, gap, server hour, count
using DrawRows = std::vector<DrawRow>;
inline constexpr int MemoryType = 32765;
using Memories = std::map<std::array<int, 4>, int>; // box, soul, rarity, server hour

inline void AppendMemories(DrawRows& rows, const Memories& memories) {
    for (const auto& [key, count] : memories) {
        const auto [box, soul, rarity, hour] = key;
        rows.push_back({MemoryType, box, 9, soul, rarity, -1, 0, hour, count});
    }
}

inline bool ValidDraws(const DrawRows& rows) {
    if (rows.size() > MaxRows) return false;
    int remaining = 100000;
    for (const auto& [type, pool, kind, item, rank, featured, gap, hour, count] : rows) {
        if (type <= 0 || type > MemoryType ||
            (type == MemoryType && (pool < 1810001 || pool > 1810003 || kind != 9 || rank == 1 ||
                                     featured != -1 || gap)) ||
            pool <= 0 || (kind != 1 && kind != 9) || item <= 0 ||
            rank < 0 || rank > 4 || featured < -1 || featured > 1 || gap < 0 || gap > 10000 ||
            (rank != 4 && (featured != -1 || gap)) || hour < 0 || hour > 23 ||
            count <= 0 || count > remaining) return false;
        remaining -= count;
    }
    return true;
}

struct Report : Delivery {
    DrawRows draws;
    // A player can share draws after an unrelated Kibo report was accepted.
    // Only the new category can go on the wire for that day.
    bool drawsOnly{};
    Hourly timing;
    Totals totals;
    std::optional<std::array<int, 4>> field;
    std::vector<std::array<int, 4>> pairs;
    std::vector<std::array<int, 6>> focus;
    // Early settlement metadata stays on this device.
    std::string earlyOrigin;
    std::int64_t earlyAt{};
    unsigned earlyStatus{};
    bool earlyCleared{}, revisable{};
};

// The sole wire encoder deliberately cannot see an account, observation,
// journal, nickname, local path, GUID, or a previous server response.
inline std::string Payload(std::string_view region, std::string_view day, const Report& report,
                           const Delivery* delivery = nullptr, bool member = false, bool progress = false) {
    const auto& id = delivery ? *delivery : static_cast<const Delivery&>(report);
    if (!KnownClient(region) || !Date(day) || !ValidId(id.id) ||
        id.revision < 1 || !ValidTotals(report.totals) || !ValidDraws(report.draws) ||
        (report.drawsOnly && report.draws.empty())) return {};
    auto document = nlohmann::ordered_json::object();
    if (!member) document["v"] = 2;
    if (progress) document["mode"] = 1;
    document["day"] = day;
    if (!member) document["region"] = region;
    document["report"] = id.id;
    if (!id.series.empty()) document["series"] = id.series;
    document["revision"] = id.revision;
    document["rows"] = report.drawsOnly ? nlohmann::json::array() : Rows(report.totals);
    if (!report.draws.empty()) document["draws"] = report.draws;
    if (!report.drawsOnly && report.field) {
        document["field"] = *report.field;
        if (!report.pairs.empty()) document["pairs"] = report.pairs;
        if (!report.focus.empty()) document["focus"] = report.focus;
    }
    if (!report.drawsOnly) {
        report.timing.Write(document);
        WriteAcquisitionDetails(document, report.totals);
    }
    auto body = document.dump();
    // A very large journal can still deliver its original daily counts.
    if (body.size() > 256u * 1024u && document.erase("labor")) body = document.dump();
    if (body.size() > 256u * 1024u && !report.timing.hours.empty()) {
        document.erase("hours");
        document.erase("watch");
        body = document.dump();
    }
    if (body.size() > 256u * 1024u && document.erase("talents")) body = document.dump();
    return body.size() <= 256u * 1024u ? body : std::string{};
}

inline std::int64_t Now() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

// Kept in the local journal so a late catch can also undo its grade counter.
enum class KillKind : char { Legacy = '-', Normal = 'N', Elite = 'E', Boss = 'B', Unknown = 'C', Poll = 'P' };

struct Book {
    // Only current-day, post-baseline acquisitions, independent of the UI
    // filters. GUIDs stay in the local account document for deduplication.
    struct Acquisition {
        Group group;
        int grade{};
        std::optional<int> factor;
        Aptitudes aptitude;
        Place place{};
        std::vector<int> talents;
        LaborGrades labor;
    };
    struct Encounter {
        std::uint64_t world, uuid;
        int species, special;
        std::uint64_t spawn;
        int source;
        std::uint64_t actor{};
        int minute{-1};
        KillKind proof{KillKind::Legacy};
    };
    struct Moment { int world, minute, basis; };
    std::map<std::uint64_t, Moment> moments;
    std::map<std::pair<int, int>, int> watched;
    std::int64_t lastWall{};
    std::uint64_t lastTick{};
    int lastWorld{};
    bool timeChanged{};

    // Capture and acquisition packets may arrive in either order. The first
    // receipt fixes the time. Never move a catch to a later inventory poll.
    bool Stamp(std::uint64_t guid, int world, int minute, int basis) {
        if (!guid || minute < 0 || minute >= 1440 || basis < 0 || basis > 2) return false;
        const Moment mark{PublicWorld(world), minute, basis};
        auto [it, inserted] = moments.try_emplace(guid, mark);
        if (!inserted) {
            auto& old = it->second;
            if ((basis == 0 && old.basis != 0) || (basis == 2 && old.basis == 1)) old = mark;
            else if (!old.world && mark.world) old.world = mark.world;
            else return false;
        }
        timeChanged = true;
        return true;
    }

    // A comparison requires an uninterrupted, observed span. Retain only
    // per-map counters. In particular there is no sequence of defeat times.
    struct ScanSpan {
        int defeats{}, before{-1};
        bool opened{}, broken{}, refreshed{};
    };
    std::map<int,ScanSpan> spans;

    void CountForComparison(const Encounter& event) {
        const int map = PublicWorld(static_cast<std::uint32_t>(event.world));
        if (!map) return;
        auto& span = spans[map];
        if (event.source == 7) {
            ++span.defeats;
            if (!span.opened || !lastWall || lastWorld != map) span.broken = true;
        } else if (event.source == 9 && !span.refreshed) {
            span.refreshed = true;
            if (span.opened && !span.broken && lastWall && lastWorld == map && surveyedMaps.contains(map))
                span.before = span.defeats;
            else span.broken = true;
        }
    }

    // Only complete seconds bracketed by two successful scans of this map.
    // A scene change, pause, clock correction or reload breaks continuity.
    void Watch(std::uint64_t tick, std::int64_t wall, int world, bool observing) {
        if (observing && PublicWorld(world)) {
            auto& span = spans[world];
            if (!span.opened) {
                // A restored day already has evidence of an earlier span.
                span.broken |= surveyedMaps.contains(world) ||
                    std::ranges::any_of(watched,[world](const auto& r){return r.first.first==world;});
                span.opened = true;
            } else if (!lastWall || lastWorld != world || tick < lastTick || tick-lastTick > 10000 ||
                wall < lastWall || wall-lastWall > 10 ||
                std::abs((wall-lastWall)*1000-static_cast<std::int64_t>(tick-lastTick)) > 1000) {
                span.broken = true;
            }
        }
        if (observing && lastWall && lastWorld == world && tick >= lastTick &&
            tick - lastTick <= 10000 && wall > lastWall && wall - lastWall <= 10 &&
            std::abs((wall - lastWall) * 1000 - static_cast<std::int64_t>(tick - lastTick)) <= 1000) {
            for (auto t = lastWall; t < wall; ++t) {
                int hour = static_cast<int>((t / 3600) % 24);
                int used{};
                for (const auto& [key, seconds] : watched) if (key.second == hour) used += seconds;
                if (used < 3600) ++watched[{PublicWorld(world), hour}];
            }
        }
        lastWorld = world;
        lastWall = observing ? wall : 0;
        lastTick = tick;
    }

    Hourly Hours() const {
        Hourly result;
        std::map<Hourly::Row, int> grouped;
        for (auto n = ignoredWild; n < wild.size(); ++n) {
            const auto& e = wild[n];
            if (e.minute >= 0)
                ++grouped[{e.species, e.source, e.special, 0, -1,
                    PublicWorld(static_cast<std::uint32_t>(e.world)), e.minute / 60, 1, 0}];
        }
        for (const auto& [guid, moment] : moments) {
            const auto item = observations.find(guid);
            if (item == observations.end()) continue;
            const auto& g = item->second.group;
            if (g.source != 6 && !(g.source == 5 && g.special && item->second.place == Place::World)) continue;
            ++grouped[{g.species, g.source, g.special, g.egg.id, g.egg.mask,
                g.source == 6 ? 0 : moment.world, moment.minute / 60, moment.basis, 0}];
        }
        if (grouped.size() <= MaxRows) for (const auto& [key, n] : grouped) {
            result.hours.push_back(key);
            result.hours.back().back() = n;
        }
        for (const auto& [key, seconds] : watched)
            result.watch.push_back({key.first, key.second, seconds});
        return result;
    }

    void ClearTimes() {
        spans.clear();
        moments.clear();
        watched.clear();
        lastWall = 0;
        timeChanged = false;
    }

    bool initialScanDone{}; // Survey readiness only, not a spawn boundary.
    // Local to this account and game day. A map may arrive over many manual
    // sweeps. Stop adding to its baseline only on observed field activity.
    std::set<std::uint32_t> activeMaps;
    // Unlike activeMaps (legacy activity evidence), only a full scan of the
    // current map closes its initial group. No offline time enters the timer.
    std::set<std::uint32_t> surveyedMaps;
    std::uint32_t scanningMap{};
    std::uint64_t scanSince{}, lastMapPoll{};
    bool FinishMapPoll(std::uint32_t map, std::uint64_t tick, bool complete) {
        if (!map || map!=scanningMap || tick<lastMapPoll || tick-lastMapPoll>15000) {
            scanningMap=map;
            scanSince=tick;
        }
        lastMapPoll=tick;
        return map && complete && tick-scanSince>=300000 && surveyedMaps.insert(map).second;
    }
    bool legacyWaves{}, legacyDefeats{};
    std::set<std::uint64_t> captureTargets;
    int matchedCaptures{}; // Local provenance for the pre-1.3.1 journal.
    skd_wild::Survey survey;
    using EventId = std::tuple<std::uint64_t, std::uint64_t, std::uint64_t>;
    using Index = std::map<EventId, std::size_t>;
    std::map<std::uint64_t, Acquisition> observations;
    std::vector<Encounter> wild, defeats;
    // Pre-check journals mixed unloading with real deaths. Retain their
    // evidence locally until rollover, outside live indexes and wire rows.
    std::shared_ptr<const nlohmann::json> excluded;
    std::array<std::uint64_t, 2> excludedCounts{};
    // A clear keeps the identity prefix only through the next 04:00.
    std::size_t ignoredWild{}, ignoredDefeats{};
    // Only the live book touches its index. Worker copies the linear event
    // buffer and never traverses (or duplicates) the tree for serialization.
    std::shared_ptr<Index> wildIndex, defeatIndex;
    Totals totals;
    std::string origin, joined;
    std::map<std::string, Report> reports;
    std::string lastDay;
    std::int64_t lastAt{};
    std::int64_t limitedUntil{};
    unsigned lastStatus{};
    std::optional<nlohmann::json> unreadable;

    // Unconfirmed ordinary acquisitions stay in the private journal. A later
    // receipt can move their original measurements into the captured group.
    void Contribute(const Acquisition& item, int delta) {
        const auto& group = item.group;
        if (!group.Included() || (Caught(group.source) && item.place != Place::World)) return;
        auto& counts = totals[group];
        if (Measured(group.source)) {
            counts.Add(item.grade, delta, item.factor, item.aptitude);
            if (!item.talents.empty()) {
                counts.talentReads += delta;
                for (int id : item.talents)
                    if (!(counts.talents[id] += delta)) counts.talents.erase(id);
            }
            if (!item.labor.empty()) {
                counts.laborReads += delta;
                for (const auto& grade : item.labor)
                    if (!(counts.labor[grade] += delta)) counts.labor.erase(grade);
            }
        } else counts.amount += delta;
        if (!counts.amount) totals.erase(group);
    }

    bool Observe(std::uint64_t guid, int species, unsigned special,
                 AcquisitionSource source, std::string_view grade, bool isNew,
                 std::optional<int> factor = {}, Aptitudes aptitude = {}, Egg egg = {}, std::optional<Place> place = {},
                 std::vector<int> talentIds = {}, LaborGrades labor = {}) {
        auto talents = TalentSet(std::move(talentIds));
        labor = LaborSet(std::move(labor));
        if (!guid || special > 5 || species < 1) return false;
        if (!aptitude.Valid()) aptitude = {};
        if (!Flash(special) || (factor && *factor < 0)) factor.reset();
        if (source != AcquisitionSource::ConfirmedHatch || !egg.Valid()) egg = {};
        const Group incoming{species, static_cast<int>(source), static_cast<int>(special), egg};
        const auto letter = std::ranges::find(Letters, grade);
        const int rank = letter == Letters.end() ? 0 : static_cast<int>(letter - Letters.begin()) + 1;
        auto found = observations.find(guid);
        if (found == observations.end()) {
            if (!isNew) return false;
            auto pos = observations.emplace(guid, Acquisition{incoming, rank, factor, aptitude,
                place.value_or(Place::Unverified), std::move(talents), std::move(labor)}).first;
            Contribute(pos->second, 1);
        } else {
            // A later evolution, rename or release does not change the species
            // acquired. A late source does replace an earlier unknown.
            auto& old = found->second;
            const bool newGrade = rank && !old.grade && species == old.group.species;
            const bool newFactor = factor && !old.factor && old.group.special == incoming.special &&
                                   species == old.group.species;
            const bool newCrown = aptitude.crown && !old.aptitude.crown && species == old.group.species;
            const bool newAxes = aptitude.Complete() && !old.aptitude.Complete() && species == old.group.species;
            const bool newEgg = egg.id && (!old.group.egg.id ||
                (egg.id == old.group.egg.id && old.group.egg.mask < 0 && egg.mask >= 0));
            // An unknown late receipt must not erase the verified inventory
            // scene. Conversely, a repeated packet can fill a missing scene.
            if (place == Place::Unverified && old.place != Place::Unverified) place.reset();
            const bool newPlace = place && *place != old.place;
            const bool newTalents = !talents.empty() && old.talents.empty() && species == old.group.species;
            const bool newLabor = !labor.empty() && old.labor.empty() && species == old.group.species;
            if (old.group.source == incoming.source && !newTalents && !newLabor && !newPlace && !newEgg &&
                !newGrade && !newFactor && !newCrown && !newAxes) return false;
            Contribute(old, -1);
            old.group.source = incoming.source;
            if (place) old.place = *place;
            if (newEgg || source != AcquisitionSource::ConfirmedHatch) old.group.egg = egg;
            if (newGrade) old.grade = rank;
            if (newFactor) old.factor = factor;
            if (newTalents) old.talents = std::move(talents);
            if (newLabor) old.labor = std::move(labor);
            if (newCrown) old.aptitude.crown = aptitude.crown;
            if (newAxes) old.aptitude.levels = aptitude.levels;
            Contribute(old, 1);
        }
        return true;
    }

    bool Encountered(std::uint64_t world, std::uint64_t uuid, int species, unsigned special,
                     bool defeated = false, std::uint64_t spawn = 0, int source = 0) {
        if (!source) source = defeated ? 7 : 3;
        if (!world || !uuid || species < 0 || (!special && !defeated) || special > 5 ||
            (defeated ? !DefeatSource(source) : !EncounterSource(source))) return false;
        const bool mapped = skd_wild::IsMapPoint(world, uuid, special);
        if (!species && (!mapped || defeated || !spawn || static_cast<std::uint32_t>(uuid))) return false;
        auto& index = defeated ? defeatIndex : wildIndex;
        if (!index) index = std::make_shared<Index>();
        auto& list = defeated ? defeats : wild;
        const auto ignored = defeated ? ignoredDefeats : ignoredWild;
        const auto update = [&](Encounter& event, int id) {
            // Enrich an unidentified marker, preserving its original round.
            if (event.species || !id) return false;
            if (static_cast<std::size_t>(&event - list.data()) < ignored) {
                event.species = id;
                return true;
            }
            const auto old = totals.find({event.species, event.source, event.special});
            if (--old->second.amount == 0) totals.erase(old);
            event.species = id;
            ++totals[{id, event.source, event.special}].amount;
            return true;
        };
        if (mapped && !defeated && spawn) {
            const auto point = skd_wild::MapObject(uuid);
            const auto pending = index->lower_bound({world, point, spawn});
            if (!species) {
                // The name may disappear from later marker updates. Do not
                // turn an identified observation back into a second count.
                for (auto it = pending; it != index->end(); ++it) {
                    const auto& [area, target, serial] = it->first;
                    if (area != world || skd_wild::MapObject(target) != point) break;
                    if (serial == spawn) return false;
                }
            } else if (pending != index->end() && pending->first == EventId{world, point, spawn}) {
                // A newly loaded group or actor identifies this exact marker.
                auto slot = index->extract(pending);
                auto& event = list[slot.mapped()];
                event.uuid = uuid;
                std::get<1>(slot.key()) = uuid;
                index->insert(std::move(slot));
                return update(event, species);
            }
        }
        const auto first = index->lower_bound({world, uuid, 0});
        if (first != index->end() && std::get<0>(first->first) == world && std::get<1>(first->first) == uuid) {
            // A map mark without a verified spawn is not a new generation.
            // If the first sighting lacked it, attach the first known spawn
            // to that sighting instead of counting a second individual.
            if (!spawn) return !std::get<2>(first->first) && update(list[first->second], species);
            if (!std::get<2>(first->first)) {
                auto slot = index->extract(first);
                list[slot.mapped()].spawn = spawn;
                update(list[slot.mapped()], species);
                std::get<2>(slot.key()) = spawn;
                index->insert(std::move(slot));
                return true;
            }
        }
        const auto [position, added] = index->emplace(EventId{world, uuid, spawn}, list.size());
        if (!added) return update(list[position->second], species);
        list.push_back({world, uuid, species, static_cast<int>(special), spawn, source});
        if (list.size() > ignored) {
            ++totals[{species, source, static_cast<int>(special)}].amount;
            CountForComparison(list.back());
        }
        return true;
    }

    void RemoveDefeat(std::size_t i) {
        const auto& row = defeats[i];
        auto count = totals.find({row.species, 7, row.special});
        if (--count->second.amount == 0) totals.erase(count);
        survey.UndoDefeat(row.species);
        if (auto it = spans.find(PublicWorld(static_cast<std::uint32_t>(row.world))); it != spans.end()) {
            auto& span = it->second;
            if (span.defeats) --span.defeats;
            // A late capture can invalidate either side of first refresh.
            // Do not infer on which side the rescinded hit occurred.
            if (span.refreshed) span.before = -1;
        }
        defeatIndex->erase({row.world, row.uuid, row.spawn});
        if (i + 1 < defeats.size()) {
            auto& moved = defeats[i] = defeats.back();
            (*defeatIndex)[{moved.world, moved.uuid, moved.spawn}] = i;
        }
        defeats.pop_back();
    }

    bool CapturedTarget(std::uint64_t target, KillKind* removed = nullptr) {
        if (!target || !captureTargets.insert(target).second) return false;
        for (auto i = defeats.size(); i > ignoredDefeats; --i) {
            const auto& row = defeats[i - 1];
            if ((row.actor ? row.actor : row.uuid) == target) {
                if (removed) *removed = row.proof;
                RemoveDefeat(i - 1);
                break;
            }
        }
        return true;
    }

    // Pre-target journals: only reconcile a complete one-to-one set of
    // confirmed world catches and unique first-wave map points, before
    // any renewal or completed observation pair. Never infer ordinary IDs.
    bool ReconcileDefeats(const std::string& day) {
        if (!legacyDefeats || unreadable || Early(day)) return false;
        legacyDefeats = false;
        const auto report = reports.find(day);
        if (ignoredWild || ignoredDefeats || wild.empty() || !survey.Pairs().empty() ||
            (report != reports.end() && (report->second.sent || report->second.conflict ||
                                        report->second.rejected))) return false;
        std::map<std::pair<int,int>, EventId> points;
        for (const auto& w : wild) {
            if (w.source != 8 || w.spawn != 1 || !w.species || !skd_wild::IsMapPoint(w.world,w.uuid,w.special) ||
                !points.emplace(std::pair{w.species,w.special},EventId{w.world,w.uuid,w.spawn}).second) return false;
        }
        auto unmatched = points;
        for (const auto& [_, a] : observations) {
            if (a.group.special && a.group.source == 5 && a.place == Place::World &&
                !unmatched.erase({a.group.species,a.group.special})) return false;
        }
        if (!unmatched.empty()) return false;
        for (auto i = defeats.size(); i; --i) {
            const auto& e = defeats[i - 1];
            if (!e.special || e.actor) continue;
            const auto it = points.find({e.species,e.special});
            if (it != points.end() && it->second == EventId{e.world,e.uuid,e.spawn}) RemoveDefeat(i - 1);
        }
        return true;
    }

    // Old SCCatchPet receipts retained the species and variant, but not
    // the scene. Require a complete one-to-one match to one overworld map,
    // never just a name, a single candidate among many, or an inventory delta.
    void MatchLegacyCaptures() {
        if (ignoredWild || !defeats.empty() || wild.empty()) return;
        const auto map = static_cast<std::uint32_t>(wild.front().world);
        std::set<std::pair<int, int>> remaining;
        std::set<std::uint64_t> points;
        for (const auto& event : wild) {
            if (static_cast<std::uint32_t>(event.world) != map || event.source != 8 || event.spawn != 1 ||
                !event.species || !skd_wild::IsMapPoint(event.world, event.uuid, event.special) ||
                !points.insert(skd_wild::MapObject(event.uuid)).second ||
                !remaining.emplace(event.species, event.special).second) return;
        }
        std::vector<Acquisition*> matches;
        for (auto& [guid, item] : observations) {
            const auto& group = item.group;
            if (!group.special || !Caught(group.source)) continue;
            if (group.source != static_cast<int>(AcquisitionSource::ConfirmedCapture) ||
                item.place == Place::Instance || !remaining.erase({group.species, group.special})) return;
            if (item.place == Place::Unverified) matches.push_back(&item);
        }
        if (!remaining.empty()) return;
        activeMaps.insert(map);
        for (auto* item : matches) {
            item->place = Place::World;
            Contribute(*item, 1);
            ++matchedCaptures;
        }
    }

    // v1.3.0 closed every map after one poll, even an empty one. Reconcile
    // only the current open day. Old captures have no map key, so do not
    // assign one by species or by the map open when the plugin reloads.
    bool ReconcileWaves(const std::string& today) {
        if (!legacyWaves || unreadable || Early(today)) return false;
        legacyWaves = false;
        const auto report = reports.find(today);
        if (report != reports.end() && (report->second.sent || report->second.rejected ||
                                        report->second.conflict)) return false;
        for (const auto& defeat : defeats) activeMaps.insert(static_cast<std::uint32_t>(defeat.world));
        for (const auto& event : wild)
            if (event.spawn > 1 || event.source == 9)
                activeMaps.insert(static_cast<std::uint32_t>(event.world));
        for (std::size_t i = ignoredWild; i < wild.size(); ++i) {
            auto& event = wild[i];
            if (event.source != 3 || event.spawn != 1 || activeMaps.contains(static_cast<std::uint32_t>(event.world)) ||
                !skd_wild::IsMapPoint(event.world, event.uuid, event.special)) continue;
            auto prev = totals.find({event.species, event.source, event.special});
            if (--prev->second.amount == 0) totals.erase(prev);
            event.source = 8;
            ++totals[{event.species, event.source, event.special}].amount;
        }
        for (auto& [_, item] : observations) {
            if (item.group.source != static_cast<int>(AcquisitionSource::Capture)) continue;
            Contribute(item, -1);
            item.group.source = static_cast<int>(AcquisitionSource::Unknown);
            Contribute(item, 1);
        }
        MatchLegacyCaptures();
        return true;
    }

    void Roll(const std::string& today, std::string_view closing = {}, std::int64_t now = Now(), bool online = false) {
        observations.clear();
        ClearTimes();
        initialScanDone = false;
        activeMaps.clear();
        surveyedMaps.clear();
        scanningMap=0;
        scanSince=lastMapPoll=0;
        matchedCaptures = 0;
        legacyWaves = false;
        survey = {};
        ignoredWild = ignoredDefeats = 0;
        wild.clear();
        wildIndex.reset();
        defeats.clear();
        excluded.reset();
        excludedCounts = {};
        captureTargets.clear();
        legacyDefeats = false;
        defeatIndex.reset();
        totals.clear();
        // Schedule once, when this character's journal closes. Persist the
        // resulting deadline so relaunching cannot keep postponing delivery.
        auto it = reports.find(std::string(closing));
        if (it == reports.end() || !EligibleDay(closing, today)) return;
        auto& output = it->second;
        if (output.sent || output.conflict || output.failures || output.rejected) return;
        const auto start = std::chrono::duration_cast<std::chrono::seconds>(
            Date(today)->time_since_epoch()).count() + (4 - output.zone) * 3600LL;
        // Keep a bounded jitter to avoid a single rollover burst, but
        // let an online player finish before leaving after the reset.
        const auto slot=start+2+output.Spread(45);
        output.next=online && slot>now ? slot : now+output.Spread(12);
        output.durable = false;
    }

    // Pausing delivery never clears the local journal or its receipts.
    void Leave(const std::string&) {
        if constexpr (Configured) origin = Origin;
        joined.clear();
    }

    void Join(const std::string& today) {
        if (origin != Origin) {
            lastDay.clear();
            lastAt = lastStatus = 0;
            limitedUntil = 0;
            origin = Origin;
        }
        joined = today;
    }

    const Report* Early(const std::string& date) const {
        const auto it = reports.find(date);
        return it != reports.end() && !it->second.earlyOrigin.empty() ? &it->second : nullptr;
    }

    bool Cleared(const std::string& date) const {
        const auto* report = Early(date);
        return report && report->earlyCleared;
    }

    bool HasNewActivity(const Report& report) const {
        return report.revisable && !report.earlyCleared && report.earlyOrigin == Origin &&
               (report.totals != totals || report.timing.hours != Hours().hours ||
                report.pairs != survey.Pairs() || report.focus != survey.Focus());
    }

    bool Refresh(const std::string& today, std::int64_t now, int zone = 99, bool closing = false) {
        if (unreadable) return false;
        auto [pos, fresh] = reports.try_emplace(today);
        auto& report = pos->second;
        const auto stats = survey.Stats();
        const auto pairs = survey.Pairs();
        const auto focus = survey.Focus();
        // Keep the last manual snapshot immutable during play. Only a new
        // manual request or day rollover may replace it with a newer revision.
        if (!fresh && !report.earlyOrigin.empty()) {
            if (!closing || !HasNewActivity(report) || report.revision == MaxRevision || report.conflict) return false;
            report.earlyOrigin.clear();
            report.earlyAt = report.earlyStatus = 0;
            report.sent = report.rejected = report.revisable = false;
        }
        if (!fresh && (report.sent || report.rejected ||
            (!timeChanged && report.field == stats && report.pairs == pairs && report.focus == focus &&
             report.totals == totals && (!closing || report.timing == Hours())))) return false;
        if (!fresh) {
            if (report.revision == MaxRevision) return false;
            ++report.revision;
        } else {
            report.zone = zone;
            report.next = now + 90;
        }
        report.timing = Hours();
        timeChanged = false;
        report.totals = totals;
        report.field = stats;
        report.pairs = pairs;
        report.focus = focus;
        report.durable = report.sent = report.conflict = report.tooLarge = false;
        return true;
    }

    void Finish(const std::string& day, int revision, unsigned status, std::int64_t now,
                unsigned retryAfter = 0) {
        auto found = reports.find(day);
        if (found == reports.end()) return;
        Finish(day, found->second, revision, status, now, retryAfter);
    }

    void Finish(const std::string& day, Delivery& report, int revision, unsigned status,
                std::int64_t now, unsigned retryAfter) {
        lastDay = day;
        lastAt = now;
        lastStatus = status;
        // Content may have changed while the server was replying. Never
        // acknowledge a newer snapshot with an older response.
        const bool current = revision == report.revision;
        report.sent = current && status == 204;
        report.conflict = current && status == 409;
        report.tooLarge = current && status == 413;
        report.rejected = current && status == 422;
        if (status == 204) {
            report.failures = 0;
            report.next = now;
        } else {
            const auto backoff = 60u << (std::min)(report.failures, 6u);
            report.next = now + backoff + report.Spread(backoff / 2);
            if (status == 429) {
                limitedUntil = now + (std::max)(backoff, (std::min)(retryAfter, 86400u))
                    + 1 + report.Spread(300);
                report.next = limitedUntil;
            }
            if (report.failures < 6) ++report.failures;
        }
    }
};

inline nlohmann::json LocalState(const Book& book) {
    if (book.unreadable) return *book.unreadable;
    auto observations = nlohmann::json::array();
    for (const auto& [guid, item] : book.observations) {
        observations.push_back({guid, item.group.species, item.group.source, item.group.special, item.grade});
        if (item.factor || !item.aptitude.Empty() || item.group.egg.id)
            observations.back().push_back(item.factor.value_or(-1));
        if (!item.aptitude.Empty() || item.group.egg.id)
            observations.back().push_back({item.aptitude.crown, item.aptitude.levels});
        if (item.group.egg.id) observations.back().push_back({item.group.egg.id, item.group.egg.mask});
        if (item.place != Place::Unverified) {
            while (observations.back().size() < 8) observations.back().push_back(nullptr);
            observations.back().push_back(static_cast<int>(item.place));
        }
    }
    const auto events = [](const auto& list) {
        auto rows = nlohmann::json::array();
        rows.get_ref<nlohmann::json::array_t&>().reserve(list.size());
        for (const auto& seen : list) {
            // Construct all six columns together to avoid growing each row.
            rows.push_back({seen.world, seen.uuid, seen.species, seen.special, seen.spawn, seen.source});
            if (seen.actor) rows.back().push_back(seen.actor);
        }
        return rows;
    };
    auto reports = nlohmann::json::object();
    for (const auto& [date, r] : book.reports) {
        reports[date] = {{"id", r.id}, {"revision", r.revision}, {"rows", Rows(r.totals)},
                         {"sent", r.sent}, {"conflict", r.conflict}, {"next", r.next},
                         {"failures", r.failures}, {"tooLarge", r.tooLarge},
                         {"rejected", r.rejected}, {"zone", r.zone}};
        if (!r.series.empty()) reports[date]["series"] = r.series;
        r.timing.Write(reports[date]);
        WriteAcquisitionDetails(reports[date], r.totals);
        if (!r.draws.empty()) reports[date]["draws"] = r.draws;
        if (r.drawsOnly) reports[date]["drawsOnly"] = true;
        if (r.field) reports[date]["field"] = *r.field;
        if (!r.pairs.empty()) reports[date]["pairs"] = r.pairs;
        if (!r.focus.empty()) reports[date]["focus"] = r.focus;
        if (!r.earlyOrigin.empty()) {
            reports[date]["early"] = {{"site", r.earlyOrigin}, {"time", r.earlyAt},
                {"status", r.earlyStatus}, {"cleared", r.earlyCleared}, {"revisable", r.revisable}};
        }
    }
    nlohmann::json state = {{"version", 2}, {"observations", std::move(observations)}, {"wild", events(book.wild)},
            {"ignoredWild", book.ignoredWild}, {"ignoredDefeats", book.ignoredDefeats},
            {"defeats", events(book.defeats)}, {"initialScanDone", book.initialScanDone}, {"survey", book.survey.Save()}, {"origin", book.origin},
            {"joined", book.joined}, {"reports", std::move(reports)}, {"lastAt", book.lastAt},
            {"lastDay", book.lastDay}, {"lastStatus", book.lastStatus}, {"limitedUntil", book.limitedUntil}};
    for (const auto& [guid, item] : book.observations) {
        if (!item.talents.empty()) state["observedTalents"].push_back({guid, item.talents});
        if (!item.labor.empty()) state["observedLabor"].push_back({guid, item.labor});
    }
    std::string checks;
    checks.reserve(book.defeats.size());
    for (const auto& e : book.defeats) checks.push_back(static_cast<char>(e.proof));
    state["defeatChecks"] = std::move(checks);
    if (book.excluded) state["excluded"] = *book.excluded;
    if (!book.legacyDefeats) state["captureTargets"] = book.captureTargets;
    state["surveyedMaps"]=book.surveyedMaps;
    if (!book.legacyWaves) state["activeMaps"] = book.activeMaps;
    if (!book.moments.empty()) {
        for (const auto& [id, m] : book.moments)
            state["moments"].push_back({id, m.world, m.minute, m.basis});
    }
    for (auto i = book.ignoredWild; i < book.wild.size(); ++i)
        if (book.wild[i].minute >= 0) state["seenAt"].push_back({i, book.wild[i].minute});
    for (const auto& [key, seconds] : book.watched)
        state["watched"].push_back({key.first, key.second, seconds});
    if (book.matchedCaptures) state["matchedCaptures"] = book.matchedCaptures;
    return state;
}

inline Book Restore(const nlohmann::json& doc, const std::string& activeDay = {}) {
    try {
        const auto require = [](bool valid) {
            if (!valid) throw std::runtime_error("Invalid local daily sharing data");
        };
        const auto number = [&](const nlohmann::json& value) {
            require(value.is_number_integer() && value >= 0 && value <= MaxRevision);
            return value.get<int>();
        };
        const auto egg = [&](const nlohmann::json& row) {
            if (row.size() < 8) return Egg{};
            require(row[7].is_array() && row[7].size() == 2 && row[7][1].is_number_integer());
            const Egg result{number(row[7][0]), row[7][1] == -1 ? -1 : number(row[7][1])};
            require(result.Valid());
            return result;
        };
        Book book;
        require(doc.at("version") == 2);
        book.initialScanDone = doc.value("initialScanDone", false);
        book.legacyDefeats = !doc.contains("captureTargets");
        if (!book.legacyDefeats) doc.at("captureTargets").get_to(book.captureTargets);
        book.legacyWaves = !doc.contains("activeMaps");
        if (doc.contains("surveyedMaps")) {
            const auto& maps=doc.at("surveyedMaps");
            require(maps.is_array());
            for (const auto& map:maps) {
                require(map.is_number_unsigned() && map>0 && map<=UINT32_MAX);
                book.surveyedMaps.insert(map.get<std::uint32_t>());
            }
        }
        if (doc.contains("matchedCaptures")) book.matchedCaptures = number(doc.at("matchedCaptures"));
        if (!book.legacyWaves) {
            const auto& maps = doc.at("activeMaps");
            require(maps.is_array());
            for (const auto& map : maps) {
                require(map.is_number_unsigned() && map > 0 && map <= UINT32_MAX);
                book.activeMaps.insert(map.get<std::uint32_t>());
            }
        }
        if (doc.contains("survey")) require(book.survey.Load(doc.at("survey")));
        book.origin = StoredOrigin(doc.at("origin").get_ref<const std::string&>());
        doc.at("joined").get_to(book.joined);
        doc.at("lastDay").get_to(book.lastDay);
        doc.at("lastAt").get_to(book.lastAt);
        doc.at("lastStatus").get_to(book.lastStatus);
        book.limitedUntil = doc.value("limitedUntil", std::int64_t{});
        require(book.joined.empty() || Date(book.joined).has_value());
        require(book.lastDay.empty() || Date(book.lastDay).has_value());
        require(doc.at("observations").is_array() && doc.at("reports").is_object());
        std::map<std::uint64_t, std::vector<int>> talents;
        if (doc.contains("observedTalents")) {
            const auto& entries = doc.at("observedTalents");
            require(entries.is_array() && entries.size() <= doc.at("observations").size());
            for (const auto& row : entries) {
                require(row.is_array() && row.size() == 2 && row[0].is_number_unsigned() &&
                        row[1].is_array() && row[1].size() <= 16 && !row[1].empty());
                std::vector<int> ids;
                for (const auto& id : row[1]) ids.push_back(number(id));
                require(ids == TalentSet(ids) && talents.emplace(row[0].get<std::uint64_t>(), std::move(ids)).second);
            }
        }
        for (const auto& row : doc.at("observations")) {
            require(row.is_array() && row.size() >= 5 && row.size() <= 9 && row[0].is_number_unsigned());
            const auto guid = row[0].get<std::uint64_t>();
            const Group group{number(row[1]), number(row[2]), number(row[3]), row.size() == 9 && row[7].is_null() ? Egg{} : egg(row)};
            const int grade = number(row[4]);
            require(guid && group.Valid() && !EncounterSource(group.source) && !DefeatSource(group.source) && grade <= 9);
            std::optional<int> factor;
            if (row.size() >= 6 && !row[5].is_null() && row[5] != -1) {
                factor = number(row[5]);
                require(Flash(group.special));
            }
            Aptitudes aptitude;
            if (row.size() >= 7 && !row[6].is_null()) {
                const auto& detail = row[6];
                require(detail.is_array() && detail.size() == 2 && detail[1].is_array() && detail[1].size() == 6);
                aptitude.crown = number(detail[0]);
                for (std::size_t i{}; i < 6; ++i) aptitude.levels[i] = number(detail[1][i]);
                require(aptitude.Valid());
            }
            const int place = row.size() == 9 ? number(row[8]) : 0;
            require(place <= 2);
            const auto [pos, fresh] = book.observations.emplace(guid,
                Book::Acquisition{group, grade, factor, aptitude, static_cast<Place>(place)});
            require(fresh);
            if (auto ids = talents.extract(guid)) pos->second.talents = std::move(ids.mapped());
            book.Contribute(pos->second, 1);
        }
        require(talents.empty());
        if (doc.contains("observedLabor")) {
            const auto& entries = doc.at("observedLabor");
            require(entries.is_array() && entries.size() <= book.observations.size());
            for (const auto& row : entries) {
                require(row.is_array() && row.size() == 2 && row[0].is_number_unsigned() &&
                        row[1].is_array() && !row[1].empty() && row[1].size() <= LaborJobs.size());
                auto& item = book.observations.at(row[0].get<std::uint64_t>());
                require(item.labor.empty());
                LaborGrades grades;
                for (const auto& pair : row[1]) {
                    require(pair.is_array() && pair.size() == 2);
                    grades.emplace_back(number(pair[0]), number(pair[1]));
                }
                require(grades == LaborSet(grades));
                book.Contribute(item, -1);
                item.labor = std::move(grades);
                book.Contribute(item, 1);
            }
        }
        book.ignoredWild = doc.value("ignoredWild", std::size_t{});
        book.ignoredDefeats = doc.value("ignoredDefeats", std::size_t{});
        for (const bool defeated : {false, true}) {
            const auto& events = doc.at(defeated ? "defeats" : "wild");
            require(events.is_array() && (defeated ? book.ignoredDefeats : book.ignoredWild) <= events.size());
            (defeated ? book.defeats : book.wild).reserve(events.size());
            for (const auto& row : events) {
                require(row.is_array() && (row.size() >= 4 && row.size() <= (defeated ? 7 : 6)) &&
                    row[0].is_number_unsigned() && row[1].is_number_unsigned());
                if (row.size() >= 5) require(row[4].is_number_unsigned());
                require(book.Encountered(row[0].get<std::uint64_t>(), row[1].get<std::uint64_t>(),
                                        number(row[2]), number(row[3]), defeated,
                                        row.size() >= 5 ? row[4].get<std::uint64_t>() : 0,
                                        row.size() >= 6 ? number(row[5]) : 0));
                if (row.size() == 7) book.defeats.back().actor = row[6].get<std::uint64_t>();
            }
        }
        if (doc.contains("defeatChecks")) {
            const auto& checks = doc.at("defeatChecks").get_ref<const std::string&>();
            require(checks.size() == book.defeats.size() && checks.find_first_not_of("NEBCP-") == std::string::npos);
            for (std::size_t i{}; i < checks.size(); ++i) book.defeats[i].proof = static_cast<KillKind>(checks[i]);
        }
        if (doc.contains("moments")) for (const auto& row : doc.at("moments")) {
            require(row.size() == 4 && row.at(0).is_number_unsigned());
            require(book.Stamp(row.at(0).get<std::uint64_t>(), number(row.at(1)), number(row.at(2)), number(row.at(3))));
        }
        book.timeChanged = false;
        if (doc.contains("seenAt")) for (const auto& row : doc.at("seenAt")) {
            require(row.size() == 2 && number(row.at(1)) < 1440);
            book.wild.at(number(row.at(0))).minute = number(row.at(1));
        }
        std::array<int, 24> elapsed{};
        if (doc.contains("watched")) for (const auto& row : doc.at("watched")) {
            const int map = number(row.at(0)), hour = number(row.at(1)), duration = number(row.at(2));
            require(map == PublicWorld(map) && hour < 24 && duration > 0 && duration <= 3600 - elapsed.at(hour));
            elapsed.at(hour) += duration;
            require(book.watched.emplace(std::pair{map, hour}, duration).second);
        }
        for (const auto& [date, entry] : doc.at("reports").items()) {
            require(Date(date).has_value() && entry.at("rows").is_array());
            auto& report = book.reports[date];
            entry.at("id").get_to(report.id);
            report.series = entry.value("series", "");
            require(report.series.empty() || ValidId(report.series));
            report.revision = number(entry.at("revision"));
            require((report.id.empty() || ValidId(report.id)) && report.revision > 0);
            entry.at("sent").get_to(report.sent);
            entry.at("conflict").get_to(report.conflict);
            report.tooLarge = entry.value("tooLarge", false);
            if (entry.contains("field")) report.field = entry.at("field").get<std::array<int, 4>>();
            if (entry.contains("pairs")) entry.at("pairs").get_to(report.pairs);
            if (entry.contains("focus")) entry.at("focus").get_to(report.focus);
            report.rejected = entry.value("rejected", false);
            if (entry.contains("early")) {
                const auto& early = entry.at("early");
                report.earlyOrigin = StoredOrigin(early.at("site").get_ref<const std::string&>());
                early.at("time").get_to(report.earlyAt);
                early.at("status").get_to(report.earlyStatus);
                early.at("cleared").get_to(report.earlyCleared);
                report.revisable = early.value("revisable", false);
                require(!report.earlyOrigin.empty() && !report.id.empty());
            }
            report.zone = entry.value("zone", 99);
            require(report.zone == 99 || (report.zone >= -12 && report.zone <= 14));
            entry.at("next").get_to(report.next);
            entry.at("failures").get_to(report.failures);
            require(report.failures <= 6);
            for (const auto& row : entry.at("rows")) {
                require(row.is_array() && row.size() >= 4 && row.size() <= 8);
                const Group group{number(row[0]), number(row[1]), number(row[2]), egg(row)};
                Counts count{number(row[3])};
                if (row.size() >= 5) {
                    require(Measured(group.source) && row[4].is_array() &&
                        (row[4].size() == 9 || (row.size() >= 6 && row[4].empty())));
                    for (std::size_t i{}; i < row[4].size(); ++i) count.grades[i] = number(row[4][i]);
                }
                if (row.size() >= 6 && !(row.size() >= 7 && row[5].is_array() && row[5].empty())) {
                    const auto& detail = row[5];
                    require(Flash(group.special) && detail.is_array() && detail.size() == 3 && detail[2].is_array());
                    count.classified = number(detail[0]);
                    count.colored = number(detail[1]);
                    for (const auto& pair : detail[2]) {
                        require(pair.is_array() && pair.size() == 2);
                        require(count.factors.emplace(number(pair[0]), number(pair[1])).second);
                    }
                }
                if (row.size() >= 7 && !(row.size() == 8 && row[6].is_array() && row[6].empty())) {
                    const auto& detail = row[6];
                    require(detail.is_array() && detail.size() == 7);
                    const auto bins = [&](const auto& values, auto& dest) {
                        require(values.is_array() && (values.empty() || values.size() == dest.size()));
                        for (std::size_t i{}; i < values.size(); ++i) dest[i] = number(values[i]);
                    };
                    bins(detail[0], count.crowns);
                    for (std::size_t i{}; i < count.axes.size(); ++i) bins(detail[i + 1], count.axes[i]);
                }
                require(group.Valid() && group.Included() && count.amount > 0 && report.totals.emplace(group, count).second);
            }
            for (const bool labor : {false, true}) {
                const auto* field = labor ? "labor" : "talents";
                if (!entry.contains(field)) continue;
                const auto& entries = entry.at(field);
                require(entries.is_array() && !entries.empty() && entries.size() <= report.totals.size());
                for (const auto& row : entries) {
                    require(row.is_array() && row.size() == 7 && row[4].is_number_integer() && row[6].is_array());
                    const Group g{number(row[0]), number(row[1]), number(row[2]),
                                  {number(row[3]), row[4] == -1 ? -1 : number(row[4])}};
                    auto& c = report.totals.at(g);
                    auto& reads = labor ? c.laborReads : c.talentReads;
                    require(!reads && number(row[5]) > 0);
                    reads = number(row[5]);
                    for (const auto& bin : row[6]) {
                        require(bin.is_array() && bin.size() == (labor ? 3u : 2u));
                        if (labor) require(c.labor.emplace(LaborGrade{number(bin[0]), number(bin[1])}, number(bin[2])).second);
                        else require(c.talents.emplace(number(bin[0]), number(bin[1])).second);
                    }
                }
                require(ValidTotals(report.totals));
            }
            require(report.timing.Read(entry, report.totals));
            if (entry.contains("draws")) {
                require(entry.at("draws").is_array() && entry.at("draws").size() <= MaxRows);
                for (const auto& row : entry.at("draws")) require(row.is_array() && row.size() == 9);
                entry.at("draws").get_to(report.draws);
                require(ValidDraws(report.draws));
            }
            report.drawsOnly = entry.value("drawsOnly", false);
            require(!report.drawsOnly || !report.draws.empty());
            report.durable = !report.id.empty();
        }
        if (doc.contains("excluded")) {
            book.excluded = std::make_shared<const nlohmann::json>(doc.at("excluded"));
        } else if (!activeDay.empty() && !doc.contains("defeatChecks") && !book.legacyDefeats &&
                   book.defeats.size() > book.ignoredDefeats) {
            // Only the still-open journal can be rebuilt. Never rewrite a
            // receipt or treat the deliberately cleared prefix as evidence.
            const auto found = book.reports.find(activeDay);
            if (found == book.reports.end() || (!found->second.sent && !found->second.conflict)) {
                const auto& rows = doc.at("defeats");
                auto keep = std::make_shared<nlohmann::json>();
                (*keep)["defeats"] = nlohmann::json(rows.begin() + book.ignoredDefeats, rows.end());
                if (doc.contains("survey")) (*keep)["survey"] = doc.at("survey");
                book.excluded = std::move(keep);
                for (std::size_t i = book.ignoredDefeats; i < book.defeats.size(); ++i) {
                    const auto& e = book.defeats[i];
                    book.defeatIndex->erase({e.world, e.uuid, e.spawn});
                }
                book.defeats.resize(book.ignoredDefeats);
                std::erase_if(book.totals, [](const auto& item) { return DefeatSource(item.first.source); });
                // Pairs and focus cannot be corrected by subtracting a total.
                book.survey = {};
                if (found != book.reports.end()) {
                    auto& pending = found->second;
                    require(pending.revision < MaxRevision);
                    ++pending.revision;
                    pending.totals = book.totals;
                    pending.field.reset();
                    pending.pairs.clear();
                    pending.focus.clear();
                    pending.durable = false;
                }
            }
        }
        if (book.excluded) {
            const auto& rows = book.excluded->at("defeats");
            require(rows.is_array());
            for (const auto& e : rows) {
                require(e.is_array() && e.size() >= 4 && number(e[3]) <= 5);
                ++book.excludedCounts[e[3] != 0];
            }
        }
        return book;
    } catch (...) {
        // Preserve an unfamiliar or damaged outbox without disabling the
        // original local journal or inventing new ids for reports already sent.
        Book blocked;
        blocked.unreadable = doc;
        return blocked;
    }
}

} // namespace skd_share
