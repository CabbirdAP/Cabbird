#pragma once

std::string CrownName(const cabbird::sdk::Localizer& text, int id) {
    // pet_talent 1 and 2 share filterContentId 20, the other four use 21–24.
    switch (id) {
        case 1: case 2: return text.Text("apt.crown_plain", "Average");
        case 3: return text.Text("apt.crown_some", "Some talent");
        case 4: return text.Text("apt.crown_promising", "Promising");
        case 5: return text.Text("apt.crown_gifted", "Gifted");
        case 6: return text.Text("apt.crown_exceptional", "Exceptional");
        default: return text.Text("apt.unread", "Unverified");
    }
}

void DrawInitialAptitudes(const CabbirdUiServiceV1* ui, Context& c, const CaptureEntry& entry) {
    const auto& first = entry.initialAptitude;
    const auto grade = entry.initialGrade.empty() ? c.text.Text("apt.unread", "Unverified") : entry.initialGrade;
    const auto crown = CrownName(c.text, first.crown);
    const std::string_view status[]{grade, crown};
    DailyLine(ui, StringView(c.text.Format("apt.first", "At entry · grade {0} · crown {1}", status)));
    if (first.Complete()) {
        const auto names = StatNames(c.text);
        std::string line = c.text.Text("home.axes", "Initial aptitudes") + " · ";
        for (std::size_t i{}; i < names.size(); ++i) {
            if (i) line += " · ";
            const std::string_view args[]{names[i], skd_share::Letters[first.levels[i] - 1]};
            line += c.text.Format("apt.pair", "{0} {1}", args);
        }
        DailyLine(ui, StringView(line));
    }
    else DailyLine(ui, StringView(c.text.Text("apt.missing_axes", "Complete initial aptitudes unavailable.")));
}

struct CaptureStats {
    std::string name;
    int total{}, confirmed{};
    std::array<int, 9> grades{};
    std::array<int, 6> crowns{};
    std::array<std::array<int, 9>, 6> axes{};
    int talentReads{}, laborReads{};
    std::map<int, int> talents;
    skd_share::LaborSummary labor;
    void Add(const skd_share::Counts& counts, bool exact) {
        total += counts.amount;
        if (exact) confirmed += counts.amount;
        talentReads += counts.talentReads;
        laborReads += counts.laborReads;
        for (const auto& [id, n] : counts.talents) talents[id] += n;
        for (const auto& [grade, n] : counts.labor) labor[grade.first].Add(grade.second, n);
        for (std::size_t g{}; g < grades.size(); ++g) grades[g] += counts.grades[g];
        for (std::size_t i{}; i < axes.size(); ++i) {
            crowns[i] += counts.crowns[i];
            for (std::size_t g{}; g < grades.size(); ++g) axes[i][g] += counts.axes[i][g];
        }
    }
};

std::string SpeciesTitle(Context& c, int id, const std::string& name) {
    if (!name.empty()) return name;
    const auto number = std::to_string(id);
    const std::string_view args[]{number};
    return c.text.Format("apt.unnamed", "Kibo #{0}", args);
}

std::string FrequentGrades(Context& c, const auto& values) {
    const int peak = *std::ranges::max_element(values);
    if (!peak) return {};
    std::string labels;
    for (std::size_t i{}; i < values.size(); ++i) {
        if (values[i] != peak) continue;
        if (!labels.empty()) labels += "/";
        labels += skd_share::Letters[i];
    }
    const std::string_view args[]{labels};
    return labels.find('/') == labels.npos ? c.text.Format("apt.mode", "Most common {0}", args) :
                                             c.text.Format("apt.tie", "Joint most common {0}", args);
}

