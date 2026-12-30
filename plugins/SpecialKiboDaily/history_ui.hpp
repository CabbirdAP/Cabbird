#pragma once

// Dates and report pointers are copied under the player lock. Rendering and
// all multi-day arithmetic run after releasing it, with no storage access.
bool RefreshHistory(Context& c, HistoryView& v, bool memoryOnly) {
    int days{};
    {
        std::scoped_lock lock(c.mutex);
        if (c.account.empty() || c.waiting || c.ledger.date.empty()) return false;
        if (v.account != c.account || v.client != c.client) {
            v = {};
            v.account = c.account;
            v.client = c.client;
            v.sort = c.historySort;
            v.source = c.historySource;
            v.kind = c.historyKind;
        }
        days = memoryOnly ? c.memoryDays : c.historyDays;
        const auto civil=memoryOnly && c.clock.Synced() ? c.clock.CivilDay() : c.ledger.date;
        const bool rolled = v.today != c.ledger.date || v.civilDay!=civil;
        v.civilDay=civil;
        const bool changed = rolled || v.revision != c.history.revision;
        const bool live = changed || ((days == -1 || memoryOnly) && (v.lastDays != days || v.liveRevision != c.todayRevision));
        if (!live && v.lastDays == days) return true;
        if (changed) {
            if (v.remove.open && (!v.remove.dates.empty() || v.remove.confirming)) {
                v.remove = {};
                v.remove.open = v.remove.stale = true;
            }
            v.revision = c.history.revision;
            v.today = c.ledger.date;
            v.dates.clear();
            v.dates.reserve(c.history.days.size() + 1);
            using Status = HistoryView::Receipt;
            const auto* early = c.community.Early(v.today);
            const auto current = !early ? Status::Today : early->earlyCleared ? Status::Local :
                early->sent ? Status::Sent : Status::Blocked;
            v.dates.push_back({v.today, current, {}});
            for (auto it = c.history.days.rbegin(); it != c.history.days.rend(); ++it) {
                const auto& [date, entry] = *it;
                if (!entry || date >= v.today) continue;
                auto status = Status::Local;
                if (const auto found = c.history.deliveries.find(date); found != c.history.deliveries.end()) {
                    const auto& sent = found->second;
                    if (sent.sent) status = Status::Sent;
                    else if (sent.conflict || sent.rejected || sent.tooLarge) status = Status::Blocked;
                    else if (sent.zone != 99) status = Status::Pending;
                }
                v.dates.push_back({date, entry->unreadable ? Status::Unreadable : status, entry});
            }
        }
        if (live && !memoryOnly) {
            v.species = c.speciesNames;
            v.factors = c.factorNames;
            v.eggs = c.eggNames;
            v.liveRevision = c.todayRevision;
            v.live.totals = c.community.totals;
            v.liveExcluded = c.community.excludedCounts;
            v.live.field = c.community.survey.Stats();
            v.live.pairs = c.community.survey.Pairs();
            v.live.focus = c.community.survey.Focus();
            v.live.timing = c.community.Hours();
        } else if (live) {
            v.liveRevision = c.todayRevision;
            v.souls = c.soulNames;
            v.liveMemories = c.memories;
        }
    }
    v.Select(days, memoryOnly);
    return true;
}

struct HistoryPanel {
    const CabbirdUiServiceV1* ui;
    Context& c;
    HistoryView& v;
    bool memoryOnly{};
    using Volume = HistoryView::Volume;

