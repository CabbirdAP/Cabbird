#pragma once

// Run only on the existing game scan, never in Draw or Worker. Unresolved
// acquisition IDs get at most three attempts. The old-journal comparison is
// built only on demand, spread over scans, and contains game table data only.
void ResolveHomeTalents(Context& c, rt::Runtime& r, const std::string& owner, const std::string& day) {
    auto& catalog = c.homeCatalog;
    bool enumerate{};
    std::set<int> pending;
    constexpr std::size_t batch = 12;
    const auto current = [&] { return !c.waiting && c.account == owner && c.ledger.date == day; };
    {
        std::scoped_lock lock(c.mutex);
        if (!current()) return;
        if (catalog.requested && !catalog.started) {
            catalog.started = true;
            enumerate = true;
        }
        for (const auto& [id, n] : catalog.retries) {
            pending.insert(id);
            if (pending.size() == batch) break;
        }
    }
    if (enumerate) {
        auto keys = HomeTalentKeys(r);
        std::scoped_lock lock(c.mutex);
        catalog.keys = std::move(keys);
        return;
    }
    std::size_t offset{};
    std::vector<int> work;
    {
        std::scoped_lock lock(c.mutex);
        offset = catalog.next;
        const auto end = (std::min)(catalog.keys.size(), offset + batch - pending.size());
        work.assign(catalog.keys.begin() + offset, catalog.keys.begin() + end);
    }
    if (work.empty() && pending.empty()) return;
    std::map<int, HomeTalent> resolved;
    for (auto id : work) resolved.try_emplace(id);
    for (auto id : pending) resolved.try_emplace(id);
    for (auto& [id, row] : resolved) {
        try { row = LookupHomeTalent(r, id); } catch (...) {}
    }
    std::scoped_lock lock(c.mutex);
    if (catalog.next == offset && !work.empty()) {
        for (auto id : work) {
            const auto& row = resolved.at(id);
            if (row.Complete()) catalog.rows.emplace(id, row);
        }
        catalog.next += work.size();
        catalog.complete = catalog.next == catalog.keys.size() && catalog.rows.size() == catalog.keys.size();
    }
    if (!current() || pending.empty()) return;
    bool changed{};
    for (const auto id : pending) {
        auto retry = catalog.retries.find(id);
        if (retry == catalog.retries.end()) continue;
        if (resolved.at(id).Complete()) catalog.retries.erase(retry);
        else if (++retry->second >= 3) {
            catalog.finished.insert(id);
            catalog.retries.erase(retry);
        }
    }
    for (auto* entries : {&c.ledger.captures, &c.normalCaptures, &c.eggCaptures, &c.unknownCaptures}) {
        for (auto& entry : *entries) {
            if (!entry.initialSnapshot) continue;
            for (std::size_t i{}; i < entry.talentIds.size(); ++i) {
                const int id = entry.talentIds[i];
                if (!pending.contains(id) || !FillTalentMetadata(entry, i, resolved.at(id))) continue;
                if (!entry.talentNames[i].empty()) c.talentLabels[id] = entry.talentNames[i];
                changed = true;
            }
        }
    }
    if (changed) {
        ++c.todayRevision;
        SavePlayer(c);
    }
}