void DrawDistributions(const CabbirdUiServiceV1* ui, Context& c, const CaptureStats& stats, bool withNames = true) {
    const auto names = StatNames(c.text);
    const auto count = std::to_string(stats.total);
    const auto line = [&](const std::string& value) { DailyLine(ui, StringView(value)); };
    const auto bins = [&](const std::string& name, const auto& values, bool crowns) {
        std::string result;
        int read{};
        for (std::size_t i{}; i < values.size(); ++i) {
            if (crowns && i == 1) continue;
            const auto n = values[i] + (crowns && i == 0 ? values[1] : 0);
            if (!n) continue;
            read += n;
            const auto category = crowns ? CrownName(c.text, static_cast<int>(i) + 1) : std::string(skd_share::Letters[i]);
            const auto amount = std::to_string(n);
            const std::string_view pair[]{category, amount};
            if (!result.empty()) result += " · ";
            result += c.text.Format("apt.pair", "{0} {1}", pair);
        }
        if (!read) result = c.text.Text("apt.unread", "Unverified");
        else if (!crowns && std::ranges::count_if(values, [](int n) { return n > 0; }) > 1)
            result = FrequentGrades(c, values) + " · " + result;
        const auto known = std::to_string(read);
        const std::string_view args[]{name, known, count, result};
        line(c.text.Format("apt.bins", "{0} ({1}/{2}) · {3}", args));
    };
    bins(c.text.Text("apt.grade", "Initial grade"), stats.grades, false);
    bins(c.text.Text("apt.crown", "Crown"), stats.crowns, true);
    if (skd_share::Counts::Present(stats.axes.front())) {
        for (std::size_t i{}; i < names.size(); ++i) bins(names[i], stats.axes[i], false);
    } else line(c.text.Text("apt.missing_axes", "No complete set of initial aptitudes yet."));
    if (!stats.total) return;
    const auto talents = std::to_string(stats.talentReads), jobs = std::to_string(stats.laborReads);
    const std::string_view coverage[]{talents, jobs, count};
    line(c.text.Format("home.coverage", "At entry · talent IDs {0}/{2} · job scores {1}/{2}", coverage));
    if (withNames && !stats.talents.empty()) {
        std::vector<std::pair<int, std::string>> labels;
        {
            std::scoped_lock lock(c.mutex);
            for (const auto& [id, n] : stats.talents) {
                const auto it = c.talentLabels.find(id);
                labels.emplace_back(n, (it == c.talentLabels.end() ? "" : it->second + " ") +
                    "#" + std::to_string(id));
            }
        }
        std::stable_sort(labels.begin(), labels.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        std::string joined;
        for (const auto& [n, label] : labels) {
            if (!joined.empty()) joined += " · ";
            joined += label + " " + std::to_string(n) + "/" + talents;
            if (joined.size() > 65) { line(joined); joined.clear(); }
        }
        if (!joined.empty()) line(joined);
    }
    DrawLaborNumbers(ui, c, stats.labor);
}

void DrawAptitudes(const CabbirdUiServiceV1* ui, Context& c) {
    const auto line = [&](const std::string& value) { DailyLine(ui, StringView(value)); };
    const auto changed = [&] {
        c.aptitudePage = 0;
        std::scoped_lock lock(c.mutex);
        QueueSettings(c);
    };
    if (JournalVariant(ui, c, c.aptitudeFilter, c.text.Text("apt.special", "All special"))) changed();
    if (HAS_UI_FIELD(ui, input_text) && ui->input_text(ui->user,
        StringView(c.text.Text("factor.search", "Name or ID") + "###skd-apt-query"),
        c.aptitudeQuery.data(), c.aptitudeQuery.size(), 0)) changed();
    if (c.aptitudeQuery[0] && DailyButton(ui, c.text.Text("factor.clear", "Clear search") + "##skd-apt-clear", false)) {
        c.aptitudeQuery.fill(0);
        changed();
    }
    std::map<int, CaptureStats> rows;
    bool ready{};
    {
        std::scoped_lock lock(c.mutex);
        ready = InventoryKnown(c) && SessionReady(c);
        if (ready) for (const auto& [group, counts] : c.community.totals) {
            if (!skd_share::Caught(group.source) ||
                (c.aptitudeFilter < 0 ? group.special == 0 : group.special != c.aptitudeFilter)) continue;
            const auto it = c.speciesNames.find(group.species);
            const std::string_view title = it == c.speciesNames.end() ? std::string_view{} : it->second;
            if (!MatchSpecies(c.aptitudeQuery.data(), title, group.species)) continue;
            auto& row = rows[group.species];
            row.name = title;
            row.Add(counts, group.source == 5);
        }
    }
    if (!ready) return line(c.text.Text("status.login", "Log in and let the inventory load to see your daily journal."));
    if (rows.empty()) return line(c.aptitudeQuery[0] ?
        c.text.Text("apt.no_match", "No matching captures. Clear the search or change the type.") :
        c.text.Text("apt.empty", "No captures of this type recorded today."));
    constexpr std::size_t pageSize = 3;
    if (cabbird::plugins::DrawPageControls(ui, c.text, rows.size(), pageSize, c.aptitudePage)) return;
    std::size_t index{};
    for (const auto& [id, stats] : rows) {
        if (index++ / pageSize != c.aptitudePage) continue;
        const auto title = SpeciesTitle(c, id, stats.name), count = std::to_string(stats.total);
        const std::string_view header[]{title, count};
        ui->separator(ui->user);
        line(c.text.Format("apt.captured", "{0} · {1} confirmed catches", header));
        DrawDistributions(ui, c, stats);
    }
}

struct EncounterStats {
    struct Row {
        std::string name;
        std::array<std::array<int, 5>, 3> special{};
        std::array<int, 3> amounts{}, rounds{};
        int ordinaryDefeats{};
        void Add(int index, int type, int n) {
            amounts[index] += n;
            special[index][type - 1] += n;
        }
    };
    Row all;
    std::array<std::uint64_t, 2> excluded{};
    bool scanned{}, mapComplete{}, onMap{};
    std::optional<std::array<int, 4>> field;
    std::vector<std::array<int, 4>> pairs;
    std::vector<std::array<int, 6>> focus;
    std::map<int, Row> species;
    void Read(const Context& c) {
        scanned = c.community.initialScanDone;
        onMap=c.community.scanningMap!=0;
        mapComplete=c.community.surveyedMaps.contains(c.community.scanningMap);
        excluded = c.community.excludedCounts;
        field = c.community.survey.Stats();
        pairs = c.community.survey.Pairs();
        focus = c.community.survey.Focus();
        for (const auto& [group, counts] : c.community.totals) {
            const auto source = group.source;
            if (!group.special && source != 7) continue;
            const int index = skd_share::EncounterSource(source) ? 0 : skd_share::Caught(source) ? 1 : source == 7 ? 2 : -1;
            if (index < 0) continue;
            auto& row = species[group.species];
            if (auto name = c.speciesNames.find(group.species); name != c.speciesNames.end()) row.name = name->second;
            if (!group.special) {
                all.ordinaryDefeats += counts.amount;
                row.ordinaryDefeats += counts.amount;
                continue;
            }
            if (index == 0) {
                const auto slot = source == 8 ? 0 : source == 9 ? 1 : 2;
                all.rounds[slot] += counts.amount;
                row.rounds[slot] += counts.amount;
            }
            row.Add(index, group.special, counts.amount);
            all.Add(index, group.special, counts.amount);
        }
    }
};

void DrawRoundCounts(const CabbirdUiServiceV1* ui, Context& c, const EncounterStats::Row& row) {
    const auto first = std::to_string(row.rounds[0]), again = std::to_string(row.rounds[1]);
    const auto later = std::to_string(row.rounds[2]), ordinary = std::to_string(row.ordinaryDefeats);
    const auto defeated=std::to_string(row.ordinaryDefeats+row.amounts[2]);
    const auto special=std::to_string(row.amounts[2]);
    const auto stars=std::to_string(row.special[0][3]);
    const std::string_view summary[]{defeated,ordinary,special,stars};
    DailyLine(ui,StringView(c.text.Format("field.defeat_total","Defeats {0} (ordinary {1}, special {2}) · Star sightings {3}",summary)));
    const std::string_view values[]{first, again, later, ordinary};
    DailyLine(ui, StringView(c.text.Format("field.rounds",
        "Initial sightings {0} · confirmed respawns {1} · unknown spawn time {2} · ordinary defeats {3}", values)));
}

void DrawStudySamples(const CabbirdUiServiceV1* ui, const Context& c, const auto& pairs,
                      const auto& focus, const auto& species, std::size_t& page) {
    const auto line = [&](const std::string& value) { DailyLine(ui, StringView(value)); };
    line(c.text.Text("field.windows", "Each sample compares defeats seen in 15 minutes with respawns in the next 15 minutes."));
    constexpr std::array labels{"0", "1–9", "10–49", "50–99", "100–299", "300+"};
    bool any{};
    for (const auto& [band, count, n, total] : pairs) {
        if (!count) continue;
        any = true;
        const auto all = std::to_string(count), positive = std::to_string(n);
        const auto rate = CarrierShare(n, count), amount = std::to_string(total);
        const std::string_view cells[]{labels[band], all, positive, rate, amount};
        line(c.text.Format("field.sample", "{0} defeats · {2}/{1} samples had respawns ({3}) · {4} respawns", cells));
    }
    if (!any) return line(c.text.Text("field.empty", "No complete 30-minute observation yet."));
    ui->separator(ui->user);
    line(c.text.Text("field.rule", "Study rule · at least 10 defeats in the first half, with one species over 50%. Compare that species with other groups in the same band."));
    std::array<int, 6> known{};
    std::size_t rows{};
    for (const auto& item : focus) {
        known[item[1]] += item[3];
        if (item[2]) ++rows;
    }
    if (!rows) return line(c.text.Text("field.no_focus", "No complete sample with a majority species yet."));
    constexpr std::size_t size = 5;
    if (cabbird::plugins::DrawPageControls(ui, c.text, rows, size, page, "skd-study-focus")) return;
    std::size_t i{};
    for (const auto& item : focus) {
        const auto [id, band, n, following, same, seen] = item;
        if (!n || i++ / size != page) continue;
        const auto name = species(id), count = std::to_string(n);
        const auto ratio = [&](int value, int total) {
            if (!total) return c.text.Text("field.insufficient", "No identified respawns");
            const auto a = std::to_string(value), b = std::to_string(total), p = CarrierShare(value, total);
            const std::string_view part[]{a, b, p};
            return c.text.Format("field.share", "{0}/{1} ({2})", part);
        };
        const auto own = ratio(same, following), other = ratio(seen - same, known[band] - following);
        const std::string_view cells[]{name, labels[band], count, own, other};
        line(c.text.Format("field.focus", "{0} · {1} defeats · {2} samples · same-species respawns {3} · comparison {4}", cells));
    }
    const std::array<int, 6>* best{};
    for (const auto& item : focus) {
        const auto [id, band, n, following, same, seen] = item;
        if (!n || !following || !same) continue;
        if (!best || 1LL * same * (*best)[3] > 1LL * (*best)[4] * following) best = &item;
    }
    if (best) {
        const auto [id, band, n, following, same, seen] = *best;
        const auto name = species(id), count = std::to_string(following);
        const auto pct = CarrierShare(same, following);
        const std::string_view cells[]{name, count, pct};
        line(c.text.Format("field.predict",
            "Watch {0} · same species in {2} of {1} observed respawns", cells));
    }

    line(c.text.Text("field.caution", "Includes witnessed overworld deaths regardless of attacker. Timing alone cannot establish a cause."));
}

std::string ClockLabel(int minute) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%02d:%02d", minute / 60, minute % 60);
    return buf;
}