    void Line(const std::string& text) const { DailyLine(ui, StringView(text)); }
    void Rule() const { ui->separator(ui->user); }
    bool Button(const std::string& label, const std::string& id, bool active = false) const {
        return DailyButton(ui, label + "###skd-log-" + id, active);
    }
    std::string Status(HistoryView::Receipt status) const {
        using Receipt = HistoryView::Receipt;
        switch (status) {
        case Receipt::Unreadable: return c.text.Text("history.unreadable", "Unable to read local data");
        case Receipt::Today: return c.text.Text("history.today_open", "Today · still counting");
        case Receipt::Sent: return c.text.Text("history.sent", "Uploaded");
        case Receipt::Pending: return c.text.Text("history.pending", "Not uploaded");
        case Receipt::Blocked: return c.text.Text("history.failed", "Check upload in Community");
        default: return c.text.Text("history.local_only", "Local only");
        }
    }
    void Browse(int days, std::string end = {}) const {
        v.until = std::move(end);
        v.calendar = false;
        v.page = 0;
        {
            std::scoped_lock lock(c.mutex);
            auto& duration = memoryOnly ? c.memoryDays : c.historyDays;
            if (duration != days) {
                duration = days;
                QueueSettings(c);
            }
        }
        v.lastDays = -2;
    }
    bool RangeButtons() const {
        JournalRow row(ui);
        const auto range = [&](int days, const std::string& label) {
            row.Next(label, days == -1);
            if (!Button(label, "days-" + std::to_string(days), v.lastDays == days && v.until.empty() && !v.calendar)) return false;
            Browse(days);
            return true;
        };
        if (range(-1, c.text.Text("history.today", "Today")) ||
            range(1, c.text.Text("history.yesterday", "Yesterday")) ||
            range(7, c.text.Text("history.seven", "7 days")) ||
            range(30, c.text.Text("history.month", "30 days")) ||
            range(0, c.text.Text("history.all", "All time"))) return true;
        const auto pick = c.text.Text("history.pick", "Pick a date");
        row.Next(pick, false);
        if (Button(pick, "calendar", v.calendar || !v.until.empty())) v.calendar = !v.calendar;
        if (memoryOnly) return false;
        const auto manage = c.text.Text("history.manage", "Manage local data");
        row.Next(manage, false);
        if (Button(manage, "manage")) {
            v.remove = {};
            v.remove.open = true;
            return true;
        }
        return false;
    }
    void Dates() const {
        constexpr std::size_t size = 8;
        if (memoryOnly) {
            if (v.boxesByDay.empty()) return Line(c.text.Text("memory.empty","No confirmed memory openings"));
            if (cabbird::plugins::DrawPageControls(ui,c.text,v.boxesByDay.size(),size,v.datePage,"skd-mem-calendar")) return;
            std::size_t index{};
            for (const auto& [date,items]:v.boxesByDay) {
                if (index++/size!=v.datePage) continue;
                if (Button(date,"memory-"+date,v.range.end==date)) {
                    if (date==v.civilDay) Browse(-1);
                    else Browse(1,date);
                    return;
                }
            }
            return;
        }
        if (cabbird::plugins::DrawPageControls(ui, c.text, v.dates.size(), size, v.datePage, "skd-log-calendar")) return;
        for (auto i = v.datePage * size; i < (std::min)(v.dates.size(), (v.datePage + 1) * size); ++i) {
            const auto& date = v.dates[i];
            const auto label = Status(date.status);
            JournalRow row(ui);
            row.Next(date.day, true);
            if (Button(date.day, "date-" + date.day, v.range.end == date.day)) {
                if (date.closed) Browse(1, date.day);
                else Browse(-1);
                return;
            }
            if (row.Fits(label, false) && HAS_UI_FIELD(ui, same_line)) ui->same_line(ui->user, 0, -1);
            Line(label);
        }
    }

