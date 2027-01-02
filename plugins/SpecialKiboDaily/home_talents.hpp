#pragma once

// The instance supplies the ID. Localization and descriptions are optional
// metadata and must never decide whether a complete list of IDs is accepted.
struct HomeTalent {
    int id{}, job{}, level{};
    std::string name, effect;
    bool Complete() const {
        return skd_share::TalentId(id) && skd_share::LaborJob(job) && level > 0 &&
               !name.empty() && !effect.empty();
    }
};

std::string TalentLabel(std::string name, int level) {
    if (level <= 0 || name.empty()) return name;
    static constexpr const char* roman[]{"", "I", "II", "III", "IV", "V", "VI", "VII", "VIII", "IX", "X"};
    name += "·";
    name += level <= 10 ? roman[level] : std::to_string(level);
    return name;
}

HomeTalent LookupHomeTalent(rt::Runtime& r, int id) {
    constexpr auto table = "Azur.Gameplay.Table.TDHomeTalentTable";
    constexpr auto type = "Azur.Gameplay.Table.TDHomeTalent";
    const auto* get = r.Method(table, "GetData", type, {"System.Int32", "System.Boolean"}, true);
    bool show{};
    auto* row = r.Invoke(get, nullptr, {&id, &show});
    if (!row || r.Read<int>(row, "rowOffset", "System.Int32") <= 0 ||
        r.PropertyValue<int>(row, "talentId") != id) return {};
    HomeTalent result;
    result.id = id;
    const auto label = [&](const char* field) -> std::string {
        auto* text = r.GetProperty(row, field, "Lens.Gameplay.Modules.BigWorld.Config.LangString");
        return r.ReadString(r.GetProperty(text, "value", "System.String")).value_or("");
    };
    try { result.level = (std::max)(0, r.PropertyValue<int>(row, "talentLevel")); } catch (...) {}
    try { result.job = r.PropertyValue<int>(row, "laborTypeId"); } catch (...) {}
    try { result.name = label("talentName"); } catch (...) {}
    try { result.effect = label("talentDescription"); } catch (...) {}
    return result;
}

bool FillTalentMetadata(CaptureEntry& entry, std::size_t i, const HomeTalent& row) {
    if (!entry.initialSnapshot || i >= entry.talentIds.size() || row.id != entry.talentIds[i] ||
        i >= entry.talentNames.size() || i >= entry.talentDescriptions.size() ||
        i >= entry.talentLevels.size()) return false;
    auto& name = entry.talentNames[i];
    auto& effect = entry.talentDescriptions[i];
    auto& level = entry.talentLevels[i];
    if ((level && row.level && level != row.level) ||
        (!name.empty() && !row.name.empty() && name != TalentLabel(row.name, level)) ||
        (!effect.empty() && !row.effect.empty() && effect != row.effect)) return false;
    bool changed{};
    if (!level && row.level > 0) {
        level = row.level;
        if (!name.empty()) name = TalentLabel(name, level);
        changed = true;
    }
    if (name.empty() && !row.name.empty()) { name = TalentLabel(row.name, level); changed = true; }
    if (effect.empty() && !row.effect.empty()) { effect = row.effect; changed = true; }
    return changed;
}

void SaveHomeTalents(CaptureEntry& entry, std::vector<int> ids, auto&& lookup) {
    if (!entry.initialSnapshot || !entry.talentIds.empty() || ids.empty() || ids.size() > 16 ||
        !std::ranges::all_of(ids, skd_share::TalentId)) return;
    // Keep the original order for local detail. Community bins deduplicate
    // each ID independently in TalentSet.
    entry.talentIds = std::move(ids);
    entry.talentNames.resize(entry.talentIds.size());
    entry.talentDescriptions.resize(entry.talentIds.size());
    entry.talentLevels.resize(entry.talentIds.size());
    for (std::size_t i{}; i < entry.talentIds.size(); ++i) {
        try { FillTalentMetadata(entry, i, lookup(entry.talentIds[i])); } catch (...) {}
    }
}

