// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

// Called with the journal lock. Use the ledger's deduplicated encounters,
// including the current day's catch/release history, never the live HUD count.
void ReadMapPage(MapPage& page, const Context& c, std::uint32_t world) {
    if (page.world == world && page.revision == c.todayRevision) return;
    std::map<std::pair<int, int>, unsigned> groups;
    std::size_t total{};
    const auto& log = c.community;
    for (auto i = log.ignoredWild; i < log.wild.size(); ++i) {
        const auto& event = log.wild[i];
        if (static_cast<std::uint32_t>(event.world) != world || event.special < 1 || event.special > 5) continue;
        ++groups[{event.species, event.special}];
        ++total;
    }
    if (page.world != world) page.page = 0;
    page.rows.clear();
    for (const auto& [pair, count] : groups) {
        const auto [species, special] = pair;
        const auto name = c.speciesNames.find(species);
        page.rows.push_back({species, special, name != c.speciesNames.end() ? name->second : std::string{}, count});
    }
    page.total = total;
    page.world = world;
    page.revision = c.todayRevision;
}

// Keep Stop and a way back in view while scrolling. A very short window
// needs the entire child for scrolling, including the action row.
bool PinMapActions(const CabbirdUiServiceV1* ui, Context& c) {
    if (!c.markers.Running() || !HAS_UI_FIELD(ui, overlay_measure_text)) return false;
    float em{}, unused{};
    ui->overlay_measure_text(ui->user, StringView("Ag"), 0, &unused, &em);
    if (em <= 0 || JournalRow(ui).height < 14 * em + 44) return false;
    c.markers.DrawScan(ui, &c.mapPage.settings);
    ui->separator(ui->user);
    return true;
}

void DrawMapPage(const CabbirdUiServiceV1* ui, Context& c, bool pinned) {
    if (c.legacyMarkers) {
        DailyLine(ui, StringView(c.text.Text("map.conflict",
            "The standalone scanner has priority. Disable it and reload Azur Daily, or update an older package.")));
        return;
    }
    if (!c.markers.Running()) {
        DailyLine(ui, StringView(c.text.Text("map.unavailable",
            "Map scan unavailable. Check the game profile and reload Azur Daily")));
        return;
    }
    auto& page = c.mapPage;
    if (!pinned) c.markers.DrawScan(ui, &page.settings);
    c.markers.DrawStatus(ui, page.settings);
    if (page.settings) return c.markers.DrawOptions(ui);
    const auto map = c.markers.Map();
    if (map <= 0) return;
    {
        std::scoped_lock lock(c.mutex);
        if (c.waiting) return;
        ReadMapPage(page, c, static_cast<std::uint32_t>(map));
    }
    ui->separator(ui->user);
    const auto name = special_kibo::MapTitle(c.text, map);
    const auto count = std::to_string(page.total);
    const std::string_view args[]{name, count};
    DailyLine(ui, StringView(c.text.Format("map.today", "{0} · Special Kibos seen today: {1}", args)));
    if (page.rows.empty()) return;

    JournalRow size(ui);
    float em{}, unused{};
    if (HAS_UI_FIELD(ui, overlay_measure_text))
        ui->overlay_measure_text(ui->user, StringView("Ag"), 0, &unused, &em);
    const bool wide = em > 0 && size.width >= 58 * em && HAS_UI_FIELD(ui, begin_table) &&
        HAS_UI_FIELD(ui, table_next_column) && HAS_UI_FIELD(ui, end_table);
    const auto perColumn = em > 0 ? static_cast<std::size_t>((std::max)(5.f, (size.height / em - 9.f) / 1.65f)) : 8u;
    const auto perPage = wide ? 2 * perColumn : perColumn;
    if (page.capacity && page.capacity != perPage) page.page = page.page * page.capacity / perPage;
    page.capacity = perPage;
    if (cabbird::plugins::DrawPageControls(ui, c.text, page.rows.size(), perPage, page.page)) return;
    const bool grid = wide && ui->begin_table(ui->user, StringView("##daily-map-sightings"), 2, 0, 0, 0);
    struct EndTable {
        const CabbirdUiServiceV1* ui;
        ~EndTable() { if (ui) ui->end_table(ui->user); }
    } end{grid ? ui : nullptr};
    const auto first = page.page * perPage;
    const auto last = (std::min)(first + perPage, page.rows.size());
    for (auto i = first; i < last; ++i) {
        if (grid) ui->table_next_column(ui->user);
        const auto& row = page.rows[i];
        const auto species = row.species ? SpeciesTitle(c, row.species, row.name) :
            c.text.Text("apt.unidentified", "Species not yet identified");
        const auto variant = SpecialTypeText(c.text, row.special);
        const auto number = std::to_string(row.count);
        const std::string_view item[]{species, variant, number};
        DailyLine(ui, StringView(c.text.Format("map.row", "{0} · {1} × {2}", item)));
    }
}