    void Summary(const Volume& row) const {
        const auto seen = std::to_string(Volume::Special(row.seen)), captured = std::to_string(Volume::Special(row.caught));
        const auto fallen = std::to_string(Volume::Special(row.defeats)), common = std::to_string(row.defeats[0]);
        const auto hatched = std::to_string(Volume::All(row.hatched)), rare = std::to_string(Volume::Special(row.hatched));
        const std::string_view special[]{seen, captured, fallen};
        const std::string_view other[]{common, hatched, rare};
        Line(c.text.Format("history.special", "Special · seen {0} · caught {1} · died {2}", special));
        Line(c.text.Format("history.ordinary", "Ordinary deaths {0} · hatched {1} ({2} special)", other));
    }
    void Overview() const {
        const auto& stats = v.range.all;
        Summary(stats);
        DrawExcludedDeaths(ui, c, v.range.excluded);
        if (v.range.trend.size() > 1) {
            const auto sent = std::to_string(v.range.sent), pending = std::to_string(v.range.pending);
            const std::string_view receipts[]{sent, pending};
            Line(c.text.Format("history.delivered", "Uploaded {0} days · pending {1}", receipts));
        }
        const auto first = std::to_string(stats.rounds[0]), again = std::to_string(stats.rounds[1]);
        const auto later = std::to_string(stats.rounds[2]);
        const std::string_view args[]{first, again, later};
        Line(c.text.Format("history.round", "Initial sightings {0} · respawns {1} · unknown spawn time {2}", args));
        Rule();
        for (int i = 1; i <= 5; ++i) {
            const auto type = SpecialTypeText(c.text, i);
            const auto seen = SourceShare(c, stats.seen[i], Volume::Special(stats.seen));
            const auto caught = SourceShare(c, stats.caught[i], Volume::Special(stats.caught));
            const auto died = SourceShare(c, stats.defeats[i], Volume::Special(stats.defeats));
            const auto egg = SourceShare(c, stats.hatched[i], Volume::Special(stats.hatched));
            const std::string_view items[]{type, seen, caught, died, egg};
            Line(c.text.Format("history.kind", "{0} · seen {1} · caught {2} · died {3} · hatched {4}", items));
        }
        Line(c.text.Text("history.denominator", "Each share uses only special Kibos in that category."));
        if (v.range.trend.size() > 1) {
            Rule();
            Line(c.text.Text("history.trend_title", "Special catches and hatches by day"));
            const auto shown = (std::min)(v.range.trend.size(), std::size_t{10});
            for (std::size_t i = 0; i < shown; ++i) {
                const auto& [index, volume] = v.range.trend[i];
                const auto catches = Volume::Special(volume.caught), hatches = Volume::Special(volume.hatched);
                const auto caughtText = std::to_string(catches), hatchedText = std::to_string(hatches);
                const auto totalText = std::to_string(catches + hatches);
                const std::string_view trendArgs[]{v.dates[index].day, caughtText, hatchedText, totalText};
                Line(c.text.Format("history.trend_row", "{0} · caught {1} · hatched {2} · total {3}", trendArgs));
            }
        }
        if (stats.other) {
            const auto other = std::to_string(stats.other);
            const std::string_view values[]{other};
            Line(c.text.Format("history.other", "Other or unconfirmed special gains {0}", values));
        }
    }
    void Manage() const {
        auto& remove = v.remove;
        JournalRow header(ui);
        const auto back = c.text.Text("history.back", "Back to my reports");
        if (Button(back, "cancel-all")) { remove = {}; return; }
        if (remove.stale) Line(c.text.Text("history.changed", "Records changed. Check the selection again."));
        if (!remove.confirming) {
            const std::array choices{
                c.text.Text("history.by_day", "Pick days"),
                c.text.Text("history.interval", "Date range"),
                c.text.Text("history.by_month", "By month"),
                c.text.Text("history.by_year", "By year")};
            for (int i = 0; i < static_cast<int>(choices.size()); ++i) {
                header.Next(choices[i], !i);
                if (Button(choices[i], "mode-" + std::to_string(i), remove.mode == i) && remove.mode != i) {
                    remove = {};
                    remove.open = true;
                    remove.mode = i;
                }
            }
        }
        const auto& dates = remove.dates;
        if (!dates.empty()) {
            std::size_t pending{};
            for (const auto& item : v.dates) {
                if (dates.contains(item.day) && (item.status == HistoryView::Receipt::Pending ||
                    item.status == HistoryView::Receipt::Blocked)) ++pending;
            }
            const auto count = std::to_string(dates.size()), unshared = std::to_string(pending);
            const std::string_view args[]{count, unshared};
            Line(c.text.Format("history.count", "{0} days selected · {1} not yet uploaded", args));
            if (remove.confirming) {
                // Show the exact dates, including gaps for a non-contiguous
                // selection. Adjacent dates are collapsed for the overview.
                std::vector<std::pair<std::string, std::string>> spans;
                for (const auto& date : dates) {
                    if (spans.empty() || *skd_share::Date(date) - *skd_share::Date(spans.back().second) != std::chrono::days{1})
                        spans.emplace_back(date, date);
                    else spans.back().second = date;
                }
                constexpr std::size_t pageSize = 6;
                if (cabbird::plugins::DrawPageControls(ui, c.text, spans.size(), pageSize, remove.page, "skd-log-spans")) return;
                for (std::size_t i = 0; i < spans.size(); ++i) {
                    if (i / pageSize != remove.page) continue;
                    const auto& [a, b] = spans[i];
                    Line(a == b ? a : a + " – " + b);
                }
                Line(c.text.Text("history.warning", "Delete these reports, details and pending uploads from this device? This cannot undo data already sent."));
                if (dates.contains(v.today))
                    Line(c.text.Text("history.reset_today", "Includes today. Previously shared days will not be shared again after deletion."));
                if (Button(c.text.Text("history.cancel", "Cancel"), "cancel")) {
                    remove.confirming = false;
                    remove.page = 0;
                    return;
                }
                if (Button(c.text.Text("history.confirm", "Delete local reports"), "erase")) {
                    bool current{};
                    {
                        std::scoped_lock lock(c.mutex);
                        current = v.account == c.account && v.client == c.client && v.today == c.ledger.date &&
                                  v.revision == c.history.revision;
                    }
                    if (current && DeleteHistory(c, v.account, dates)) {
                        remove = {};
                        remove.submitted = true;
                        v.until.clear();
                    } else {
                        remove.confirming = false;
                        remove.stale = true;
                    }
                }
                return;
            }
            if (remove.mode != 1 || !remove.last.empty()) {
                if (Button(c.text.Text("history.preview", "Review deletion"), "review")) {
                    remove.confirming = true;
                    remove.page = 0;
                    return;
                }
            }
            if (Button(c.text.Text("history.reset", "Clear selection"), "clear")) {
                remove.dates.clear();
                remove.first.clear();
                remove.last.clear();
            }
        }
        Rule();
        if (remove.mode == 1) {
            if (!remove.first.empty() && remove.last.empty()) {
                const std::string_view args[]{remove.first};
                Line(c.text.Format("history.to", "From {0} · pick the other end", args));
            } else if (remove.first.empty()) Line(c.text.Text("history.from", "Pick the first date"));
            else Line(remove.first + " – " + remove.last);
        }
        const std::size_t length = remove.mode == 3 ? 4 : remove.mode == 2 ? 7 : 10;
        std::vector<std::pair<std::string, std::size_t>> groups;
        for (const auto& item : v.dates) {
            const auto key = item.day.substr(0, length);
            if (groups.empty() || groups.back().first != key) groups.emplace_back(key, 0);
            ++groups.back().second;
        }
        constexpr std::size_t size = 8;
        if (cabbird::plugins::DrawPageControls(ui, c.text, groups.size(), size, remove.page, "skd-log-delete")) return;
        for (auto i = remove.page * size; i < (std::min)(groups.size(), (remove.page + 1) * size); ++i) {
            const auto& [key, count] = groups[i];
            const auto amount = std::to_string(count);
            const std::string_view args[]{key, amount};
            const auto label = length == 10 ? key : c.text.Format("history.group", "{0} · {1} days", args);
            const auto it = dates.lower_bound(key);
            const bool on = it != dates.end() && it->starts_with(key);
            JournalRow row(ui);
            row.Next(label, true);
            if (Button(label, "remove-" + key, on)) {
                remove.Pick(key, v.dates);
                return;
            }
            if (length == 10) {
                const auto state = Status(v.dates[i].status);
                if (row.Fits(state, false) && HAS_UI_FIELD(ui, same_line)) ui->same_line(ui->user, 0, -1);
                Line(state);
            }
        }
        if (!dates.empty() && (remove.mode != 1 || !remove.last.empty()) && groups.size() >= size &&
            Button(c.text.Text("history.preview", "Review deletion"), "review-bottom")) {
            remove.confirming = true;
            remove.page = 0;
        }
    }

