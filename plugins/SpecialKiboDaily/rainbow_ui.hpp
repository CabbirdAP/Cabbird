#pragma once

std::string FactorName(Context& c, const std::optional<int>& id, const std::string& name) {
    if (!id) return c.text.Text("factor.unread", "Unverified");
    if (!*id) return c.text.Text("factor.none", "No rainbow factor");
    if (!name.empty()) return name;
    const auto number = std::to_string(*id);
    const std::string_view values[]{number};
    return c.text.Format("factor.no_name", "Rainbow factor #{0}", values);
}

void DrawFactorDetail(const CabbirdUiServiceV1* ui, Context& c, const CaptureEntry& entry) {
    const auto first = FactorName(c, entry.initialFactor, entry.initialFactorName);
    const std::string_view args[]{first};
    DailyLine(ui, StringView(c.text.Format("factor.first", "Rainbow factor at entry: {0}", args)));
    if (entry.currentFactor != entry.initialFactor) {
        const auto latest = FactorName(c, entry.currentFactor, entry.currentFactorName);
        const std::string_view changed[]{latest};
        DailyLine(ui, StringView(c.text.Format("factor.latest", "Latest reading: {0} · excluded from acquisition totals", changed)));
    }
}

struct FactorGroup {
    int total{}, classified{}, colored{};
    std::map<int, int> carriers;
    void Add(const skd_share::Counts& row) {
        total += row.amount;
        classified += row.classified;
        colored += row.colored;
        for (const auto& [id, count] : row.factors) carriers[id] += count;
    }
};

struct FactorView {
    std::map<int, std::string> species, names;
    std::map<int, FactorGroup> rows;
    FactorGroup all;
    bool ready{};
};

bool MatchSpecies(std::string_view term, std::string_view name, int id) {
    const auto first = term.find_first_not_of(" \t");
    if (first == term.npos) return true;
    term = term.substr(first, term.find_last_not_of(" \t") - first + 1);
    if (std::to_string(id).find(term) != std::string::npos) return true;
    // Player search alias shared by the four JP butterfly species.
    if (term == "\u8774\u8776" && (id == 500043 || id == 500044 || id == 500045 || id == 500185)) return true;
    const auto lower = [](unsigned char ch) { return ch >= 'A' && ch <= 'Z' ? ch + 32 : ch; };
    return std::ranges::search(name, term, [&](char a, char b) { return lower(a) == lower(b); }).begin() != name.end();
}

std::string CarrierShare(std::uint64_t n, std::uint64_t base) {
    if (!base) return "-";
    if (!n) return "0%";
    if (n == base) return "100%";
    const auto tenths = (1000u * n + base / 2) / base;
    if (!tenths) return "<0.1%";
    if (tenths == 1000) return ">99.9%";
    auto value = std::to_string(tenths / 10);
    if (tenths % 10) value += "." + std::to_string(tenths % 10);
    return value + "%";
}

std::string SourceShare(Context& c, std::uint64_t n, std::uint64_t total) {
    const auto count = std::to_string(n);
    if (!total) return count;
    const auto share = CarrierShare(n, total);
    const std::string_view values[]{count, share};
    return c.text.Format("apt.portion", "{0} ({1})", values);
}

FactorView ReadFactors(Context& c) {
    FactorView view;
    std::scoped_lock lock(c.mutex);
    if (!InventoryKnown(c) || !SessionReady(c)) return view;
    view.ready = true;
    const auto matches = [&](int special) {
        return c.factorFilter ? c.factorFilter == special : skd_share::Flash(special);
    };
    for (const auto& entry : c.ledger.captures) {
        if (!matches(entry.special)) continue;
        const auto found = c.community.observations.find(entry.guid);
        if (found == c.community.observations.end()) continue;
        if (!entry.speciesName.empty()) view.species[found->second.group.species] = entry.speciesName;
        if (entry.initialFactor && *entry.initialFactor && !entry.initialFactorName.empty())
            view.names[*entry.initialFactor] = entry.initialFactorName;
    }
    const std::string_view query = c.factorQuery.data();
    for (const auto& [group, count] : c.community.totals) {
        if (!skd_share::Caught(group.source) || !matches(group.special)) continue;
        if (c.factorSpecies && c.factorSpecies != group.species) continue;
        if (const auto name = c.speciesNames.find(group.species); name != c.speciesNames.end() && !name->second.empty())
            view.species[group.species] = name->second;
        if (!query.empty() && !MatchSpecies(query, view.species[group.species], group.species)) continue;
        view.rows[group.species].Add(count);
        view.all.Add(count);
    }
    return view;
}