std::string WorldLabel(Context& c, int map) { return special_kibo::MapTitle(c.text, map, false); }

std::string MomentLabel(Context& c, int source, int basis) {
    switch (source) {
    case 5: return c.text.Text("hour.caught", "Caught");
    case 6:
        if (basis == 2) return c.text.Text("hour.estimated", "Estimated hatch");
        if (basis == 1) return c.text.Text("hour.received", "Hatch reward observed");
        return c.text.Text("hour.hatched", "Hatched");
    case 8: return c.text.Text("hour.initial", "Initial scan");
    case 9: return c.text.Text("hour.respawn", "Respawn observed");
    default: return c.text.Text("hour.later", "Seen later · spawn time unknown");
    }
}

void DrawField(const CabbirdUiServiceV1* ui, Context& c, const EncounterStats& stats) {
    const auto line = [&](const std::string& value) { DailyLine(ui, StringView(value)); };
    if (stats.onMap) line(stats.mapComplete
        ? c.text.Text("field.map_done","Map scanned · new sightings count as respawns")
        : c.text.Text("field.map_scanning","First scan · allow five minutes and a complete map scan"));
    DrawRoundCounts(ui, c, stats.all);
    DrawExcludedDeaths(ui, c, stats.excluded);
    if (DailyButton(ui, c.text.Text("hour.today", "Compare today's hours") + "##skd-today-hours", false)) {
        auto& view = c.historyView;
        view.pet = 0;
        view.page = 0;
        view.until.clear();
        view.lastDays = -2;
        view.calendar = view.pickSpecies = false;
        std::scoped_lock lock(c.mutex);
        c.skdPage = 9;
        c.historyDays = -1;
        c.historySection = 7;
        QueueSettings(c);
        return;
    }
    constexpr std::size_t pageSize = 8;
    std::vector<skd_share::Book::Encounter> sightings;
    std::size_t count{};
    {
        std::scoped_lock lock(c.mutex);
        const auto& book = c.community;
        if (!c.waiting && book.wild.size() > book.ignoredWild) {
            count = book.wild.size() - book.ignoredWild;
            c.sightingsPage = (std::min)(c.sightingsPage, (count - 1) / pageSize);
            const auto end = book.wild.size() - c.sightingsPage * pageSize;
            for (auto i = end; i > book.ignoredWild && sightings.size() < pageSize; --i)
                sightings.push_back(book.wild[i - 1]);
        }
    }
    if (count) {
        line(c.text.Text("hour.seen", "First seen · server time, newest first"));
        if (cabbird::plugins::DrawPageControls(ui, c.text, count, pageSize, c.sightingsPage, "skd-encounters")) return;
        for (const auto& e : sightings) {
            const auto it = stats.species.find(e.species);
            const auto name = SpeciesTitle(c, e.species, it == stats.species.end() ? "" : it->second.name);
            line((e.minute < 0 ? std::string("–") : ClockLabel(e.minute)) + " · " +
                WorldLabel(c, skd_share::PublicWorld(static_cast<std::uint32_t>(e.world))) +
                " · " + name + " · " + SpecialTypeText(c.text, e.special) + " · " + MomentLabel(c, e.source, 1));
        }
        ui->separator(ui->user);
    }
    if (!stats.scanned || !stats.field)
        return line(c.text.Text("field.no_scan", "A complete map scan in the overworld starts the observation period."));
    const auto [minutes, deaths, before, after] = *stats.field;
    const auto time = std::to_string(minutes), total = std::to_string(deaths);
    const auto preceding = before < 0 ? c.text.Text("field.no_renewal", "No respawn yet") : std::to_string(before);
    const auto renewed = std::to_string(after);
    const std::string_view summary[]{time, total, preceding, renewed};
    line(c.text.Format("field.watch", "After the first scan · {0} min observed · {1} defeats seen", summary));
    line(c.text.Format("field.timeline", "Defeats before the first respawn · {2} | Respawns after a defeat · {3}", summary));
    ui->separator(ui->user);
    DrawStudySamples(ui, c, stats.pairs, stats.focus, [&](int id) {
        const auto it = stats.species.find(id);
        return SpeciesTitle(c, id, it == stats.species.end() ? "" : it->second.name);
    }, c.fieldPage);
}