std::vector<int> ReadTalentIds(rt::Runtime& r,rt::Object* pet) {
    auto* list = r.Ref(pet, "talentIds", "System.Collections.Generic.List<System.UInt32>");
    std::vector<int> ids;
    for (auto* item : r.Items(list, 16u)) {
        if (!item) return {};
        ids.push_back(static_cast<int>(r.Value<std::uint32_t>(item)));
    }
    return ids;
}

void ReadHomeTalents(rt::Runtime& r, rt::Object* pet, CaptureEntry& entry) {
    SaveHomeTalents(entry, ReadTalentIds(r,pet), [&](int id) { return LookupHomeTalent(r, id); });
}

// A comparison ID is for display only. Never assign it to CaptureEntry,
// Book, a saved file or a report. An incomplete table cannot prove uniqueness.
struct HomeCatalog {
    std::map<int, HomeTalent> rows;
    std::vector<int> keys;
    std::size_t next{};
    bool requested{}, started{}, complete{};
    std::map<int, unsigned> retries;
    std::set<int> finished;

    int Compare(const CaptureEntry& entry, std::size_t index) const {
        if (!complete || !entry.talentIds.empty() || index >= entry.talentNames.size() ||
            index >= entry.talentDescriptions.size() || entry.talentNames[index].empty() ||
            entry.talentDescriptions[index].empty()) return 0;
        const auto work = skd_share::LaborSet(entry.laborGrades);
        if (work.empty()) return 0;
        int match{};
        for (const auto& [id, row] : rows) {
            if (row.effect != entry.talentDescriptions[index] ||
                TalentLabel(row.name, row.level) != entry.talentNames[index] ||
                (index < entry.talentLevels.size() && entry.talentLevels[index] &&
                 entry.talentLevels[index] != row.level) ||
                !std::ranges::any_of(work, [&](auto grade) { return grade.first == row.job; })) continue;
            if (match) return 0;
            match = id;
        }
        return match;
    }

    void Queue(const CaptureEntry& entry) {
        if (!entry.initialSnapshot) return;
        for (std::size_t i{}; i < entry.talentIds.size(); ++i) {
            const int id = entry.talentIds[i];
            if (i < entry.talentNames.size() && i < entry.talentDescriptions.size() &&
                i < entry.talentLevels.size() && !finished.contains(id) &&
                (entry.talentNames[i].empty() || entry.talentDescriptions[i].empty() || !entry.talentLevels[i]))
                retries.try_emplace(id, 0);
        }
    }
};

// The same key enumerator as StoryTools. Check the complete row count before
// using an index. No Unity handle or enumerator survives the game callback.
std::vector<int> HomeTalentKeys(rt::Runtime& r) {
    constexpr auto type = "Azur.Gameplay.Table.TDHomeTalentTable";
    bool force{};
    auto* table = r.Invoke(r.Method(type, "GetInstance", type, {"System.Boolean"}, true), nullptr, {&force});
    const auto count = r.PropertyValue<int>(table, "count");
    if (count < 1 || count > 512) return {};
    auto* cursor = r.Invoke(r.Method(r.ClassOf(table), "GetKeysEnumerator", "@value"), table);
    auto* cls = r.ClassOf(cursor);
    const auto* next = r.Method(cls, "MoveNext", "System.Boolean");
    const auto* current = r.Method(cls, "get_Current", "System.Int32");
    const auto* release = r.Method(cls, "Dispose", "System.Void");
    std::set<int> keys;
    try {
        while (r.Value<bool>(r.Invoke(next, cursor))) {
            const int id = r.Value<int>(r.Invoke(current, cursor));
            if (!skd_share::TalentId(id) || !keys.insert(id).second || keys.size() > static_cast<std::size_t>(count)) {
                keys.clear();
                break;
            }
        }
    } catch (...) { keys.clear(); }
    r.Invoke(release, cursor);
    if (keys.size() != static_cast<std::size_t>(count)) return {};
    return {keys.begin(), keys.end()};
}
