#pragma once

// Render-owned selection and cached roll-up of immutable game-day summaries.
// Reading a month never prompts the Worker to open 30 individual detail files.
struct HistoryView {
    using Bins = std::array<std::uint64_t, 6>;
    enum class Receipt { Local, Pending, Sent, Blocked, Unreadable, Today };
    struct Daily {
        std::string day;
        Receipt status{Receipt::Local};
        std::shared_ptr<const skd_share::DaySummary> closed;
    };
    struct Volume {
        Bins seen{}, caught{}, hatched{}, defeats{};
        std::array<std::uint64_t, 3> rounds{};
        std::uint64_t caughtExact{}, hatchedExact{}, matched{}, other{};
        void Add(const skd_share::Group& key, int amount) {
            const auto n = static_cast<std::uint64_t>(amount);
            if (skd_share::EncounterSource(key.source)) {
                seen[key.special] += n;
                rounds[key.source == 8 ? 0 : key.source == 9 ? 1 : 2] += n;
            } else if (skd_share::DefeatSource(key.source)) defeats[key.special] += n;
            else if (skd_share::Caught(key.source)) {
                caught[key.special] += n;
                if (key.source == 5) caughtExact += n;
            } else if (skd_share::Hatched(key.source)) {
                hatched[key.special] += n;
                if (key.source == 6) hatchedExact += n;
                if (key.egg.id) matched += n;
            } else other += n;
        }
        static std::uint64_t Special(const Bins& bins) {
            std::uint64_t n{};
            for (std::size_t i = 1; i < bins.size(); ++i) n += bins[i];
            return n;
        }
        static std::uint64_t All(const Bins& bins) { return bins[0] + Special(bins); }
    };
    // Selection only contains real dates in this character's archive. A
    // range can span missing days, a leap day or a year boundary.
    struct Removal {
        int mode{};
        std::size_t page{};
        std::string first, last;
        std::set<std::string> dates;
        bool open{}, confirming{}, stale{}, submitted{};
        void Pick(const std::string& key, const std::vector<Daily>& entries) {
            confirming = stale = false;
            if (!mode) {
                if (!dates.erase(key)) dates.insert(key);
                return;
            }
            if (mode == 1) {
                if (first.empty() || !last.empty()) {
                    first = key;
                    last.clear();
                } else {
                    last = key;
                    if (first > last) first.swap(last);
                }
                dates.clear();
                for (const auto& item : entries)
                    if (item.day >= first && item.day <= (last.empty() ? first : last)) dates.insert(item.day);
                return;
            }
            const auto firstMatch = dates.lower_bound(key);
            const bool clear = firstMatch != dates.end() && firstMatch->starts_with(key);
            for (const auto& item : entries) {
                if (!item.day.starts_with(key)) continue;
                if (clear) dates.erase(item.day);
                else dates.insert(item.day);
            }
        }
    } remove;
    struct Range {
        Volume all;
        std::array<std::uint64_t, 2> excluded{};
        std::map<int, Volume> species;

        std::vector<std::pair<std::size_t, Volume>> trend;
        // A row without a species represents the measured observation time for this map.
        using ClockKey = std::array<int, 7>;
        std::map<ClockKey, std::uint64_t> hours;
        std::map<std::array<int, 4>, std::uint64_t> memories;
        skd_share::Totals totals;
        std::array<std::array<int, 4>, 6> pairs{};
        std::map<std::pair<int, int>, std::array<int, 6>> focus;
        std::uint64_t minutes{}, tracked{}, deaths{}, after{}, before{}, withRenewal{};
        std::string start, end;
        std::size_t unreadable{}, sent{}, pending{};

        static void Merge(skd_share::Counts& to, const skd_share::Counts& from) {
            to.amount += from.amount;
            to.classified += from.classified;
            to.colored += from.colored;
            for (const auto& [id, n] : from.factors) to.factors[id] += n;
            to.talentReads += from.talentReads;
            for (const auto& [id, n] : from.talents) to.talents[id] += n;
            to.laborReads += from.laborReads;
            for (const auto& [grade, n] : from.labor) to.labor[grade] += n;
            for (std::size_t i = 0; i < to.grades.size(); ++i) {
                to.grades[i] += from.grades[i];
                for (std::size_t axis = 0; axis < to.axes.size(); ++axis) to.axes[axis][i] += from.axes[axis][i];
            }
            for (std::size_t i = 0; i < to.crowns.size(); ++i) to.crowns[i] += from.crowns[i];
        }

