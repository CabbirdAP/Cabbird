// Included by RouteCapture/capture.cpp in the WorkKibo build: the stops of the ticked kibo.
// The spawn points of the ticked work kibo on `map`.
std::vector<std::size_t> WorkSelection(const Context& c, std::int32_t map) {
    std::vector<int> species;
    for (const auto pick : c.settings.workPicks) species.push_back(pick % route_capture::kWorkPickStep);
    std::sort(species.begin(), species.end());
    std::vector<std::size_t> selected;
    const auto& points = c.catalog.Points();
    for (std::size_t index{}; index < points.size(); ++index)
        if (points[index].scene == map && !(c.settings.skipBoss && points[index].kind == azur::kKiboBoss) &&
            std::binary_search(species.begin(), species.end(), points[index].species))
            selected.push_back(index);
    return selected;
}

bool WorkPoints(const Context& c, std::int32_t world) {
    if (!WorkSelection(c, world).empty()) return true;
    return c.settings.dualMap && Transferable(world) &&
           std::any_of(kRotation.begin(), kRotation.end(), [&](auto map) { return !WorkSelection(c, map).empty(); });
}

// The stops of the ticked work kibo: this map, and both with the two-map rotation.
void PlanWork(Context& c) {
    auto& s = c.settings;
    const auto& v = c.shown;
    s.spots.clear();
    if (!v.has_position || !v.world_ready) return;
    std::vector<std::int32_t> maps{v.world};
    if (s.dualMap && Transferable(v.world))
        for (const auto map : kRotation) if (map != v.world) maps.push_back(map);
    for (const auto map : maps) {
        const auto selected = WorkSelection(c, map);
        if (selected.empty()) continue;
        const auto start = map == v.world ? v.position : c.catalog.Points()[selected.front()].position;
        for (const auto index : c.catalog.Route(selected, start)) {
            if (s.spots.size() >= kMaximumSpots) return;
            const auto& p = c.catalog.Points()[index].position;
            s.spots.push_back({map, p.x, p.y, p.z});
        }
    }
}

std::string WorkBlocked(const Context& c) {
    if (c.settings.workPicks.empty()) return c.w.Text("work.none", "▲ Tick the kibo to catch in the Work kibo tab");
    if (!WorkPoints(c, c.shown.world)) return c.w.Text("work.no_points", "▲ The ticked work kibo do not appear on this map");
    return {};
}

const Json& WorkData(const Json& snap) {
    return snap.contains("work") && snap["work"].is_object() ? snap["work"] : Empty();
}

void DrawWorkCounts(Context& c, const Json& snap) {
    const auto& work = WorkData(snap);
    Text(c, c.w.Format("work.counts", "Work kibo: {0} at the mark, {1} below it, {2} released",
        {std::to_string(static_cast<int>(Num(work, "passed"))), std::to_string(static_cast<int>(Num(work, "missed"))),
         std::to_string(static_cast<int>(Num(work, "released")))}));
}