    bool DeleteStatus() const {
        int status{};
        {
            std::scoped_lock lock(c.mutex);
            status = c.deleteStatus;
        }
        if (status == 1) {
            Line(c.text.Text("history.removing", "Deleting selected local reports…"));
            return true;
        }
        if ((status == 2 && v.remove.submitted) || status == -1) {
            if (status == 2) Line(c.text.Text("history.done", "Selected local reports deleted"));
            else Line(c.text.Text("history.error", "Deletion incomplete. Check write access to the plugin data folder."));
            if (Button(c.text.Text("history.dismiss", "Dismiss"), "dismiss")) {
                v.remove.submitted = false;
                std::scoped_lock lock(c.mutex);
                if (v.account == c.account && c.deleteStatus == status) c.deleteStatus = 0;
            }
        }
        if (v.remove.open) {
            Manage();
            return true;
        }
        return false;
    }
    // Sections remember the player's preferred breakdown. Clicking a date
    // or a species is navigation within that report and stays in this view.
    bool Section(int section) const {
        v.page = 0;
        v.pickSpecies = v.pickEgg = v.showMasks = false;
        v.query.fill(0);
        v.eggQuery.fill(0);
        if (section == 2) v.source = 1;
        if (section == 4 && !skd_share::Flash(v.kind)) v.kind = -1;
        std::scoped_lock lock(c.mutex);
        c.historySection = section;
        QueueSettings(c);
        return true;
    }
    bool Tabs(int section) const {
        const std::array labels{c.text.Text("history.overview", "Overview"),
            c.text.Text("history.species", "By species"),
            c.text.Text("history.eggs", "Eggs"),
            c.text.Text("history.apt", "Aptitudes"),
            c.text.Text("history.rainbow", "Rainbow"),
            c.text.Text("history.research", "Respawns"),
            c.text.Text("history.daily", "By day"),
            c.text.Text("history.hourly", "By hour")};
        auto selected = static_cast<std::size_t>(section);
        return JournalChoice(ui, c.text.Text("nav.view", "View") + "###skd-log-view", labels, selected) &&
               Section(static_cast<int>(selected));
    }

    static std::string Name(const std::map<int, std::string>& names, int id) {
        const auto it = names.find(id);
        return it == names.end() ? std::string{} : it->second;
    }
    std::string Pet(int id) const {
        if (!id) return c.text.Text("history.unidentified", "Species not identified");
        return SpeciesTitle(c, id, Name(v.species, id));
    }
    std::string Egg(int id) const { return EggTitle(c, id, Name(v.eggs, id)); }
    void Search(bool eggs) const {
        if (!HAS_UI_FIELD(ui, input_text)) return;
        auto& query = eggs ? v.eggQuery : v.query;
        const auto title = eggs ? c.text.Text("egg.search", "Egg name or ID") :
            c.text.Text("history.search", "Species or ID");
        if (ui->input_text(ui->user, StringView(title + "###skd-log-find"), query.data(), query.size(), 0)) v.page = 0;
        if (query[0] && Button(c.text.Text("factor.clear", "Clear search"), "clear-search")) {
            query.fill(0);
            v.page = 0;
        }
    }
    void Empty() const { Line(c.text.Text("history.empty", "No matches in these dates and filters")); }

    std::size_t TimedPageSize() const {
        // Narrow text wraps into two or more lines. On tall, wide windows
        // use the room for extra hours and keep the first visible row in view.
        std::size_t size = 12;
        if (HAS_UI_FIELD(ui, get_window_size) && HAS_UI_FIELD(ui, overlay_measure_text)) {
            float width{}, height{}, glyph{}, line{};
            ui->get_window_size(ui->user, &width, &height);
            ui->overlay_measure_text(ui->user, StringView("04:00"), 0, &glyph, &line);
            if (line > 0 && width >= line * 34.f && height > line * 32.f)
                size += static_cast<std::size_t>((height - line * 32.f) / (line + 6.f));
        }
        if (v.hourCapacity && v.hourCapacity != size) v.page = v.page * v.hourCapacity / size;
        v.hourCapacity = size;
        return size;
    }