std::string EncounterText(Context& c, const EncounterStats::Row& row, const std::string& title) {
    const auto seen = std::to_string(row.amounts[0]), caught = std::to_string(row.amounts[1]);
    const auto defeats = std::to_string(row.amounts[2]);
    const std::string_view args[]{title, seen, caught, defeats};
    return c.text.Format("status.day_totals", "{0} · seen {1} · captured {2} · seen defeated {3}", args);
}

void DrawEncounterRows(const CabbirdUiServiceV1* ui, Context& c, const EncounterStats& stats) {
    if (stats.species.empty()) return;
    const auto changed = [&] {
        c.summaryPage = 0;
        c.focusedSpecies = 0;
        std::scoped_lock lock(c.mutex);
        QueueSettings(c);
    };
    if (HAS_UI_FIELD(ui, input_text) && ui->input_text(ui->user,
        StringView(c.text.Text("summary.search", "Search species or ID") + "###skd-summary-search"),
        c.summaryQuery.data(), c.summaryQuery.size(), 0)) changed();
    JournalRow tools(ui);
    auto action = c.text.Text("summary.sort_count", "Sort by count");
    tools.Next(action, true);
    if (DailyButton(ui, action + "##skd-summary-sort", c.summarySort)) {
        c.summarySort = !c.summarySort;
        changed();
    }
    if (c.summaryQuery[0]) {
        action = c.text.Text("factor.clear", "Clear search");
        tools.Next(action, false);
        if (DailyButton(ui, action + "##skd-summary-clear", false)) {
            c.summaryQuery.fill(0);
            changed();
        }
    }
    // Preserve the responsive paginator and the original row drill-down.
    using Item = decltype(stats.species)::value_type;
    std::vector<const Item*> list;
    list.reserve(stats.species.size());
    for (const auto& item : stats.species) {
        if (!c.summaryQuery[0] || MatchSpecies(c.summaryQuery.data(), item.second.name, item.first))
            list.push_back(&item);
    }
    if (list.empty())
        return DailyLine(ui, StringView(c.text.Text("summary.no_match", "No matching species")));
    if (c.summarySort) {
        const auto count = [](const auto& row) {
            return row.amounts[0] + row.amounts[1] + row.amounts[2] + row.ordinaryDefeats;
        };
        std::stable_sort(list.begin(), list.end(), [&](const Item* a, const Item* b) {
            return count(a->second) > count(b->second);
        });
    }
    float width{}, height{}, unused{}, em{};
    if (HAS_UI_FIELD(ui, get_window_size)) ui->get_window_size(ui->user, &width, &height);
    if (HAS_UI_FIELD(ui, overlay_measure_text))
        ui->overlay_measure_text(ui->user, StringView("Ag"), 0, &unused, &em);
    // Reserve the totals and pagination, then fill tall windows with more
    // species. Keep the former first species on the page after a resize.
    const bool columns = em > 0 && width >= 76 * em && HAS_UI_FIELD(ui, begin_table) &&
        HAS_UI_FIELD(ui, table_next_column) && HAS_UI_FIELD(ui, end_table);
    const auto rows = em > 0 && width >= 32 * em ?
        static_cast<std::size_t>((std::max)(6.f, (height / em - 14.f) / 2.8f)) : 6u;
    const auto pageSize = (std::max)(std::size_t{12}, columns ? 2 * rows : rows);
    if (c.summaryCapacity && c.summaryCapacity != pageSize)
        c.summaryPage = c.summaryPage * c.summaryCapacity / pageSize;
    c.summaryCapacity = pageSize;
    if (cabbird::plugins::DrawPageControls(ui, c.text, list.size(), pageSize, c.summaryPage)) return;
    const bool grid = columns && ui->begin_table(ui->user, StringView("##skd-species"), 2, 0, 0, 0);
    struct EndSpecies {
        const CabbirdUiServiceV1* ui;
        ~EndSpecies() { if (ui) ui->end_table(ui->user); }
    } end{grid ? ui : nullptr};
    const auto first = pageSize * c.summaryPage;
    for (auto index=first; index < (std::min)(first+pageSize, list.size()); ++index) {
        const auto& [id, row] = *list[index];
        if (grid) ui->table_next_column(ui->user);
        const auto title = id ? SpeciesTitle(c, id, row.name) :
            c.text.Text("apt.unidentified", "Species not yet identified");
        const auto focus = id ? id : -1;
        const bool special = row.amounts != std::array<int, 3>{};
        std::string label = special ? EncounterText(c, row, title) : title;
        if (row.ordinaryDefeats) {
            const auto amount = std::to_string(row.ordinaryDefeats);
            const std::string_view args[]{amount};
            label += " · " + c.text.Format("field.ordinary", "Ordinary defeats {0}", args);
        }
        // Ordinary-only rows have no variant breakdown to open.
        if (!special) {
            DailyLine(ui, StringView(label));
            continue;
        }
        JournalRow layout(ui);
        layout.Fits(label, true);
        const bool split = !layout.used || layout.used > layout.width / (grid ? 2.f : 1.f) - 64.0f;
        if (split) DailyLine(ui, StringView(label));
        const auto button = split ? c.text.Text("field.details", "Variant details") : label;
        if (DailyButton(ui, button + "###skd-seen-" + std::to_string(id), c.focusedSpecies == focus))
            c.focusedSpecies = c.focusedSpecies == focus ? 0 : focus;
        if (c.focusedSpecies != focus) continue;
        DrawRoundCounts(ui, c, row);
        for (unsigned i{}; i < 5; ++i) {
            if (!row.special[0][i] && !row.special[1][i] && !row.special[2][i]) continue;
            EncounterStats::Row single;
            single.amounts = {row.special[0][i], row.special[1][i], row.special[2][i]};
            DailyLine(ui, StringView(EncounterText(c, single, SpecialTypeText(c.text, i + 1))));
        }
    }
}
