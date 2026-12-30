#pragma once
// Based on Stars426’s #382. Keep user-entered names literal in spreadsheets.

namespace skd_export {

inline std::string CsvCell(std::string_view value) {
    std::string out;
    out.push_back('"');
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first != value.npos && std::string_view("=+-@").find(value[first]) != value.npos)
        out.push_back('\'');
    for (const char ch : value) {
        if (ch == '"') out.push_back('"');
        if (ch == '\r' || ch == '\n') out.push_back(' ');
        else out.push_back(ch);
    }
    out.push_back('"');
    return out;
}

inline void AddRows(nlohmann::json& out, const Ledger& ledger,
                    const std::vector<CaptureEntry>& normal, const std::vector<CaptureEntry>& eggs,
                    const std::vector<CaptureEntry>& unknown) {
    const auto append = [&](const char* category, const std::vector<CaptureEntry>& entries) {
        for (const auto& entry : entries) {
            out.push_back({
                {"category", category},
                {"date", ledger.date},
                {"time", entry.caughtAt},
                {"speciesId", entry.configId},
                {"name", entry.speciesName.empty() ? entry.name : entry.speciesName},
                {"special", entry.special},
                {"grade", entry.gradeLetter},
                {"initialGrade", entry.initialGrade},
                {"crown", entry.initialAptitude.crown},
                {"source", static_cast<int>(CaptureSource(entry))},
                {"initialLevels", entry.initialAptitude.levels}, {"gradeLevels",entry.gradeLevels},
                {"factors",entry.factorNames}, {"talents",entry.talentNames},{"talentIds",entry.talentIds},
                {"effects",entry.talentDescriptions},
                {"initialSnapshot",entry.initialSnapshot}, {"talentLevels",entry.talentLevels},
                {"laborGrades",entry.laborGrades},
            });
        }
    };
    append("special", ledger.captures);
    append("normal", normal);
    append("egg", eggs);
    append("unknown", unknown);
}

inline std::string TodayJson(const Ledger& ledger, const std::vector<CaptureEntry>& normal,
                             const std::vector<CaptureEntry>& eggs, const std::vector<CaptureEntry>& unknown) {
    nlohmann::json rows = nlohmann::json::array();
    AddRows(rows, ledger, normal, eggs, unknown);
    nlohmann::json document{
        {"format", "kibo-daily-export"},
        {"version", 1},
        {"date", ledger.date},
        {"totalSpecial", ledger.total},
        {"exact", ledger.exact},
        {"defeats", {{"normal", ledger.normalKills}, {"elite", ledger.eliteKills}, {"boss", ledger.bossKills}}},
        {"rows", std::move(rows)},
    };
    return document.dump(1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
}

inline std::string TodayCsv(const Ledger& ledger, const std::vector<CaptureEntry>& normal,
                            const std::vector<CaptureEntry>& eggs, const std::vector<CaptureEntry>& unknown) {
    std::string out = "\xEF\xBB\xBF";
    out += "category,date,time,species_id,name,special,grade,initial_grade,crown,source,initial_levels,grade_levels,factors,talents,effects,initial_snapshot,talent_ids,talent_levels,labor_grades\n";
    const auto append = [&](const char* category, const std::vector<CaptureEntry>& entries) {
        for (const auto& entry : entries) {
            out += category; out.push_back(',');
            out += CsvCell(ledger.date); out.push_back(',');
            out += CsvCell(entry.caughtAt); out.push_back(',');
            out += std::to_string(entry.configId); out.push_back(',');
            out += CsvCell(entry.speciesName.empty() ? entry.name : entry.speciesName); out.push_back(',');
            out += std::to_string(entry.special); out.push_back(',');
            out += CsvCell(entry.gradeLetter); out.push_back(',');
            out += CsvCell(entry.initialGrade); out.push_back(',');
            out += std::to_string(entry.initialAptitude.crown); out.push_back(',');
            out += std::to_string(static_cast<int>(CaptureSource(entry)));
            const auto column = [&](const auto& values) {
                out.push_back(',');
                out += CsvCell(nlohmann::json(values).dump(-1,' ',false,nlohmann::json::error_handler_t::replace));
            };
            column(entry.initialAptitude.levels);
            column(entry.gradeLevels);
            column(entry.factorNames);
            column(entry.talentNames);
            column(entry.talentDescriptions);
            column(entry.initialSnapshot);
            column(entry.talentIds);
            column(entry.talentLevels);
            column(entry.laborGrades);
            out.push_back('\n');
        }
    };
    append("special", ledger.captures);
    append("normal", normal);
    append("egg", eggs);
    append("unknown", unknown);
    return out;
}

} // namespace skd_export