    void Memories() const {
        const auto& rows = v.range.memories;
        if (rows.empty()) return Line(c.text.Text("memory.empty", "No confirmed memory openings in this period"));
        const std::array labels{
            c.text.Text("memory.common", "Common memory"), c.text.Text("memory.special", "Special memory"),
            c.text.Text("memory.precious", "Precious memory")};
        const auto boxTitle=[&](int id) {
            return id>=1810001 && id<=1810003 ? labels[id-1810001] : "#"+std::to_string(id);
        };
        std::map<int,std::uint64_t> totals;
        for (const auto& [key,n]:rows) totals[key[0]]+=n;
        for (const auto& [id,count]:totals) Line(boxTitle(id)+" × "+std::to_string(count));
        const auto size = TimedPageSize();
        if (cabbird::plugins::DrawPageControls(ui, c.text, rows.size(), size, v.page, "skd-log-boxes")) return;
        const auto draws = skd_draw::Snapshot(c.draws.get(), v.account);
        const auto* tracker = c.draws.get();
        const int language = tracker ? skd_draw::Language(*tracker, tracker->draft.nameLanguage) : 0;
        std::size_t index{};
        for (const auto& [key, count] : rows) {
            if (index++ < v.page * size) continue;
            if (index > (v.page + 1) * size) break;
            const auto [box, soul, rank, hour] = key;
            std::string name;
            if (language > 0) {
                const auto& names = tracker->books[language].sections[gachatracker::NameBook::Soul];
                if (const auto it = names.find(soul); it != names.end()) name = it->second;
            }
            if (name.empty()) {
                if (const auto it = v.souls.find(soul); it != v.souls.end()) name = it->second;
            }
            if (name.empty() && draws) {
                const auto& items = draws->infos->items;
                const auto it = items.find(gachatracker::Key(gachatracker::kSoul, soul));
                if (it != items.end()) name = it->second.name;
            }
            if (name.empty()) {
                const auto id = std::to_string(soul);
                const std::string_view args[]{id};
                name = c.text.Format("memory.soul", "Soul {0}", args);
            }
            Line(ClockLabel(hour * 60) + "–" + ClockLabel((hour + 1) * 60 % 1440) + " · " +
                 boxTitle(box) + " · " + (rank ? std::to_string(rank + 1) + "★ " : "") +
                 name + " × " + std::to_string(count));
        }
    }

    void Hours() const {
        if (FilterPet()) return;
        Line(c.text.Text("hour.scope", "Server time from 04:00 · first seen is not the spawn time. Watch time starts after a full scan."));
        const auto matches = [&](const auto& row) {
            return !v.pet || row.first[3] == v.pet;
        };
        const auto count = static_cast<std::size_t>(std::count_if(v.range.hours.begin(), v.range.hours.end(), matches));
        if (!count) return Line(c.text.Text("hour.empty", "No timed observations in this selection. Earlier reports have no hourly data."));
        const auto size = TimedPageSize();
        if (cabbird::plugins::DrawPageControls(ui, c.text, count, size, v.page, "skd-log-time")) return;
        std::size_t skipped = 0, shown = 0;
        for (const auto& row : v.range.hours) {
            if (!matches(row) || skipped++ < v.page * size) continue;
            if (shown++ == size) break;
            const auto& [offset, map, source, id, kind, basis, egg] = row.first;
            const int hour = (offset + 4) % 24;
            const auto amount = std::to_string(row.second);
            std::string label = ClockLabel(hour * 60) + "–" + ClockLabel((hour + 1) * 60 % 1440);
            if (source != 6) label += " · " + WorldLabel(c, map);
            if (source == 0) {
                const auto minutes = std::to_string(row.second / 60), seconds = std::to_string(row.second % 60);
                const std::string_view args[]{minutes, seconds};
                Line(label + " · " + c.text.Format("hour.observed", "Watched {0}m {1}s", args));
                continue;
            }
            label += " · " + MomentLabel(c, source, basis);
            if (source == 6 && egg) label += " · " + Egg(egg);
            Line(label + " · " + Pet(id) + " · " + (kind ? SpecialTypeText(c.text, kind) :
                c.text.Text("apt.ordinary", "Ordinary")) + " × " + amount);
        }
    }
    void DailyTrend() const {
        constexpr std::size_t size = 6;
        const auto& list = v.range.trend;
        if (cabbird::plugins::DrawPageControls(ui, c.text, list.size(), size, v.page, "skd-log-trend")) return;
        for (auto i = v.page * size; i < (std::min)(list.size(), (v.page + 1) * size); ++i) {
            const auto& [index, volume] = list[i];
            const auto& day = v.dates[index];
            Rule();
            if (Button(day.day, "trend-" + day.day)) {
                Browse(day.closed ? 1 : -1, day.closed ? day.day : "");
                Section(0);
                return;
            }
            Line(Status(day.status));
            Summary(volume);
        }
    }