void DrawFactorBins(const CabbirdUiServiceV1* ui, Context& c, const FactorGroup& group,
                    const std::map<int, std::string>& names) {
    const auto line = [&](const std::string& value) { DailyLine(ui, StringView(value)); };
    if (!group.classified) return;
    const auto colored = std::to_string(group.colored), absent = std::to_string(group.classified - group.colored);
    const std::string_view counts[]{colored, absent};
    line(c.text.Format("factor.present", "{0} with a rainbow factor · {1} without", counts));
    std::vector<std::pair<int, int>> order(group.carriers.begin(), group.carriers.end());
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    for (const auto& [id, amount] : order) {
        const auto it = names.find(id);
        const auto title = FactorName(c, id, it == names.end() ? std::string{} : it->second);
        const auto count = std::to_string(amount);
        const auto coloredShare = CarrierShare(amount, group.colored);
        const auto knownShare = CarrierShare(amount, group.classified);
        const std::string_view args[]{title, count, coloredShare, knownShare};
        line(c.text.Format("factor.carriers", "{0} · {1} carriers · {2} of rainbow carriers · {3} of checked Kibos", args));
    }
}

void DrawRainbow(const CabbirdUiServiceV1* ui, Context& c) {
    const auto line = [&](const std::string& value) { DailyLine(ui, StringView(value)); };
    const auto changed = [&] {
        c.factorPage = 0;
        std::scoped_lock lock(c.mutex);
        QueueSettings(c);
    };
    for (int type : {0, 2, 3, 5}) {
        if (type && HAS_UI_FIELD(ui, same_line)) ui->same_line(ui->user, 0, -1);
        const auto name = type ? SpecialTypeText(c.text, type) : c.text.Text("factor.all", "All flashes");
        if (DailyButton(ui, name + "###skd-factor-" + std::to_string(type), c.factorFilter == type)) {
            c.factorFilter = type;
            changed();
        }
    }
    if (HAS_UI_FIELD(ui, input_text) && ui->input_text(ui->user,
        StringView(c.text.Text("factor.search", "Name or ID") + "###skd-factor-query"),
        c.factorQuery.data(), c.factorQuery.size(), 0)) {
        c.factorSpecies = 0;
        changed();
    }
    if (c.factorSpecies && DailyButton(ui, c.text.Text("factor.restore", "Show all matches") + "##skd-factors-reset", false)) {
        c.factorSpecies = 0;
        changed();
    }
    if (c.factorQuery[0] && DailyButton(ui, c.text.Text("factor.clear", "Clear search") + "##skd-clear-query", false)) {
        c.factorQuery.fill(0);
        c.factorSpecies = 0;
        changed();
    }
    const auto view = ReadFactors(c);
    if (!view.ready) {
        line(c.text.Text("factor.login", "Log in and let the inventory load to see today's factors."));
        return;
    }
    if (view.rows.empty()) {
        line(c.factorQuery[0] || c.factorSpecies ? c.text.Text("factor.no_match", "No matching species. Clear the search or change the flash type.") :
                               c.text.Text("factor.empty", "No matching Flash catches today. Star or Color alone cannot have rainbow factors."));
        return;
    }
    const auto drawGroup = [&](const std::string& name, const FactorGroup& group) {
        const auto total = std::to_string(group.total), known = std::to_string(group.classified);
        const auto missing = std::to_string(group.total - group.classified);
        const std::string_view summary[]{name, total, known, missing};
        line(c.text.Format("factor.coverage", "{0} · {1} captured · {2} checked · {3} unverified", summary));
        DrawFactorBins(ui, c, group, view.names);
    };
    if (view.rows.size() > 1) drawGroup(c.text.Text("factor.total", "All matches"), view.all);
    constexpr std::size_t pageSize = 5;
    if (cabbird::plugins::DrawPageControls(ui, c.text, view.rows.size(), pageSize, c.factorPage)) return;
    std::size_t index{};
    for (const auto& [id, group] : view.rows) {
        if (index++ / pageSize != c.factorPage) continue;
        ui->separator(ui->user);
        const auto it = view.species.find(id);
        const auto name = it == view.species.end() || it->second.empty() ?
            c.text.Text("factor.species_missing", "Species name unavailable") : it->second;
        if (view.rows.size() > 1) {
            const std::string_view args[]{name};
            if (DailyButton(ui, c.text.Format("factor.only", "Only {0}", args) +
                            "###skd-factor-species-" + std::to_string(id), false)) {
                c.factorSpecies = id;
                changed();
                return;
            }
        }
        drawGroup(name, group);
    }
    line(c.text.Text("factor.scope", "Only confirmed catches count. Later changes do not replace the first verified factor."));
}
