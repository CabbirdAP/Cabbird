#pragma once

// The host queues browser launches only on a click. Build destinations from
// the configured origin and closed sets of public filters, never journal text.
std::string SiteLocale(std::string_view locale) {
    if (locale == "zh-TW" || locale == "ja-JP") return std::string(locale);
    return "zh-CN";
}

std::string SummaryUrl(const skd_share::SummaryKey& key, std::string_view locale, std::string_view section = {}) {
    if (!key.Valid() || !skd_share::ValidOrigin(skd_share::Origin) ||
        (!section.empty() && section != "labor" && section != "talents")) return {};
    const auto* path = key.source == 14 ? "/notices" : key.source == 13 ? "/memory" :
        key.source == 12 ? "/draws" : key.source <= -5 ? "/hatch" : "/wild";
    auto url = std::string(skd_share::Origin) + path + "?region=" + key.region + "&lang=" +
        SiteLocale(locale) + "&period=" + std::to_string(key.period);
    if (key.source < 12) url += "&source=" + std::to_string(key.source);
    if (!section.empty()) url += "#" + std::string(section);
    return url;
}

enum class AtlasPage { Kibo, Talent, Job };

std::string AtlasUrl(std::string_view client, std::string_view locale, AtlasPage page, int id) {
    if (!skd_share::KnownClient(client) || !skd_share::ValidOrigin(skd_share::Origin)) return {};
    auto url = std::string(skd_share::Origin) + "/atlas?region=" + std::string(client) +
        "&edition=" + SiteLocale(locale) + "&book=";
    if (page == AtlasPage::Job) {
        constexpr std::array<std::string_view, 12> jobs{
            "", "kindling", "handiwork", "logging", "elemental", "farming",
            "watering", "mining", "", "tending", "", "smithing"};
        if (!skd_share::LaborJob(id)) return {};
        url += "work&list=guide&ref=job-";
        url += jobs[id];
    } else if (page == AtlasPage::Talent && skd_share::TalentId(id)) {
        url += "talent&entry=" + std::to_string(id);
    } else if (page == AtlasPage::Kibo && id > 0 && id <= 999999) {
        url += "kibo&entry=" + std::to_string(id);
    } else return {};
    return url + "#entries";
}

void DrawLaborNumbers(const CabbirdUiServiceV1* ui, Context& c, const skd_share::LaborSummary& rows) {
    for (const auto& [id, stats] : rows) {
        if (!stats.count) continue;
        const auto name = LaborName(c.text, id), n = std::to_string(stats.count);
        const auto lo = std::to_string(stats.minimum), hi = std::to_string(stats.maximum);
        const auto bounds = lo == hi ? lo : lo + "–" + hi;
        char mean[32]{};
        std::snprintf(mean, sizeof(mean), "%.1f", static_cast<double>(stats.sum) / static_cast<double>(stats.count));
        const std::string_view args[]{name, n, mean, bounds};
        DailyLine(ui, StringView(c.text.Format("home.score", "{0} · {1} read · mean {2} · range {3}", args)));
    }
}

void DrawHomeDetail(const CabbirdUiServiceV1* ui, Context& c, const CaptureEntry& entry) {
    const auto line = [&](const std::string& value) { DailyLine(ui, StringView(value)); };
    const auto missing = c.text.Text("apt.unread", "Unverified");
    const auto locale = c.text.Locale();
    std::vector<std::pair<std::string, std::string>> pages;
    const auto page = [&](std::string label, AtlasPage type, int id) {
        const auto url = AtlasUrl(c.client, locale, type, id);
        if (!url.empty() && std::ranges::none_of(pages, [&](const auto& row) { return row.second == url; }))
            pages.emplace_back(std::move(label), url);
    };
    page(c.text.Text("home.species", "Species") + " #" + std::to_string(entry.configId), AtlasPage::Kibo, entry.configId);
    if (entry.initialSnapshot) line(c.text.Text("home.at_entry", "At acquisition · home talent levels and job scores"));
    else if (!entry.talentNames.empty() || !entry.laborGrades.empty())
        line(c.text.Text("home.legacy", "Saved home details · acquisition time unverified"));
    const auto count = (std::max)(entry.talentNames.size(), entry.talentIds.size());
    if (!count) line(c.text.Text("home.missing", "Home talents unread"));
    for (std::size_t i{}; i < count; ++i) {
        auto name = i < entry.talentNames.size() && !entry.talentNames[i].empty() ? entry.talentNames[i] : missing;
        const auto description = i < entry.talentDescriptions.size() ? entry.talentDescriptions[i] : std::string{};
        const bool direct = i < entry.talentIds.size() && skd_share::TalentId(entry.talentIds[i]);
        int id = direct ? entry.talentIds[i] : 0;
        bool pending{};
        if (!direct && !description.empty() && !entry.laborGrades.empty()) {
            std::scoped_lock lock(c.mutex);
            c.homeCatalog.requested = true;
            pending = !c.homeCatalog.started || c.homeCatalog.next < c.homeCatalog.keys.size();
            id = c.homeCatalog.Compare(entry, i);
        }
        if (id) {
            const auto number = std::to_string(id);
            const std::string_view value[]{number};
            const auto ref = direct ? c.text.Format("home.read_id", "Read #{0}", value) :
                c.text.Format("home.match_id", "Table match #{0}", value);
            page(ref, AtlasPage::Talent, id);
            name += " · " + ref;
        } else name += " · " + (pending ? c.text.Text("home.matching", "Checking game table") :
                                            c.text.Text("home.unknown_id", "ID unverified"));
        const std::string_view args[]{name, description.empty() ? std::string_view(missing) : std::string_view(description)};
        line(c.text.Format("detail.talent_line", "Home talent {0} · {1}", args));
    }
    std::string work = c.text.Text("detail.labor", "Job scores ");
    if (entry.laborGrades.empty()) work += missing;
    for (const auto& [id, score] : entry.laborGrades) {
        const auto name = LaborName(c.text, id);
        work += name + " " + std::to_string(score) + "  ";
        page(name, AtlasPage::Job, id);
    }
    line(work);
    if (pages.empty() || !HAS_UI_FIELD(ui, text_link)) return;
    if (c.atlasChoice >= pages.size()) c.atlasChoice = 0;
    if (pages.size() > 1 && HAS_UI_FIELD(ui, combo)) {
        std::vector<CabbirdStringViewV1> choices;
        for (const auto& item : pages) choices.push_back(StringView(item.first));
        if (HAS_UI_FIELD(ui, set_next_item_width)) ui->set_next_item_width(ui->user, -1.0f);
        ui->combo(ui->user, StringView("##skd-home-guide"), choices.data(), choices.size(), &c.atlasChoice);
    } else c.atlasChoice = 0;
    if (c.atlasChoice >= pages.size()) return;
    const auto& [title, url] = pages[c.atlasChoice];
    ui->text_link(ui->user, StringView(c.text.Text("home.guide", "Open guide") + " · " + title), StringView(url));
}