    bool PetPicker(bool navigate) const {
        Search(false);
        const std::array options{c.text.Text("history.by_seen", "Seen"),
            c.text.Text("history.by_deaths", "Deaths"), c.text.Text("history.by_caught", "Caught"),
            c.text.Text("history.by_hatch", "Hatched")};
        JournalRow row(ui);
        for (int i = 0; i < static_cast<int>(options.size()); ++i) {
            row.Next(options[i], !i);
            if (Button(options[i], "sort-" + std::to_string(i), v.sort == i)) {
                v.sort = i;
                v.page = 0;
            }
        }
        std::vector<std::pair<std::uint64_t, int>> order;
        for (const auto& [id, info] : v.range.species) {
            if (v.query[0] && Pet(id).find(v.query.data()) == std::string::npos &&
                std::to_string(id).find(v.query.data()) == std::string::npos) continue;
            const std::array counts{Volume::Special(info.seen), Volume::All(info.defeats),
                Volume::Special(info.caught), Volume::All(info.hatched)};
            order.emplace_back(counts[v.sort], id);
        }
        if (order.empty()) { Empty(); return false; }
        std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        constexpr std::size_t size = 5;
        if (cabbird::plugins::DrawPageControls(ui, c.text, order.size(), size, v.page, "skd-log-pets")) return true;
        for (auto i = v.page * size; i < (std::min)(order.size(), (v.page + 1) * size); ++i) {
            const auto id = order[i].second;
            const auto& item = v.range.species.at(id);
            Rule();
            Line(Pet(id));
            if (id > 0 && Button(c.text.Text("history.select_pet", "Select species"),
                                  "pet-" + std::to_string(id), id == v.pet)) {
                v.pet = id;
                v.pickSpecies = false;
                v.page = 0;
                return true;
            }
            if (navigate) Summary(item);
        }
        return false;
    }
    bool FilterPet() const {
        if (v.pet) Line(Pet(v.pet));
        JournalRow row(ui);
        const auto select = v.pickSpecies ? c.text.Text("history.hide_picker", "Close list") :
            c.text.Text("history.pick_pet", "Pick a species");
        row.Next(select, true);
        if (Button(select, "choose", v.pickSpecies)) { v.pickSpecies = !v.pickSpecies; v.page = 0; }
        if (v.pet) {
            const auto reset = c.text.Text("history.all_pets", "All species");
            row.Next(reset, false);
            if (Button(reset, "all-pets")) { v.pet = 0; v.pickSpecies = false; v.page = 0; }
        }
        if (!v.pickSpecies) return false;
        PetPicker(false);
        return true;
    }
    void Species() const {
        if (!v.pet || v.pickSpecies) {
            PetPicker(true);
            return;
        }
        if (FilterPet() || !v.pet) return;
        const auto it = v.range.species.find(v.pet);
        if (it == v.range.species.end()) return Empty();
        Summary(it->second);
        const auto& data = it->second;
        const auto initial = std::to_string(data.rounds[0]), renewed = std::to_string(data.rounds[1]);
        const auto late = std::to_string(data.rounds[2]);
        const std::string_view waves[]{initial, renewed, late};
        Line(c.text.Format("history.round", "Initial sightings {0} · respawns {1} · unknown spawn time {2}", waves));
        for (int i = 1; i <= 5; ++i) {
            if (!data.seen[i] && !data.defeats[i] && !data.hatched[i] && !data.caught[i]) continue;
            const auto kind = SpecialTypeText(c.text, i);
            const auto seen = SourceShare(c, data.seen[i], Volume::Special(data.seen));
            const auto caught = SourceShare(c, data.caught[i], Volume::Special(data.caught));
            const auto died = SourceShare(c, data.defeats[i], Volume::Special(data.defeats));
            const auto hatch = SourceShare(c, data.hatched[i], Volume::Special(data.hatched));
            const std::string_view args[]{kind, seen, caught, died, hatch};
            Line(c.text.Format("history.kind", "{0} · seen {1} · caught {2} · died {3} · hatched {4}", args));
        }
        if (Button(c.text.Text("history.wild_apt", "Capture aptitudes"), "wild-grades")) {
            v.source = 0;
            Section(3);
        }
        if (Button(c.text.Text("history.hatched_from", "Eggs for this species"), "eggs-for")) {
            v.egg = 0;
            v.mask = -2;
            Section(2);
        }
    }

