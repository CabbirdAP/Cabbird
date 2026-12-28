#pragma once

namespace skd_export {

inline std::string CsvCell(std::string_view value) {
    std::string out;
    out.push_back('"');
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
    out += "category,date,time,species_id,name,special,grade,initial_grade,crown,source\n";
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