        void Add(std::size_t index, const skd_share::Report& report) {
            Volume daily;
            for (const auto& [group, counts] : report.totals) {
                all.Add(group, counts.amount);
                daily.Add(group, counts.amount);
                species[group.species].Add(group, counts.amount);

                if (skd_share::Measured(group.source)) Merge(totals[group], counts);
            }
            trend.emplace_back(index, daily);
            for (const auto& [speciesId, event, variant, eggId, affixes, map, hour, basis, count] : report.timing.hours) {
                // The egg breakdown, including the confirmed affixes, has its own tab.
                hours[{(hour + 20) % 24, map, event, speciesId, variant, basis, eggId}] += count;
            }
            for (const auto& [map, hour, seconds] : report.timing.watch)
                hours[{(hour + 20) % 24, map, 0, 0, 0, 0, 0}] += seconds;
            if (!report.field) return;
            const auto [duration, n, prior, later] = *report.field;
            ++tracked;
            minutes += duration;
            deaths += n;
            after += later;
            if (prior >= 0) { ++withRenewal; before += prior; }
            for (const auto& row : report.pairs) {
                if (row[0] < 0 || row[0] >= static_cast<int>(pairs.size())) continue;
                auto& bucket = pairs[row[0]];
                bucket[0] = row[0];
                for (std::size_t i = 1; i < row.size(); ++i) bucket[i] += row[i];
            }
            for (const auto& row : report.focus) {
                if (row[1] < 2 || row[1] >= static_cast<int>(pairs.size())) continue;
                auto& bucket = focus[{row[0], row[1]}];
                bucket[0] = row[0];
                bucket[1] = row[1];
                for (std::size_t i = 2; i < row.size(); ++i) bucket[i] += row[i];
            }
        }
    };
    std::string account, client, today, until, civilDay;
    std::map<std::string,skd_share::Memories,std::greater<>> boxesByDay;
    std::uint64_t revision{}, liveRevision{};
    std::vector<Daily> dates;
    std::map<int, std::string> species, eggs, factors, souls;
    skd_share::Memories liveMemories;
    skd_share::Report live;
    std::array<std::uint64_t, 2> liveExcluded{};
    Range range;
    int lastDays{-2}, kind{-1}, pet{}, egg{}, mask{-2}, source{}, sort{};
    std::size_t page{}, datePage{}, hourCapacity{};
    std::array<char, 128> query{}, eggQuery{};
    bool calendar{}, pickSpecies{}, pickEgg{}, showMasks{};

    static std::string Iso(std::chrono::sys_days date) {
        const std::chrono::year_month_day d{date};
        char buffer[20]{};
        std::snprintf(buffer, sizeof(buffer), "%04d-%02u-%02u", int(d.year()), unsigned(d.month()), unsigned(d.day()));
        return buffer;
    }

    void Select(int days, bool memoryOnly = false) {
        range = {};
        lastDays = days;
        // No change to stored 04:00 delivery keys. An opening at 01:00 is
        // part of the next calendar date in the memory view.
        const auto& anchor=memoryOnly && !civilDay.empty() ? civilDay : today;
        const auto current = skd_share::Date(anchor);
        if (!current) return;
        if (days == -1) range.start = range.end = anchor;
        else {
            range.end = until.empty() ? Iso(*current - std::chrono::days{1}) : until;
            auto last = skd_share::Date(range.end);
            if (!last || *last >= *current) return;
            range.start = days ? Iso(*last - std::chrono::days{days - 1}) :
                (dates.empty() ? range.end : (std::min)(dates.back().day, range.end));
        }
        if (memoryOnly) {
            boxesByDay.clear();
            for (const auto& item:dates) {
                const auto stamp=skd_share::Date(item.day);
                if (!stamp) continue;
                if (item.status==Receipt::Unreadable) {
                    if (item.day<=range.end && Iso(*stamp+std::chrono::days(1))>=range.start) ++range.unreadable;
                    continue;
                }
                const auto next=Iso(*stamp+std::chrono::days(1));
                for (const auto& [key,count]:item.closed ? item.closed->memories : liveMemories)
                    if (count>0) boxesByDay[key[3]<4 ? next : item.day][key]+=count;
            }
            for (const auto& [date,rows]:boxesByDay) if (date>=range.start && date<=range.end) {
                range.trend.emplace_back(range.trend.size(),Volume{});
                for (const auto& [key,count]:rows) range.memories[key]+=count;
            }
            return;
        }
        // Newest first, in game-day order. Do not widen a seven-day range
        // to seven records, or treat days without observations as zero.
        for (std::size_t i = 0; i < dates.size(); ++i) {
            const auto& entry = dates[i];
            if (entry.day < range.start) break;
            if (entry.day > range.end) continue;
            if (entry.status == Receipt::Unreadable) { ++range.unreadable; continue; }
            if (entry.status == Receipt::Sent) ++range.sent;
            if (entry.status == Receipt::Blocked || entry.status == Receipt::Pending) ++range.pending;
            {
                range.Add(i, entry.closed ? entry.closed->report : live);
                const auto& excluded = entry.closed ? entry.closed->excluded : liveExcluded;
                range.excluded[0] += excluded[0];
                range.excluded[1] += excluded[1];
            }
        }
    }
};