    static int Origin(const skd_share::Group& group) {
        return group.source == 2 ? -2 : group.egg.id ? group.egg.id : -1;
    }
    void EggRows() const {
        if (FilterPet()) return;
        if (v.egg) {
            Line(Egg(v.egg));
            if (Button(c.text.Text("history.change_egg", "Choose another egg"), "other-egg")) {
                v.egg = 0;
                v.page = 0;
                v.mask = -2;
                v.showMasks = false;
                return;
            }
            std::map<int, int> masks;
            std::map<int, HistoryView::Bins> species;
            std::uint64_t total{}, rare{};
            for (const auto& [group, counts] : v.range.totals) {
                if (!skd_share::Hatched(group.source) || Origin(group) != v.egg || (v.pet && group.species != v.pet)) continue;
                masks[group.egg.mask] += counts.amount;
                if (v.mask != -2 && group.egg.mask != v.mask) continue;
                total += counts.amount;
                if (group.special) rare += counts.amount;
                species[group.species][group.special] += counts.amount;
            }
            if (v.egg > 0) {
                Line(Modifiers(c, v.mask));
                if (Button(c.text.Text("history.egg_affix", "Choose modifiers"), "filter-mask")) {
                    v.showMasks = !v.showMasks;
                    v.page = 0;
                }
                if (v.showMasks) {
                    if (Button(Modifiers(c, -2), "every-mask", v.mask == -2)) {
                        v.mask = -2;
                        v.showMasks = false;
                        v.page = 0;
                        return;
                    }
                    constexpr std::size_t size = 5;
                    if (cabbird::plugins::DrawPageControls(ui, c.text, masks.size(), size, v.page, "skd-log-masks")) return;
                    std::size_t i{};
                    for (const auto& [mask, n] : masks) {
                        if (i++ / size != v.page) continue;
                        Line(Modifiers(c, mask));
                        if (Button(c.text.Text("history.use", "Select") + " · " + std::to_string(n),
                                   "mask-" + std::to_string(mask), mask == v.mask)) {
                            v.mask = mask;
                            v.showMasks = false;
                            v.page = 0;
                            return;
                        }
                    }
                    return;
                }
            }
            if (!total) return Empty();
            const auto amount = std::to_string(total), share = SourceShare(c, rare, total);
            const std::string_view args[]{amount, share};
            Line(c.text.Format("history.egg_rate", "Hatched {0} · special {1}", args));
            if (Button(c.text.Text("history.egg_apt", "Aptitudes from this egg"), "egg-grades")) {
                v.source = 1;
                v.kind = -1;
                Section(3);
                return;
            }
            if (Button(c.text.Text("history.egg_rainbow", "Rainbow factors from this egg"), "egg-factors")) {
                v.source = 1;
                v.kind = -1;
                Section(4);
                return;
            }
            constexpr std::size_t size = 5;
            if (cabbird::plugins::DrawPageControls(ui, c.text, species.size(), size, v.page, "skd-log-egg-pets")) return;
            std::size_t i{};
            for (const auto& [id, values] : species) {
                if (i++ / size != v.page) continue;
                Rule();
                const auto n = Volume::All(values);
                Line(Pet(id) + " · " + SourceShare(c, n, total));
                for (int j = 0; j <= 5; ++j) {
                    if (!values[j]) continue;
                    const auto label = j ? SpecialTypeText(c.text, j) : c.text.Text("apt.ordinary", "Ordinary");
                    Line(label + " · " + SourceShare(c, values[j], n));
                }
                if (Button(c.text.Text("history.egg_pet", "View aptitudes"), "hatch-" + std::to_string(id))) {
                    v.pet = id;
                    v.source = 1;
                    v.kind = -1;
                    Section(3);
                    return;
                }
            }
            return;
        }
        Search(true);
        std::map<int, HistoryView::Bins> eggs;
        for (const auto& [group, count] : v.range.totals) {
            if (!skd_share::Hatched(group.source) || (v.pet && v.pet != group.species)) continue;
            const int id = Origin(group);
            if (v.eggQuery[0] && Egg(id).find(v.eggQuery.data()) == std::string::npos &&
                Pet(group.species).find(v.eggQuery.data()) == std::string::npos) continue;
            eggs[id][group.special] += count.amount;
        }
        if (eggs.empty()) return Empty();
        constexpr std::size_t size = 6;
        if (cabbird::plugins::DrawPageControls(ui, c.text, eggs.size(), size, v.page, "skd-log-eggs")) return;
        std::size_t i{};
        for (const auto& [id, bins] : eggs) {
            if (i++ / size != v.page) continue;
            Rule();
            Line(Egg(id));
            const auto n = Volume::All(bins);
            const auto amount = std::to_string(n), share = SourceShare(c, Volume::Special(bins), n);
            const std::string_view args[]{amount, share};
            Line(c.text.Format("history.egg_rate", "Hatched {0} · special {1}", args));
            if (Button(c.text.Text("history.egg_result", "View results"), "egg-" + std::to_string(id))) {
                v.egg = id;
                v.mask = -2;
                v.page = 0;
                return;
            }
        }
    }

    void Measures(bool rainbow) const {
        JournalRow sources(ui);
        const std::array choices{c.text.Text("history.captures", "Caught"),
            c.text.Text("history.hatch", "Hatched")};
        for (int i = 0; i < 2; ++i) {
            sources.Next(choices[i], !i);
            if (Button(choices[i], "source-" + std::to_string(i), v.source == i)) {
                v.source = i;
                v.page = 0;
                v.pickSpecies = false;
            }
        }
        if (v.source) {
            if (v.egg) Line(Egg(v.egg) + (v.mask == -2 ? "" : " · " + Modifiers(c, v.mask)));
            if (Button(c.text.Text("history.select_egg", "Filter by egg"), "pick-egg")) {
                v.egg = 0;
                v.mask = -2;
                Section(2);
                return;
            }
            if (v.egg && Button(c.text.Text("history.all_eggs", "Clear egg filter"), "reset-egg")) {
                v.egg = 0;
                v.mask = -2;
            }
        }
        if (FilterPet()) return;
        JournalRow kinds(ui);
        for (int i = -1; i <= 5; ++i) {
            if (rainbow && i >= 0 && !skd_share::Flash(i)) continue;
            const auto name = i < 0 ? (rainbow ? c.text.Text("history.shiny", "All flash") :
                c.text.Text("history.special_only", "All special")) :
                i ? SpecialTypeText(c.text, i) : c.text.Text("apt.ordinary", "Ordinary");
            kinds.Next(name, i < 0);
            if (Button(name, "kind-" + std::to_string(i), v.kind == i)) v.kind = i;
        }
        CaptureStats sample;
        FactorGroup factors;
        for (const auto& [key, row] : v.range.totals) {
            if ((v.source == 1) != skd_share::Hatched(key.source) ||
                (v.pet && v.pet != key.species) || (v.source && v.egg && Origin(key) != v.egg) ||
                (v.source && v.egg && v.mask != -2 && v.mask != key.egg.mask)) continue;
            if (v.kind == -1 ? !key.special : v.kind != key.special) continue;
            if (rainbow && !skd_share::Flash(key.special)) continue;
            sample.Add(row, key.source == 5 || key.source == 6);
            if (rainbow) factors.Add(row);
        }
        if (!sample.total) return Empty();
        const auto confirmed = std::to_string(sample.confirmed), likely = std::to_string(sample.total - sample.confirmed);
        const std::string_view coverage[]{confirmed, likely};
        Line(c.text.Format("history.receipt", "Confirmed {0} · inferred {1}", coverage));
        Rule();
        if (!rainbow) return DrawDistributions(ui, c, sample);
        const auto checked = std::to_string(factors.classified), missing = std::to_string(factors.total - factors.classified);
        const std::string_view counts[]{checked, missing};
        Line(c.text.Format("history.read", "Checked {0} · unverified {1}", counts));
        DrawFactorBins(ui, c, factors, v.factors);
    }

