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
    if (first.Empty() && entry.initialGrade.empty() && !entry.currentCrown) return;
    const auto grade = entry.initialGrade.empty() ? c.text.Text("apt.unread", "Unverified") : entry.initialGrade;
    const auto crown = CrownName(c.text, first.crown);
    const std::string_view status[]{grade, crown};
    DailyLine(ui, StringView(c.text.Format("apt.first", "At entry · grade {0} · crown {1}", status)));
    if (first.Complete()) {
        const auto names = StatNames(c.text);
        std::string line;
        for (std::size_t i{}; i < names.size(); ++i) {
            if (!line.empty()) line += " · ";
            const std::string_view args[]{names[i], skd_share::Letters[first.levels[i] - 1]};
            line += c.text.Format("apt.pair", "{0} {1}", args);
        }
        DailyLine(ui, StringView(line));
    }
    if (entry.currentCrown && first.crown != entry.currentCrown) {
        const auto current = CrownName(c.text, entry.currentCrown);
        const std::string_view args[]{current};
        DailyLine(ui, StringView(c.text.Format("apt.latest", "Latest crown · {0}", args)));
    }
}

struct CaptureStats {
    std::string name;
    int total{}, confirmed{};
    std::array<int, 9> grades{};
    std::array<int, 6> crowns{};
    std::array<std::array<int, 9>, 6> axes{};
    void Add(const skd_share::Counts& counts, bool exact) {
        total += counts.amount;
        if (exact) confirmed += counts.amount;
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

void DrawDistributions(const CabbirdUiServiceV1* ui, Context& c, const CaptureStats& stats) {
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
}

void DrawAptitudes(const CabbirdUiServiceV1* ui, Context& c) {
    const auto line = [&](const std::string& value) { DailyLine(ui, StringView(value)); };
    const auto changed = [&] {
        c.aptitudePage = 0;
        std::scoped_lock lock(c.mutex);
        QueueSettings(c);
    };
    for (int type : {-1, 0, 1, 2, 3, 4, 5}) {
        if (type != -1 && HAS_UI_FIELD(ui, same_line)) ui->same_line(ui->user, 0, -1);
        const auto name = type == -1 ? c.text.Text("apt.special", "All special") :
            type == 0 ? c.text.Text("apt.ordinary", "Ordinary") : SpecialTypeText(c.text, type);
        if (DailyButton(ui, name + "###skd-apt-" + std::to_string(type), c.aptitudeFilter == type)) {
            c.aptitudeFilter = type;
            changed();
        }
    }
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
    bool scanned{};
    std::optional<std::array<int, 4>> field;
    std::vector<std::array<int, 4>> pairs;
    std::vector<std::array<int, 6>> focus;
    std::map<int, Row> species;
    void Read(const Context& c) {
        scanned = c.community.initialScanDone;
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
        if (!best || same * (*best)[3] > (*best)[4] * following) best = &item;
    }
    if (best) {
        const auto [id, band, n, following, same, seen] = *best;
        const auto name = species(id), count = std::to_string(n);
        const auto pct = CarrierShare(same, following);
        const std::string_view cells[]{name, count, pct};
        line(c.text.Format("field.predict",
            "Next watch · {0} ({1} samples) · same-species respawns about {2}", cells));
    }
    line(c.text.Text("field.caution", "Includes witnessed overworld deaths regardless of attacker. Timing alone cannot establish a cause."));
}

void DrawField(const CabbirdUiServiceV1* ui, Context& c, const EncounterStats& stats) {
    const auto line = [&](const std::string& value) { DailyLine(ui, StringView(value)); };
    DrawRoundCounts(ui, c, stats.all);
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

void DrawEncounterRows(const CabbirdUiServiceV1* ui, Context& c, const EncounterStats& stats) {
    const auto rowText = [&](const EncounterStats::Row& row, const std::string& title) {
        const auto seen = std::to_string(row.amounts[0]), caught = std::to_string(row.amounts[1]);
        const auto defeats = std::to_string(row.amounts[2]);
        const std::string_view args[]{title, seen, caught, defeats};
        return c.text.Format("status.day_totals", "{0} · seen {1} · captured {2} · seen defeated {3}", args);
    };
    DailyLine(ui, StringView(rowText(stats.all, c.text.Text("field.special", "Overworld · special"))));
    DrawRoundCounts(ui, c, stats.all);
    std::vector<std::string> missing;
    for (const auto& [id, row] : stats.species)
        if (row.amounts[0] > row.amounts[1]) missing.push_back(SpeciesTitle(c, id, row.name));
    if (!missing.empty()) {
        std::string names;
        for (std::size_t i = 0; i < missing.size() && i < 5; ++i) {
            if (!names.empty()) names += " · ";
            names += missing[i];
        }
        if (missing.size() > 5) names += " ...";
        const auto count = std::to_string(missing.size());
        const std::string_view args[]{count, names};
        DailyLine(ui, StringView(c.text.Format("summary.missed",
            "Seen but not obtained today: {0} · {1}", args)));
    }
    if (stats.species.empty()) return;
    const auto lowerAscii = [](std::string value) {
        for (char& ch : value)
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        return value;
    };
    if (HAS_UI_FIELD(ui, input_text) &&
        ui->input_text(ui->user, StringView(c.text.Text("summary.search", "Search species or ID") +
                                            "##skd-summary-search"), c.summaryQuery.data(),
                       c.summaryQuery.size(), 0u))
        c.summaryPage = 0;
    if (HAS_UI_FIELD(ui, input_text) &&
        ui->input_text(ui->user, StringView(c.text.Text("summary.wish_label", "Wishlist names or IDs (comma separated)") +
                                            "##skd-summary-wishlist"), c.wishlistText.data(),
                       c.wishlistText.size(), 0u))
        QueueSettings(c);
    const std::string query = lowerAscii(c.summaryQuery.data());
    std::vector<int> ids;
    ids.reserve(stats.species.size());
    for (const auto& [id, row] : stats.species) {
        if (query.empty() || lowerAscii(SpeciesTitle(c, id, row.name) + " " + std::to_string(id)).find(query) !=
                                 std::string::npos)
            ids.push_back(id);
    }
    if (DailyButton(ui, c.text.Text("summary.sort_count", "Sort by count") + "##skd-summary-sort",
                    c.summarySort != 0))
        c.summarySort = c.summarySort ? 0 : 1;
    if (c.summarySort) {
        const auto score = [](const EncounterStats::Row& row) {
            return row.amounts[0] + row.amounts[1] + row.amounts[2] + row.ordinaryDefeats;
        };
        std::stable_sort(ids.begin(), ids.end(), [&](int a, int b) {
            const auto sa = score(stats.species.at(a)), sb = score(stats.species.at(b));
            return sa != sb ? sa > sb : a < b;
        });
    }
    std::vector<int> wishes;
    std::string wishText(c.wishlistText.data());
    for (const auto [from, to] : {std::pair{"，", ","}, {"、", ","}, {"；", ","}}) {
        for (std::size_t pos; (pos = wishText.find(from)) != std::string::npos;) wishText.replace(pos, std::strlen(from), to);
    }
    for (char& ch : wishText)
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == ';') ch = ',';
    for (std::size_t start = 0; start <= wishText.size();) {
        auto finish = wishText.find(',', start);
        if (finish == std::string::npos) finish = wishText.size();
        const auto token = std::string_view(wishText).substr(start, finish - start);
        if (!token.empty()) {
            bool numeric = true;
            for (const char ch : token) if (ch < '0' || ch > '9') { numeric = false; break; }
            int value{};
            if (numeric) {
                const auto [end, ec] = std::from_chars(token.data(), token.data() + token.size(), value);
                if (ec == std::errc{}) wishes.push_back(value);
            } else {
                const auto wanted = lowerAscii(std::string(token));
                for (const auto& [id, name] : c.speciesNames)
                    if (!name.empty() && lowerAscii(name) == wanted) { wishes.push_back(id); break; }
            }
        }
        if (finish == wishText.size()) break;
        start = finish + 1;
    }
    std::sort(wishes.begin(), wishes.end());
    wishes.erase(std::unique(wishes.begin(), wishes.end()), wishes.end());
    if (!wishes.empty()) {
        DailyLine(ui, StringView(c.text.Text("summary.wish_title", "Wishlist")));
        for (std::size_t i = 0; i < wishes.size() && i < 12; ++i) {
            const int id = wishes[i];
            const auto found = stats.species.find(id);
            std::string name = c.text.Text("apt.unidentified", "Unidentified");
            if (id) {
                const auto number = std::to_string(id);
                const std::string_view numberArgs[]{number};
                name = c.text.Format("apt.unnamed", "Kibo #{0}", numberArgs);
            }
            std::string state = c.text.Text("summary.wish_missing", "not seen today");
            if (found != stats.species.end()) {
                name = SpeciesTitle(c, id, found->second.name);
                if (found->second.amounts[1] > 0) state = c.text.Text("summary.wish_caught", "obtained today");
                else if (found->second.amounts[0] > 0) state = c.text.Text("summary.wish_seen", "seen today");
            }
            const std::string_view args[]{name, state};
            DailyLine(ui, StringView(c.text.Format("summary.wish_line", "{0} · {1}", args)));
        }
        if (wishes.size() > 12) DailyLine(ui, StringView("..."));
    }
    if (ids.empty())
        return DailyLine(ui, StringView(c.text.Text("summary.no_match", "No matching species")));
    constexpr std::size_t pageSize = 12;
    if (cabbird::plugins::DrawPageControls(ui, c.text, ids.size(), pageSize, c.summaryPage,
                                           "skd-summary")) return;
    for (auto pos = c.summaryPage * pageSize; pos < (std::min)(ids.size(), (c.summaryPage + 1) * pageSize); ++pos) {
        const auto id = ids[pos];
        const auto& row = stats.species.at(id);
        const auto title = id ? SpeciesTitle(c, id, row.name) :
            c.text.Text("apt.unidentified", "Species not yet identified");
        const auto focus = id ? id : -1;
        const bool special = row.amounts != std::array<int, 3>{};
        std::string label = special ? rowText(row, title) : title;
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
        const bool split = !layout.used || layout.used > layout.width - 64.0f;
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
            DailyLine(ui, StringView(rowText(single, SpecialTypeText(c.text, i + 1))));
        }
    }
}