    void Research() const {
        const auto& data = v.range;
        if (!data.tracked) return Line(c.text.Text("history.no_survey", "No completed map sweep in this period"));
        const auto days = std::to_string(data.tracked), minutes = std::to_string(data.minutes);
        const auto deaths = std::to_string(data.deaths), renewedDays = std::to_string(data.withRenewal);
        const auto after = std::to_string(data.after);
        const std::string_view args[]{days, minutes, deaths, renewedDays, after};
        Line(c.text.Format("history.watch", "After the sweep · {0} days · {1} min · {2} deaths", args));
        Line(c.text.Format("history.renew", "Days with respawns {3} · respawns following a death {4}", args));
        if (data.withRenewal) {
            const auto tenth = (data.before * 10 + data.withRenewal / 2) / data.withRenewal;
            const auto mean = std::to_string(tenth / 10) + "." + std::to_string(tenth % 10);
            const std::string_view average[]{mean};
            Line(c.text.Format("history.before", "Average deaths before the first respawn on those days {0}", average));
        }
        Rule();
        DrawStudySamples(ui, c, data.pairs, data.focus | std::views::values, [&](int id) { return Pet(id); }, v.page);
    }
    void Draw() const {
        if (!RefreshHistory(c, v, memoryOnly)) {
            Line(c.text.Text("history.need", "Select a character to view local reports"));
            return;
        }
        if ((!memoryOnly && DeleteStatus()) || RangeButtons()) return;
        if (v.calendar) return Dates();
        const auto& data = v.range;
        if (data.start == data.end) {
            if (memoryOnly || data.trend.empty()) Line(data.end);
            else {
                const auto& day = v.dates[data.trend.front().first];
                Line(day.day + " · " + Status(day.status));
                if (day.closed && day.closed->details) DrawHistoryDetail(ui, c, day.day);
            }
        } else {
            const auto count = std::to_string(data.trend.size());
            const std::string_view args[]{data.start, data.end, count};
            Line(c.text.Format("history.range", "{0} to {1} · {2} recorded days", args));
        }
        if (!v.until.empty() && data.start == data.end) {
            JournalRow row(ui);
            const auto week = c.text.Text("history.last_week", "7 days ending here");
            const auto month = c.text.Text("history.last_month", "30 days ending here");
            row.Next(week, true);
            if (Button(week, "through-7")) return Browse(7, v.until);
            row.Next(month, false);
            if (Button(month, "through-30")) return Browse(30, v.until);
        }
        if (data.unreadable) {
            const auto n = std::to_string(data.unreadable);
            const std::string_view args[]{n};
            Line(c.text.Format("history.bad_dates", "Skipped {0} unreadable days", args));
        }
        if (memoryOnly) return Memories();
        if (data.trend.empty()) {
            if (data.unreadable) return;
            Line(c.text.Text("history.missing", "No local report in this range. Choose another date or view today."));
            return;
        }
        Rule();
        const int section = c.historySection;
        if (Tabs(section)) return;
        switch (section) {
        case 1: return Species();
        case 2: return EggRows();
        case 3: return Measures(false);
        case 4: return Measures(true);
        case 5: return Research();
        case 6: return DailyTrend();
        case 7: return Hours();
        default: return Overview();
        }
    }
};

void DrawHistory(const CabbirdUiServiceV1* ui, Context& c) {
    auto& view = c.historyView;
    HistoryPanel{ui, c, view}.Draw();
    if (view.account.empty()) return;
    std::scoped_lock lock(c.mutex);
    if (view.account != c.account || view.client != c.client) return;
    if (view.kind == c.historyKind && view.source == c.historySource && view.sort == c.historySort) return;
    c.historyKind = view.kind;
    c.historySource = view.source;
    c.historySort = view.sort;
    QueueSettings(c);
}
