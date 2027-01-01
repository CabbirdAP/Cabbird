#include "calendar_data.hpp"

#include <cabbird/plugin_support/native_runtime.hpp>

#include <cabbird/sdk/cpp.hpp>
#include <cabbird/sdk/localization.hpp>
#include <cabbird/sdk/services/unity_method_hook.h>

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using cabbird::sdk::Ok;
using cabbird::sdk::StringView;
using cabbird::sdk::Succeeded;

namespace rt {
using Object = cabbird::plugins::native::Object;
using ClassInfo = cabbird::plugins::native::ClassInfo;

class Runtime final : public cabbird::plugins::native::Runtime {
public:
    using Base = cabbird::plugins::native::Runtime;
    using Base::Base;

    [[nodiscard]] ClassInfo* ClassOf(Object* object) const {
        return object ? Api().v1.il2cpp_object_get_class(object) : nullptr;
    }

    [[nodiscard]] std::optional<std::string> ReadString(Object* object) const {
        if (!object || TypeName(object) != "System.String") return std::nullopt;
        return View().ReadString(object);
    }

    Object* GetProperty(Object* object, std::string_view name, std::string_view type) {
        if (!object) throw std::runtime_error("Managed property receiver is null");
        return Invoke(Method(ClassOf(object), "get_" + std::string(name), type), object);
    }

    template <class T>
    T PropertyValue(Object* object, std::string_view name, std::string_view type = cabbird::plugins::native::ScalarName<T>()) {
        return Value<T>(GetProperty(object, name, type), type);
    }
};
}

CabbirdStatusV1 MakeStatus(std::uint32_t code) noexcept {
    return {code, 0u, {nullptr, 0u}};
}

#define HAS_UI_FIELD(table, field) \
    ((table) != nullptr && \
     (table)->struct_size >= offsetof(CabbirdUiServiceV1, field) + sizeof((table)->field) && \
     (table)->field != nullptr)

std::string LocalDate() {
    // Use a 04:00 local-time day boundary: between midnight and 04:00 the
    // statistic still belongs to the previous day.
    SYSTEMTIME now{};
    GetLocalTime(&now);
    if (now.wHour < 4) {
        // Move one calendar day back without adding/subtracting a fixed number
        // of local seconds (that would cross DST transitions incorrectly).
        FILETIME fileTime{};
        if (SystemTimeToFileTime(&now, &fileTime)) {
            ULARGE_INTEGER ticks{};
            ticks.LowPart = fileTime.dwLowDateTime;
            ticks.HighPart = fileTime.dwHighDateTime;
            ticks.QuadPart -= 24ull * 60 * 60 * 10000000ull;
            fileTime.dwLowDateTime = ticks.LowPart;
            fileTime.dwHighDateTime = ticks.HighPart;
            SYSTEMTIME previous{};
            if (FileTimeToSystemTime(&fileTime, &previous)) now = previous;
        }
    }
    char date[32]{};
    std::snprintf(date, sizeof(date), "%04u-%02u-%02u", now.wYear, now.wMonth, now.wDay);
    return date;
}

std::string CalendarDayText(const cabbird::sdk::Localizer& text, const SYSTEMTIME& now) {
    std::string out;
    const auto add = [&](const char* key, const char* fallback) {
        if (!out.empty()) out += " · ";
        out += text.Text(key, fallback);
    };
    struct FixedHoliday { unsigned month, day; const char* key; const char* fallback; };
    static constexpr FixedHoliday kFixed[] = {
        {1, 1, "calendar.fixed.new_year", "New Year's Day"},
        {2, 14, "calendar.fixed.valentine", "Valentine's Day"},
        {3, 8, "calendar.fixed.womens_day", "Women's Day"},
        {3, 12, "calendar.fixed.arbor_day", "Arbor Day"},
        {4, 1, "calendar.fixed.april_fools", "April Fools' Day"},
        {5, 1, "calendar.fixed.labour_day", "Labour Day"},
        {5, 4, "calendar.fixed.youth_day", "Youth Day"},
        {6, 1, "calendar.fixed.childrens_day", "Children's Day"},
        {7, 1, "calendar.fixed.party_day", "CPC Founding Day"},
        {8, 1, "calendar.fixed.army_day", "Army Day"},
        {9, 10, "calendar.fixed.teachers_day", "Teachers' Day"},
        {10, 1, "calendar.fixed.national_day", "National Day"},
        {10, 31, "calendar.fixed.halloween", "Halloween"},
        {12, 24, "calendar.fixed.christmas_eve", "Christmas Eve"},
        {12, 25, "calendar.fixed.christmas", "Christmas Day"},
    };
    for (const auto& holiday : kFixed)
        if (holiday.month == now.wMonth && holiday.day == now.wDay) add(holiday.key, holiday.fallback);
    if (now.wYear >= 1900 && now.wYear <= 2099) {
        const auto& festivals = skd_calendar::kLunarFestivalMD[now.wYear - 1900];
        for (std::size_t i = 0; i < 9; ++i) {
            const unsigned value = festivals[i];
            if ((value >> 8) == now.wMonth && (value & 0xffu) == now.wDay)
                add(skd_calendar::kLunarFestivalKeys[i], skd_calendar::kLunarFestivalFallback[i]);
        }
    }
    if (now.wYear >= 1900 && now.wYear <= 2100) {
        const auto& days = skd_calendar::kSolarTermDays[now.wYear - 1900];
        for (std::size_t i = 0; i < 24; ++i) {
            if ((i / 2 + 1) == now.wMonth && days[i] == now.wDay) {
                add(skd_calendar::kSolarTermKeys[i], skd_calendar::kSolarTermFallback[i]);
                break;
            }
        }
    }
    return out;
}

// The ledger only counts newly seen PetData guids whose special enum is non-zero.
// It is written as plain text in the plugin directory so it survives reloads and
// game restarts without depending on another config schema.
struct CaptureEntry {
    std::uint64_t guid{};
    std::int32_t configId{};
    std::uint32_t special{};
    std::int32_t lv{};
    std::uint32_t exp{}, rank{}, favorLv{}, favorVal{}, grade{};
    std::string gradeLetter;
    std::string caughtAt, name, desc;
    struct SixStat { float base{}, extra{}; };
    std::array<SixStat, 6> six{};
    bool hasSix{};
    std::uint32_t speed{};
    std::uint32_t catchItem{}, catchLevel{};
    bool catchSourceKnown{};
    float baseSpeed{};
    std::int32_t height{};
    std::int32_t bodyType{};
    std::int32_t petStage{};
    std::vector<std::int32_t> races;
    std::vector<std::int32_t> elements;
    std::vector<std::string> raceNames;
    std::vector<std::string> elementNames;
    std::vector<std::string> factorNames;
    std::vector<char> factorInnate;
    std::vector<std::string> talentNames;
    std::vector<std::string> talentDescriptions;
    std::array<std::int32_t, 6> gradeLevels{};
    std::vector<std::pair<std::int32_t, std::int32_t>> laborGrades;
};
struct Ledger {
    bool baseline{};
    std::string date;
    std::uint64_t total{};
    // Index = PetSpecialType - 1: 1 异色, 2 闪光, 3 异色闪光, 4 星彩, 5 星彩闪光.
    std::array<std::uint64_t, 5> exact{};
    std::uint64_t normalKills{}, eliteKills{}, bossKills{};
    std::set<std::uint64_t> seen;
    std::vector<CaptureEntry> captures;
};

struct Context {
    explicit Context(const CabbirdHostApiV1* host) : text(host) {}

    cabbird::sdk::Localizer text;
    const CabbirdCoreServiceV1* core{};
    const CabbirdUiServiceV1* ui{};
    const CabbirdWindowServiceV1* windows{};
    const CabbirdIl2CppServiceV2* il2cpp{};
    const CabbirdUnityMethodHookServiceV2* hooks{};
    CabbirdUnityMethodHookInfoV1 deathHookInfo{sizeof(CabbirdUnityMethodHookInfoV1)};
    std::uintptr_t deathPassthrough{};
    CabbirdUnityMethodHookInfoV1 dyingHookInfo{sizeof(CabbirdUnityMethodHookInfoV1)};
    std::uintptr_t dyingPassthrough{};
    std::uint64_t nextDeathHookTry{};
    inline static std::atomic<Context*> active{};
    CabbirdGenerationHandleV1 window{};
    std::atomic<bool> running{};
    std::mutex mutex;
    std::mutex ioMutex;
    std::uint64_t revision{};
    Ledger ledger;
    bool waiting{true};
    std::uint64_t baselineCount{};
    std::set<std::uint64_t> killedUnits;
int skdPage{};  // 0 = today summary, 1 = today's captured special details
std::uint64_t selectedCapture{};
std::vector<CaptureEntry> normalCaptures;
std::vector<CaptureEntry> eggCaptures;
std::set<std::uint64_t> normalSeen;
bool normalBaseline{};
std::uint64_t selectedNormal{};
std::uint64_t selectedEgg{};
std::int32_t selectedLabor{};
    std::filesystem::path statePath;
    std::chrono::steady_clock::time_point nextPoll{};
};

void WriteLedgerFile(const std::filesystem::path& statePath, const Ledger& ledger) noexcept {
    try {
        if (statePath.empty()) return;
        std::ofstream out(statePath, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out << "SKD4 " << ledger.date << " " << ledger.total;
        for (const auto count : ledger.exact) out << " " << count;
        out << " " << ledger.normalKills << " " << ledger.eliteKills << " " << ledger.bossKills
            << " " << ledger.seen.size() << "\n";
        for (const auto guid : ledger.seen) out << guid << "\n";
        for (const auto& entry : ledger.captures) {
            out << "CAPTURE\t" << entry.guid << "\t" << entry.configId << "\t" << entry.special << "\t"
                << entry.caughtAt << "\t" << entry.lv << "\t" << entry.exp << "\t" << entry.rank << "\t"
                << entry.favorLv << "\t" << entry.favorVal << "\t" << entry.grade << "\t"
                << entry.name << "\t" << entry.desc << "\t"
                << (entry.catchSourceKnown ? (entry.catchLevel == 0 ? "egg" : "wild") : "unknown") << "\n";
        }
    } catch (...) {}
}

void SaveLedger(Context& c) noexcept {
    try {
        std::scoped_lock io(c.ioMutex);
        Ledger snapshot;
        {
            std::scoped_lock lock(c.mutex);
            snapshot = c.ledger;
        }
        WriteLedgerFile(c.statePath, snapshot);
    } catch (...) {}
}

bool LoadLedger(Context& c) noexcept {
    try {
        std::ifstream in(c.statePath, std::ios::binary);
        if (!in) return false;
        std::string magic, date;
        std::uint64_t total{};
        std::array<std::uint64_t, 5> exact{};
        std::uint64_t normalKills{}, eliteKills{}, bossKills{};
        std::size_t count{};
        if (!(in >> magic >> date >> total)) return false;
        if (magic == "SKD4") {
            for (auto& value : exact) if (!(in >> value)) return false;
            if (!(in >> normalKills >> eliteKills >> bossKills)) return false;
            if (!(in >> count)) return false;
        } else if (magic == "SKD3") {
            for (auto& value : exact) if (!(in >> value)) return false;
            if (!(in >> normalKills >> bossKills)) return false;
            if (!(in >> count)) return false;
        } else if (magic == "SKD2") {
            for (auto& value : exact) if (!(in >> value)) return false;
            if (!(in >> count)) return false;
        } else if (magic == "SKD1") {
            // The old format only had overlapping aggregates; keep its total and seen guids,
            // but the exact five-way breakdown starts from zero.
            std::uint64_t oldColor{}, oldStar{}, oldFlash{};
            if (!(in >> oldColor >> oldStar >> oldFlash >> count)) return false;
        } else return false;
        std::set<std::uint64_t> seen;
        for (std::size_t i{}; i < count; ++i) {
            std::uint64_t guid{};
            if (!(in >> guid)) return false;
            seen.insert(guid);
        }
        std::vector<CaptureEntry> captures;
        {
            std::string line;
            std::getline(in, line);
            while (std::getline(in, line)) {
                if (line.rfind("CAPTURE\t", 0) != 0) continue;
                std::vector<std::string> fields;
                std::size_t begin = 8;
                while (begin <= line.size()) {
                    auto end = line.find('\t', begin);
                    if (end == std::string::npos) end = line.size();
                    fields.push_back(line.substr(begin, end - begin));
                    if (end == line.size()) break;
                    begin = end + 1;
                }
                if (fields.size() != 12 && fields.size() != 13) continue;
                try {
                    CaptureEntry entry{};
                    entry.guid = std::stoull(fields[0]);
                    entry.configId = std::stoi(fields[1]);
                    entry.special = static_cast<std::uint32_t>(std::stoul(fields[2]));
                    entry.caughtAt = fields[3];
                    entry.lv = std::stoi(fields[4]);
                    entry.exp = static_cast<std::uint32_t>(std::stoul(fields[5]));
                    entry.rank = static_cast<std::uint32_t>(std::stoul(fields[6]));
                    entry.favorLv = static_cast<std::uint32_t>(std::stoul(fields[7]));
                    entry.favorVal = static_cast<std::uint32_t>(std::stoul(fields[8]));
                    entry.grade = static_cast<std::uint32_t>(std::stoul(fields[9]));
                    entry.name = fields[10];
                    entry.desc = fields[11];
                    if (fields.size() == 13) {
                        if (fields[12] == "egg") {
                            entry.catchLevel = 0;
                            entry.catchSourceKnown = true;
                        } else if (fields[12] == "wild") {
                            entry.catchLevel = 1;
                            entry.catchSourceKnown = true;
                        }
                    }
                    captures.push_back(std::move(entry));
                } catch (...) {}
            }
        }
        c.ledger.baseline = true;
        c.ledger.date = std::move(date);
        c.ledger.total = total;
        c.ledger.exact = exact;
        c.ledger.normalKills = normalKills;
        c.ledger.eliteKills = eliteKills;
        c.ledger.bossKills = bossKills;
        c.ledger.seen = std::move(seen);
        c.ledger.captures = std::move(captures);
        c.baselineCount = c.ledger.seen.size();
        return true;
} catch (...) { return false; }
}

std::filesystem::path NormalCapturePath(const Context& c) {
    return c.statePath.parent_path() / "normal-captures.tsv";
}

void WriteNormalCapturesFile(const std::filesystem::path& path, const std::vector<CaptureEntry>& entries) noexcept {
    try {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out << "SKN1\n";
        for (const auto& entry : entries)
            out << "NCAP\t" << entry.guid << '\t' << entry.configId << '\t' << entry.lv << '\t'
                << entry.exp << '\t' << entry.rank << '\t' << entry.favorLv << '\t'
                << entry.favorVal << '\t' << entry.grade << '\t' << entry.caughtAt << '\t'
                << entry.name << '\t' << entry.desc << '\n';
    } catch (...) {}
}

void SaveNormalCaptures(Context& c) noexcept {
    try {
        std::scoped_lock io(c.ioMutex);
        std::vector<CaptureEntry> snapshot;
        {
            std::scoped_lock lock(c.mutex);
            snapshot = c.normalCaptures;
        }
        WriteNormalCapturesFile(NormalCapturePath(c), snapshot);
    } catch (...) {}
}

void LoadNormalCaptures(Context& c) noexcept {
    try {
        std::ifstream in(NormalCapturePath(c), std::ios::binary);
        if (!in) return;
        std::string magic;
        if (!std::getline(in, magic) || magic != "SKN1") return;
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("NCAP\t", 0) != 0) continue;
            std::vector<std::string> fields;
            std::size_t begin = 5;
            while (begin <= line.size()) {
                auto end = line.find('\t', begin);
                if (end == std::string::npos) end = line.size();
                fields.push_back(line.substr(begin, end - begin));
                if (end == line.size()) break;
                begin = end + 1;
            }
            if (fields.size() < 11) continue;
            try {
                CaptureEntry entry{};
                entry.guid = std::stoull(fields[0]);
                entry.configId = std::stoi(fields[1]);
                entry.lv = std::stoi(fields[2]);
                entry.exp = static_cast<std::uint32_t>(std::stoul(fields[3]));
                entry.rank = static_cast<std::uint32_t>(std::stoul(fields[4]));
                entry.favorLv = static_cast<std::uint32_t>(std::stoul(fields[5]));
                entry.favorVal = static_cast<std::uint32_t>(std::stoul(fields[6]));
                entry.grade = static_cast<std::uint32_t>(std::stoul(fields[7]));
                entry.caughtAt = fields[8];
                entry.name = fields[9];
                entry.desc = fields[10];
                c.normalCaptures.push_back(std::move(entry));
            } catch (...) {}
        }
    } catch (...) {}
}


std::filesystem::path EggCapturePath(const Context& c) {
    return c.statePath.parent_path() / "egg-captures.tsv";
}

void WriteEggCapturesFile(const std::filesystem::path& path, const std::vector<CaptureEntry>& entries) noexcept {
    try {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out << "SKE1\n";
        for (const auto& entry : entries)
            out << "ECAP\t" << entry.guid << '\t' << entry.configId << '\t' << entry.lv << '\t'
                << entry.exp << '\t' << entry.rank << '\t' << entry.favorLv << '\t'
                << entry.favorVal << '\t' << entry.grade << '\t' << entry.caughtAt << '\t'
                << entry.name << '\t' << entry.desc << '\n';
    } catch (...) {}
}

void SaveEggCaptures(Context& c) noexcept {
    try {
        std::scoped_lock io(c.ioMutex);
        std::vector<CaptureEntry> snapshot;
        {
            std::scoped_lock lock(c.mutex);
            snapshot = c.eggCaptures;
        }
        WriteEggCapturesFile(EggCapturePath(c), snapshot);
    } catch (...) {}
}

void LoadEggCaptures(Context& c) noexcept {
    try {
        std::ifstream in(EggCapturePath(c), std::ios::binary);
        if (!in) return;
        std::string magic;
        if (!std::getline(in, magic) || magic != "SKE1") return;
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("ECAP\t", 0) != 0) continue;
            std::vector<std::string> fields;
            std::size_t begin = 5;
            while (begin <= line.size()) {
                auto end = line.find('\t', begin);
                if (end == std::string::npos) end = line.size();
                fields.push_back(line.substr(begin, end - begin));
                if (end == line.size()) break;
                begin = end + 1;
            }
            if (fields.size() < 11) continue;
            try {
                CaptureEntry entry{};
                entry.guid = std::stoull(fields[0]);
                entry.configId = std::stoi(fields[1]);
                entry.lv = std::stoi(fields[2]);
                entry.exp = static_cast<std::uint32_t>(std::stoul(fields[3]));
                entry.rank = static_cast<std::uint32_t>(std::stoul(fields[4]));
                entry.favorLv = static_cast<std::uint32_t>(std::stoul(fields[5]));
                entry.favorVal = static_cast<std::uint32_t>(std::stoul(fields[6]));
                entry.grade = static_cast<std::uint32_t>(std::stoul(fields[7]));
                entry.caughtAt = fields[8];
                entry.name = fields[9];
                entry.desc = fields[10];
                c.eggCaptures.push_back(std::move(entry));
            } catch (...) {}
        }
    } catch (...) {}
}

bool CalculateSixStats(rt::Runtime& r, rt::Object* pet, CaptureEntry& entry) noexcept {
    try {
        auto* context = r.Invoke(r.Method("Lens.Gameplay.UI.PetAttrCalcContext", "Create",
            "Lens.Gameplay.UI.PetAttrCalcContext", {"Lens.Gameplay.UI.PetData"}, true), nullptr, {pet});
        if (!context) return false;
        int level = r.Read<std::int32_t>(pet, "lv", "System.Int32");
        int configId = r.Read<std::int32_t>(pet, "configId", "System.Int32");
        auto setInt = [&](rt::Object* object, const char* name, int value) {
            if (auto* field = r.TryField(r.ClassOf(object), name, "System.Int32"))
                r.Api().il2cpp_field_set_value(object, field, &value);
        };
        setInt(context, "lv", level);
        setInt(context, "configId", configId);
        if (auto* field = r.TryField(r.ClassOf(context), "isKiboArena", "System.Boolean")) {
            bool arena = false;
            r.Api().il2cpp_field_set_value(context, field, &arena);
        }
        bool arena = false;
        auto* getBase = r.TryMethod("Azur.Gameplay.Table.TDTemplateValueTable", "GetPetConfigAtt",
            "@ref", {"System.Int32", "System.Int32", "System.Boolean"}, true);
        auto* base = getBase ? r.Invoke(getBase, nullptr, {&configId, &level, &arena}) : nullptr;
        if (!base) return false;
        constexpr auto contextType = "Lens.Gameplay.UI.PetAttrCalcContext";
        constexpr auto contributionType = "Lens.Gameplay.UI.PetAttrContributions";
        constexpr auto dictionaryType =
            "System.Collections.Generic.Dictionary<System.Int32,Lens.Gameplay.Modules.BigWorld.AttrInfo>";
        auto* nonGene = r.New("Lens.Gameplay.UI.PetAttrContributions");
        auto* geneOnly = r.New("Lens.Gameplay.UI.PetAttrContributions");
        auto* total = r.New("Lens.Gameplay.UI.PetAttrContributions");
        auto* addBase = r.TryMethod(r.ClassOf(nonGene), "AddBase", "System.Void",
            {"System.Int32", "System.Single"});
        if (!addBase) return false;
        static constexpr std::array<int, 6> sixIds{5, 1, 3, 7, 230, 229};
        auto* getItem = r.TryMethod(r.ClassOf(base), "get_Item", "System.Single", {"System.Int32"});
        if (!getItem) return false;
        for (auto* key : r.Keys(base)) {
            if (!key) continue;
            int id = r.Value<std::int32_t>(key);
            if (std::find(sixIds.begin(), sixIds.end(), id) != sixIds.end()) continue;
            auto* boxed = r.Invoke(getItem, base, {&id});
            float value = r.Value<float>(boxed);
            r.Invoke(addBase, nonGene, {&id, &value});
            r.Invoke(addBase, total, {&id, &value});
        }
        auto attrs = [&](rt::Object* contribution) -> rt::Object* {
            try { if (auto* value = r.GetProperty(contribution, "Attrs", "@ref")) return value; } catch (...) {}
            try { return r.Ref(contribution, "Attrs"); } catch (...) { return nullptr; }
        };
        for (const char* name : {"PetBaseAttrProvider", "PetCatalogAttrProvider", "PetStarSoulAttrProvider", "PetGeneAttrProvider"}) {
            auto* provider = r.New(std::string("Lens.Gameplay.UI.") + name);
            auto* individual = std::string_view(name) == "PetGeneAttrProvider" ? geneOnly : nonGene;
            auto* calculate = r.TryMethod(r.ClassOf(provider), "Calculate", "System.Void",
                {contextType, dictionaryType, contributionType});
            if (!calculate) return false;
            for (auto* contribution : {individual, total}) {
                auto* contributions = attrs(contribution);
                if (!contributions) return false;
                r.Invoke(calculate, provider, {context, contributions, contribution});
            }
        }
        auto* result = attrs(total);
        if (!result) return false;
        auto* getAttr = r.TryMethod(r.ClassOf(result), "get_Item",
            "Lens.Gameplay.Modules.BigWorld.AttrInfo", {"System.Int32"});
        if (!getAttr) return false;
        for (std::size_t i = 0; i < sixIds.size(); ++i) {
            int key = sixIds[i];
            auto* info = r.Invoke(getAttr, result, {&key});
            if (!info) return false;
            entry.six[i].base = r.Read<float>(info, "baseValue", "System.Single");
            entry.six[i].extra = r.Read<float>(info, "extraValue", "System.Single");
        }
        try {
            int speedKey = 35;
            auto* info = r.Invoke(getAttr, result, {&speedKey});
            if (info) entry.baseSpeed = r.Read<float>(info, "baseValue", "System.Single")
                + r.Read<float>(info, "extraValue", "System.Single");
        } catch (...) {}
        entry.hasSix = true;
        return true;
    } catch (...) { return false; }
}

bool ReadSixStats(rt::Runtime& r, rt::Object* pet, CaptureEntry& entry) noexcept {
    try {
        constexpr auto dictionaryType =
            "System.Collections.Generic.Dictionary<System.Int32,Lens.Gameplay.Modules.BigWorld.AttrInfo>";
        auto* dictionary = r.Read<rt::Object*>(pet, "attrDict", dictionaryType);
        if (!dictionary) return false;
        auto* getItem = r.TryMethod(r.ClassOf(dictionary), "get_Item",
            "Lens.Gameplay.Modules.BigWorld.AttrInfo", {"System.Int32"});
        if (!getItem) return false;
        static constexpr std::array<int, 6> keys{5, 1, 3, 7, 230, 229};
        for (std::size_t i = 0; i < keys.size(); ++i) {
            int key = keys[i];
            auto* info = r.Invoke(getItem, dictionary, {&key});
            if (!info) return false;
            entry.six[i].base = r.Read<float>(info, "baseValue", "System.Single");
            entry.six[i].extra = r.Read<float>(info, "extraValue", "System.Single");
        }
        entry.hasSix = true;
        return true;
    } catch (...) {}
    return CalculateSixStats(r, pet, entry);
}

std::string ReadPetGradeLetter(rt::Runtime& r, std::uint64_t guid) noexcept {
    try {
        auto* getPm = r.TryMethod("Lens.Gameplay.Modules.Azur.AzurWorld", "get_playerMgr",
            "Azur.Gameplay.PlayerModule.PlayerManager", {}, true);
        auto* pm = getPm ? r.Invoke(getPm) : nullptr;
        auto* getMp = pm ? r.TryMethod(r.ClassOf(pm), "get_myPlayerData", "Azur.Gameplay.PlayerModule.MyPlayerData") : nullptr;
        auto* mp = getMp ? r.Invoke(getMp, pm) : nullptr;
        auto* getPd = mp ? r.TryMethod(r.ClassOf(mp), "get_petData", "Lens.Gameplay.UI.PetStore") : nullptr;
        auto* store = getPd ? r.Invoke(getPd, mp) : nullptr;
        if (!store) return {};
        auto* method = r.Api().v1.il2cpp_class_get_method_from_name(r.ClassOf(store), "GetPetGradeNew", 1);
        if (!method) return {};
        std::uint64_t id = guid;
        auto* result = r.Invoke(method, store, {&id});
        if (!result) return {};
        const int rank = r.Read<std::int32_t>(result, "Item2", "System.Int32");
        static constexpr std::array<const char*, 9> letters{"F", "E", "D", "C", "B", "A", "S", "SS", "SSS"};
        if (rank < 1 || rank > 9) return {};
        return letters[rank - 1];
    } catch (...) { return {}; }
}

std::string GradePrefix(const CaptureEntry& entry) {
    return entry.gradeLetter.empty() ? std::string{} : entry.gradeLetter + " ";
}

void ReadPetExtras(rt::Runtime& r, rt::Object* pet, CaptureEntry& entry) noexcept {
    try {
        entry.races.clear();
        entry.elements.clear();
        entry.raceNames.clear();
        entry.elementNames.clear();
        entry.factorNames.clear();
        entry.factorInnate.clear();
        entry.talentNames.clear();
        entry.talentDescriptions.clear();
        entry.gradeLetter.clear();
        entry.gradeLevels.fill(0);
        std::vector<int> innateFactorIds;
        try {
            auto* getData = r.TryMethod("Azur.Gameplay.Table.TDPetTable", "GetData",
                "Azur.Gameplay.Table.TDPet", {"System.Int32", "System.Boolean"}, true);
            int config = entry.configId;
            bool show = false;
            auto* row = getData ? r.Invoke(getData, nullptr, {&config, &show}) : nullptr;
            auto* getter = row ? r.Api().v1.il2cpp_class_get_method_from_name(
                r.ClassOf(row), "get_petTalentDna", 0) : nullptr;
            auto* values = getter ? r.Invoke(getter, row) : nullptr;
            for (auto* item : r.Items(values, 16u))
                if (item) innateFactorIds.push_back(r.Value<std::int32_t>(item));
        } catch (...) {}
        try { entry.catchItem = r.Read<std::uint32_t>(pet, "catchItem", "System.UInt32"); } catch (...) {}
        try {
            entry.catchLevel = r.Read<std::uint32_t>(pet, "catchLevel", "System.UInt32");
            entry.catchSourceKnown = true;
        } catch (...) {}
        entry.laborGrades.clear();
        try { entry.speed = r.Read<std::uint32_t>(pet, "speed", "System.UInt32"); } catch (...) {}
        try {
            auto* dictionary = r.Read<rt::Object*>(pet, "attrDict",
                "System.Collections.Generic.Dictionary<System.Int32,Lens.Gameplay.Modules.BigWorld.AttrInfo>");
            auto* getItem = dictionary ? r.TryMethod(r.ClassOf(dictionary), "get_Item",
                "Lens.Gameplay.Modules.BigWorld.AttrInfo", {"System.Int32"}) : nullptr;
            int key = 35;
            auto* info = getItem ? r.Invoke(getItem, dictionary, {&key}) : nullptr;
            if (info) {
                float b = r.Read<float>(info, "baseValue", "System.Single");
                float e = r.Read<float>(info, "extraValue", "System.Single");
                entry.baseSpeed = b + e;
            }
        } catch (...) {}
        try {
            auto* list = r.Ref(pet, "geneInfos");
            auto* tableClass = r.Class("Azur.Gameplay.Table.TDPetDnaTable");
            auto* getData = tableClass ? r.Api().v1.il2cpp_class_get_method_from_name(
                tableClass, "GetData", 2) : nullptr;
            for (auto* item : r.Items(list, 16u)) {
                if (!item) continue;
                std::uint32_t geneId{};
                if (auto* field = r.Api().v1.il2cpp_class_get_field_from_name(
                        r.ClassOf(item), "geneId"))
                    r.Api().v1.il2cpp_field_get_value(item, field, &geneId);
                if (!geneId || !getData) continue;
                int key = static_cast<int>(geneId);
                bool show = false;
                auto* row = r.Invoke(getData, nullptr, {&key, &show});
                if (!row) continue;
                auto* getter = r.Api().v1.il2cpp_class_get_method_from_name(
                    r.ClassOf(row), "get_name", 0);
                auto* text = getter ? r.Invoke(getter, row) : nullptr;
                std::string name;
                if (text && r.TypeName(text) == "System.String") {
                    name = r.ReadString(text).value_or("");
 } else if (text) {
 auto* getValue = r.TryMethod(r.ClassOf(text), "get_value", "System.String");
 auto* display = getValue ? r.Invoke(getValue, text) : nullptr;
 if (display) name = r.ReadString(display).value_or("");
 }
                if (!name.empty()) {
                    entry.factorInnate.push_back(
                        std::find(innateFactorIds.begin(), innateFactorIds.end(),
                            static_cast<int>(geneId)) != innateFactorIds.end());
                    entry.factorNames.push_back(std::move(name));
                }
            }
        } catch (...) {}
        try {
            auto* getData = r.TryMethod("Azur.Gameplay.Table.TDPetTable", "GetData",
                "Azur.Gameplay.Table.TDPet", {"System.Int32", "System.Boolean"}, true);
            bool show = false;
            int config = entry.configId;
            auto* row = getData ? r.Invoke(getData, nullptr, {&config, &show}) : nullptr;
            if (row) {
                auto readInt = [&](const char* method, int& value) {
                    auto* call = r.TryMethod(r.ClassOf(row), method, "System.Int32");
                    if (!call) return;
                    auto* boxed = r.Invoke(call, row);
                    if (boxed) value = r.Value<std::int32_t>(boxed);
                };
                readInt("get_size", entry.height);
                readInt("get_bodyType", entry.bodyType);
                readInt("get_petStage", entry.petStage);
                auto readIntList = [&](const char* method, std::vector<std::int32_t>& list) {
                    auto* call = r.TryMethod(r.ClassOf(row), method, "@ref");
                    auto* values = call ? r.Invoke(call, row) : nullptr;
                    if (!values) return;
                    for (auto* item : r.Items(values, 16u))
                        if (item) list.push_back(r.Value<std::int32_t>(item));
                };
                readIntList("get_race", entry.races);
                readIntList("get_element", entry.elements);
                auto lookupName = [&](const char* table, std::int32_t id, const char* property) -> std::string {
                    try {
                        auto* tableClass = r.Class(std::string("Azur.Gameplay.Table.") + table);
                        auto* getData = tableClass ? r.Api().v1.il2cpp_class_get_method_from_name(
                            tableClass, "GetData", 2) : nullptr;
                        if (!getData) return {};
                        int key = id;
                        bool show = false;
                        auto* row = r.Invoke(getData, nullptr, {&key, &show});
                        if (!row) return {};
                        for (const char* method : {property, "get_name"}) {
                            if (!method || !*method) continue;
                            try {
                                auto* getter = r.Api().v1.il2cpp_class_get_method_from_name(
                                    r.ClassOf(row), method, 0);
                                if (getter) {
                                    auto* text = r.Invoke(getter, row);
                                    if (text && r.TypeName(text) == "System.String")
                                        return r.ReadString(text).value_or("");
                                }
                                auto* value = getter ? r.Invoke(getter, row) : nullptr;
                                if (value && r.TypeName(value).find("LangString") != std::string::npos) {
                                    auto* getValue = r.TryMethod(r.ClassOf(value), "get_value", "System.String");
                                    if (getValue) {
                                        auto* display = r.Invoke(getValue, value);
                                        if (display) return r.ReadString(display).value_or("");
                                    }
                                }
                            } catch (...) {}
                        }
                    } catch (...) {}
                    return {};
                };
                for (const auto id : entry.elements) {
                    auto name = lookupName("TDElementTypeTable", id, "");
                    if (!name.empty()) entry.elementNames.push_back(std::move(name));
                }
                for (const auto id : entry.races) {
                    auto name = lookupName("TDPetRaceTable", id, "get_raceType");
                    if (!name.empty()) entry.raceNames.push_back(std::move(name));
                }
            }
        } catch (...) {}
        try {
            auto* list = r.Ref(pet, "laborInfoList");
            const auto& api = r.Api().v1;
            auto readScore = [&](rt::Object* boxed) -> int {
                if (!boxed) return 0;
                const auto type = r.TypeName(boxed);
                if (type == "System.UInt32") return static_cast<int>(r.Value<std::uint32_t>(boxed));
                if (type == "System.Int32") return r.Value<std::int32_t>(boxed);
                return 0;
            };
            for (auto* item : r.Items(list, 16u)) {
                if (!item) continue;
                int id = 0, grade = 0;
                auto* cls = r.ClassOf(item);
                auto* getId = api.il2cpp_class_get_method_from_name(cls, "get_laborId", 0);
                auto* getGrade = api.il2cpp_class_get_method_from_name(cls, "get_laborGrade", 0);
                // Both getters return System.UInt32 in this build. Value<int> used to throw
                // "Managed scalar type mismatch", aborting the whole labor loop.
                if (getId) id = readScore(r.Invoke(getId, item));
                if (getGrade) grade = readScore(r.Invoke(getGrade, item));
                if (id || grade) entry.laborGrades.emplace_back(id, grade);
            }
        } catch (...) {}
        try {
            auto readNumber = [&](rt::Object* item, const char* name) -> std::int32_t {
                auto* cls = r.ClassOf(item);
                if (auto* field = r.Api().v1.il2cpp_class_get_field_from_name(cls, name)) {
                    std::int32_t value{};
                    r.Api().v1.il2cpp_field_get_value(item, field, &value);
                    return value;
                }
                std::string method = std::string("get_") + name;
                auto* getter = r.Api().v1.il2cpp_class_get_method_from_name(cls, method.c_str(), 0);
                auto* boxed = getter ? r.Invoke(getter, item) : nullptr;
                return boxed ? r.Value<std::int32_t>(boxed) : 0;
            };
            auto* list = r.Ref(pet, "comprehension");
            for (auto* item : r.Items(list, 16u)) {
                if (!item) continue;
                const auto attrId = readNumber(item, "attrId");
                const auto level = readNumber(item, "level");
                static constexpr std::array<int, 6> sixIds{5, 1, 3, 7, 230, 229};
                for (std::size_t i = 0; i < sixIds.size(); ++i)
                    if (attrId == sixIds[i]) entry.gradeLevels[i] = level;
            }
        } catch (...) {}
        try {
            auto* talentList = r.Ref(pet, "talentIds");
            auto* tableClass = r.Class("Azur.Gameplay.Table.TDHomeTalentTable");
            auto* getData = tableClass ? r.Api().v1.il2cpp_class_get_method_from_name(tableClass, "GetData", 2) : nullptr;
            auto textValue = [&](rt::Object* value) -> std::string {
                if (!value) return {};
                if (r.TypeName(value) == "System.String") return r.ReadString(value).value_or("");
                auto* getValue = r.TryMethod(r.ClassOf(value), "get_value", "System.String");
                auto* text = getValue ? r.Invoke(getValue, value) : nullptr;
                return text ? r.ReadString(text).value_or("") : std::string{};
            };
            for (auto* item : r.Items(talentList, 16u)) {
                if (!item) continue;
                const int id = static_cast<int>(r.Value<std::uint32_t>(item));
                if (!id || !getData) continue;
                int key = id; bool show = false;
                auto* row = r.Invoke(getData, nullptr, {&key, &show});
                if (!row) continue;
                auto read = [&](const char* method) -> rt::Object* {
                    auto* getter = r.Api().v1.il2cpp_class_get_method_from_name(r.ClassOf(row), method, 0);
                    return getter ? r.Invoke(getter, row) : nullptr;
                };
                const std::string name = textValue(read("get_talentName"));
                int level = 0;
                if (auto* boxed = read("get_talentLevel"))
                    try { level = r.Value<std::int32_t>(boxed); } catch (...) {}
                if (name.empty()) continue;
                std::string label = name;
                if (level > 0) {
                    static constexpr const char* roman[]{"", "I", "II", "III", "IV", "V", "VI", "VII", "VIII", "IX", "X"};
                    label += "·";
                    label += level >= 1 && level <= 10 ? roman[level] : std::to_string(level);
                }
                entry.talentNames.push_back(std::move(label));
                entry.talentDescriptions.push_back(textValue(read("get_talentDescription")));
            }
        } catch (...) {}
        entry.gradeLetter = ReadPetGradeLetter(r, entry.guid);
    } catch (...) {}
}

bool ReadSpecialPets(rt::Runtime& r, std::vector<CaptureEntry>& out,
    std::vector<CaptureEntry>* normals = nullptr, std::vector<rt::Object*>* normalObjects = nullptr) {
    auto* getPm = r.TryMethod("Lens.Gameplay.Modules.Azur.AzurWorld", "get_playerMgr",
        "Azur.Gameplay.PlayerModule.PlayerManager", {}, true);
    auto* pm = getPm ? r.Invoke(getPm) : nullptr;
    auto* getMp = pm ? r.TryMethod(r.ClassOf(pm), "get_myPlayerData", "Azur.Gameplay.PlayerModule.MyPlayerData") : nullptr;
    auto* mp = getMp ? r.Invoke(getMp, pm) : nullptr;
    auto* getPd = mp ? r.TryMethod(r.ClassOf(mp), "get_petData", "Lens.Gameplay.UI.PetStore") : nullptr;
    auto* store = getPd ? r.Invoke(getPd, mp) : nullptr;
    auto* own = store ? r.Ref(store, "ownPetDic") : nullptr;
    if (!own) return false;
    const auto pets = r.Items(own, 4096u);
    if (pets.empty()) return false;
 out.reserve(pets.size());
 if (normals) normals->reserve(pets.size());
 if (normalObjects) normalObjects->reserve(pets.size());
    for (auto* pet : pets) {
        try {
            if (!pet) continue;
            const auto guid = r.Read<std::uint64_t>(pet, "guid", "System.UInt64");
            auto* field = r.TryField(r.ClassOf(pet), "special", "@value");
            if (!field || guid == 0u) continue;
            std::uint32_t special{};
            r.Api().v1.il2cpp_field_get_value(pet, field, &special);
 if (special == 0u && !normals) continue;
            CaptureEntry entry{};
            entry.guid = guid;
            entry.special = special;
            try { entry.configId = r.Read<std::int32_t>(pet, "configId", "System.Int32"); } catch (...) {}
            try {
                if (auto* nameObj = r.Read<rt::Object*>(pet, "petName", "System.String"))
                    if (auto name = r.ReadString(nameObj)) entry.name = *name;
            } catch (...) {}
            try { entry.lv = r.Read<std::int32_t>(pet, "lv", "System.Int32"); } catch (...) {}
            try { entry.exp = r.Read<std::uint32_t>(pet, "exp", "System.UInt32"); } catch (...) {}
            try { entry.rank = r.Read<std::uint32_t>(pet, "rank", "System.UInt32"); } catch (...) {}
            try { entry.favorLv = r.Read<std::uint32_t>(pet, "favorLv", "System.UInt32"); } catch (...) {}
            try { entry.favorVal = r.Read<std::uint32_t>(pet, "favorVal", "System.UInt32"); } catch (...) {}
        try { entry.grade = r.Read<std::uint32_t>(pet, "grade", "System.UInt32"); } catch (...) {}
            if (special != 0u) { ReadSixStats(r, pet, entry); ReadPetExtras(r, pet, entry); }
 if (special == 0u) {
  normals->push_back(std::move(entry));
  if (normalObjects) normalObjects->push_back(pet);
 } else {
  out.push_back(std::move(entry));
 }
        } catch (...) {}
    }
return true;
}

std::string PetDescription(rt::Runtime& r, std::int32_t configId) noexcept {
    try {
        auto* getData = r.TryMethod("Azur.Gameplay.Table.TDPetTable", "GetData",
            "Azur.Gameplay.Table.TDPet", {"System.Int32", "System.Boolean"}, true);
        bool show = false;
        auto* row = getData ? r.Invoke(getData, nullptr, {&configId, &show}) : nullptr;
        if (!row) return {};
        auto* getDesc = r.TryMethod(r.ClassOf(row), "get_desc",
            "Lens.Gameplay.Modules.BigWorld.Config.LangString");
        auto* lang = getDesc ? r.Invoke(getDesc, row) : nullptr;
        if (!lang) return {};
        auto* getValue = r.TryMethod(r.ClassOf(lang), "get_value", "System.String");
        auto* value = getValue ? r.Invoke(getValue, lang) : nullptr;
        return value ? r.ReadString(value).value_or(std::string{}) : std::string{};
    } catch (...) { return {}; }
}

std::string OneLine(std::string text) {
    for (char& ch : text) if (ch == '\t' || ch == '\r' || ch == '\n') ch = ' ';
    return text;
}

std::string LocalTimeNow() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%02u:%02u:%02u", now.wHour, now.wMinute, now.wSecond);
    return buf;
}

std::string SpecialTypeText(const cabbird::sdk::Localizer& text, std::uint32_t special) {
    switch (special) {
        case 1u: return text.Text("type.color", "Color");
        case 2u: return text.Text("type.flash", "Flash");
        case 3u: return text.Text("type.flash_color", "Flash Color");
        case 4u: return text.Text("type.star", "Star");
        case 5u: return text.Text("type.flash_star", "Flash Star");
        default: return text.Text("type.other", "Special");
    }
}


std::string CaptureSourceText(const cabbird::sdk::Localizer& text, const CaptureEntry& entry) {
    if (!entry.catchSourceKnown) return text.Text("source.unknown", "Unknown");
    return entry.catchLevel == 0 ? text.Text("source.egg", "Hatched") : text.Text("source.wild", "Captured");
}

std::string LaborName(const cabbird::sdk::Localizer& text, std::int32_t id) {
    switch (id) {
        case 1: return text.Text("labor.fire", "Fire");
        case 2: return text.Text("labor.craft", "Crafting");
        case 3: return text.Text("labor.wood", "Logging");
        case 4: return text.Text("labor.element", "Element");
        case 5: return text.Text("labor.farm", "Farming");
        case 6: return text.Text("labor.water", "Watering");
        case 7: return text.Text("labor.mine", "Mining");
        case 9: return text.Text("labor.care", "Care");
        case 11: return text.Text("labor.forge", "Forging");
        default: return text.Text("labor.other", "Trade");
    }
}
std::string StageName(const cabbird::sdk::Localizer& text, std::int32_t stage) {
    switch (stage) {
        case 1: return text.Text("stage.baby", "Baby");
        case 2: return text.Text("stage.growing", "Growing");
        case 3: return text.Text("stage.mature", "Mature");
        case 4: return text.Text("stage.adult", "Adult");
        default: return text.Text("stage.unknown", "Unknown");
    }
}
std::string BodyName(const cabbird::sdk::Localizer& text, std::int32_t height) {
    if (height < 1000000) return text.Text("body.small", "Small");
    if (height < 2000000) return text.Text("body.medium", "Medium");
    if (height < 3000000) return text.Text("body.large", "Large");
    return text.Text("body.extra_large", "Extra large");
}
std::array<std::string, 6> StatNames(const cabbird::sdk::Localizer& text) {
    return {text.Text("stat.hp", "HP"), text.Text("stat.attack", "Attack"),
        text.Text("stat.defense", "Defense"), text.Text("stat.crit", "Crit rate"),
        text.Text("stat.break", "Break power"), text.Text("stat.overlimit", "Overlimit power")};
}

std::string TalentSuffix(const cabbird::sdk::Localizer& text, const CaptureEntry& entry) {
    if (entry.talentNames.empty()) return {};
    std::string out = text.Text("detail.talent_suffix", " · Talent: ");
    for (std::size_t i = 0; i < entry.talentNames.size(); ++i) {
        if (i) out += " / ";
        out += entry.talentNames[i];
    }
    return out;
}
void DrawTalentLines(const CabbirdUiServiceV1* ui, Context& c, const CaptureEntry& entry) {
    for (std::size_t i = 0; i < entry.talentNames.size(); ++i) {
        const std::string description = i < entry.talentDescriptions.size() ? entry.talentDescriptions[i] : std::string{};
        const std::string_view args[]{entry.talentNames[i], description};
        const std::string line = c.text.Format("detail.talent_line", "Talent: {0} · {1}", args);
        if (HAS_UI_FIELD(ui, text_wrapped)) ui->text_wrapped(ui->user, StringView(line));
        else ui->text(ui->user, StringView(line));
    }
}

void RunScan(Context& c, const CabbirdIl2CppApiV2* api) noexcept {
    try {
        if (!api || api->api_version != 2u) return;
        rt::Runtime r(*api);
        std::vector<CaptureEntry> specials;
        std::vector<CaptureEntry> normals;
        std::vector<rt::Object*> normalObjects;
        if (!ReadSpecialPets(r, specials, &normals, &normalObjects)) {
            std::scoped_lock lock(c.mutex);
            c.waiting = true;
            return;
        }
        const auto today = LocalDate();

        // Work on a local snapshot. IL2CPP calls and file I/O must stay outside
        // the state mutex so Draw never waits on them.
        Ledger ledger;
        std::vector<CaptureEntry> normalCaptures;
        std::vector<CaptureEntry> eggCaptures;
        std::set<std::uint64_t> normalSeen;
        bool normalBaseline{};
        std::uint64_t revision{};
        {
            std::scoped_lock lock(c.mutex);
            ledger = c.ledger;
            normalCaptures = c.normalCaptures;
            eggCaptures = c.eggCaptures;
            normalSeen = c.normalSeen;
            normalBaseline = c.normalBaseline;
            revision = c.revision;
        }

        bool save = false;
        bool saveNormal = false;
        bool saveEgg = false;
        bool resetKilled = false;
        if (!ledger.baseline) {
            ledger.seen.clear();
            normalSeen.clear();
            normalBaseline = false;
            resetKilled = true;
            for (const auto& entry : specials) ledger.seen.insert(entry.guid);
            ledger.baseline = true;
            ledger.date = today;
            ledger.total = 0;
            ledger.exact.fill(0);
            ledger.normalKills = ledger.eliteKills = ledger.bossKills = 0;
            ledger.captures.clear();
            normalCaptures.clear();
            eggCaptures.clear();
            save = saveNormal = saveEgg = true;
        } else {
            if (ledger.date != today) {
                ledger.date = today;
                ledger.total = 0;
                ledger.exact.fill(0);
                ledger.normalKills = ledger.eliteKills = ledger.bossKills = 0;
                ledger.captures.clear();
                normalCaptures.clear();
                eggCaptures.clear();
                ledger.seen.clear();
                for (const auto& entry : specials) ledger.seen.insert(entry.guid);
                normalSeen.clear();
                for (const auto& entry : normals) normalSeen.insert(entry.guid);
                normalBaseline = true;
                resetKilled = true;
                save = saveNormal = saveEgg = true;
            }
            for (const auto& entry : specials) {
                if (!ledger.seen.insert(entry.guid).second) continue;
                ++ledger.total;
                if (entry.special >= 1u && entry.special <= 5u) ++ledger.exact[entry.special - 1u];
                CaptureEntry capture = entry;
                capture.caughtAt = LocalTimeNow();
                capture.name = OneLine(capture.name);
                capture.desc = OneLine(PetDescription(r, capture.configId));
                ledger.captures.push_back(std::move(capture));
                save = true;
            }
            for (auto& capture : ledger.captures) {
                for (const auto& entry : specials) {
                    if (entry.guid != capture.guid) continue;
                    const auto savedAt = capture.caughtAt;
                    const auto savedDesc = capture.desc;
                    const bool sourceWasKnown = capture.catchSourceKnown;
                    capture = entry;
                    capture.name = OneLine(capture.name);
                    capture.desc = OneLine(capture.desc);
                    capture.caughtAt = savedAt;
                    if (capture.desc.empty()) capture.desc = savedDesc;
                    if (!sourceWasKnown && capture.catchSourceKnown) save = true;
                    break;
                }
            }
            if (!normalBaseline) {
                for (const auto& entry : normals) normalSeen.insert(entry.guid);
                normalBaseline = true;
            } else {
                for (std::size_t i = 0; i < normals.size(); ++i) {
                    const auto& entry = normals[i];
                    if (!normalSeen.insert(entry.guid).second) continue;
                    CaptureEntry capture = entry;
                    if (i < normalObjects.size()) {
                        ReadSixStats(r, normalObjects[i], capture);
                        ReadPetExtras(r, normalObjects[i], capture);
                    }
                    capture.caughtAt = LocalTimeNow();
                    capture.name = OneLine(capture.name);
                    capture.desc = OneLine(PetDescription(r, capture.configId));
                    if (capture.catchLevel == 0) {
                        eggCaptures.push_back(std::move(capture));
                        saveEgg = true;
                    } else {
                        normalCaptures.push_back(std::move(capture));
                        saveNormal = true;
                    }
                }
                for (auto& capture : eggCaptures) {
                    for (std::size_t i = 0; i < normals.size(); ++i) {
                        if (normals[i].guid != capture.guid || i >= normalObjects.size()) continue;
                        if (!capture.hasSix) ReadSixStats(r, normalObjects[i], capture);
                        ReadPetExtras(r, normalObjects[i], capture);
                        break;
                    }
                }
                std::vector<std::uint64_t> rejectedEggs;
                for (auto& capture : normalCaptures) {
                    for (std::size_t i = 0; i < normals.size(); ++i) {
                        if (normals[i].guid != capture.guid || i >= normalObjects.size()) continue;
                        if (!capture.hasSix) ReadSixStats(r, normalObjects[i], capture);
                        ReadPetExtras(r, normalObjects[i], capture);
                        if (capture.catchLevel == 0) rejectedEggs.push_back(capture.guid);
                        break;
                    }
                }
                if (!rejectedEggs.empty()) {
                    normalCaptures.erase(std::remove_if(normalCaptures.begin(), normalCaptures.end(),
                        [&](const CaptureEntry& entry) {
                            return std::find(rejectedEggs.begin(), rejectedEggs.end(), entry.guid) != rejectedEggs.end();
                        }), normalCaptures.end());
                    saveNormal = true;
                }
            }
        }

        bool committed = false;
        {
            std::scoped_lock lock(c.mutex);
            if (c.revision == revision) {
                c.ledger = std::move(ledger);
                c.normalCaptures = std::move(normalCaptures);
                c.eggCaptures = std::move(eggCaptures);
                c.normalSeen = std::move(normalSeen);
                c.normalBaseline = normalBaseline;
                if (resetKilled) c.killedUnits.clear();
                c.baselineCount = c.ledger.seen.size();
                c.waiting = false;
                c.revision = revision + 1u;
                committed = true;
            }
        }
        if (!committed) return;
        // SaveLedger etc. lock one at a time and snapshot under the state mutex,
        // then do their disk I/O outside both mutexes.
        if (saveEgg) SaveEggCaptures(c);
        if (saveNormal) SaveNormalCaptures(c);
        if (save) SaveLedger(c);
    } catch (...) {}
}

struct MethodHookLease {
    const CabbirdUnityMethodHookServiceV2* service{};
    CabbirdGenerationHandleV1 lease{};

    MethodHookLease(const CabbirdUnityMethodHookServiceV2* hooks, CabbirdGenerationHandleV1 handle) noexcept
        : service(hooks) {
        if (service && service->begin_callback && handle.id != 0u &&
            Succeeded(service->begin_callback(service->user, handle, &lease))) {}
    }
    MethodHookLease(const MethodHookLease&) = delete;
    MethodHookLease& operator=(const MethodHookLease&) = delete;
    ~MethodHookLease() {
        if (service && service->end_callback && lease.id != 0u)
            static_cast<void>(service->end_callback(service->user, lease));
    }
    explicit operator bool() const noexcept { return lease.id != 0u; }
};

struct KillPayload {
    Context* context{};
    rt::Object* unit{};
};

CabbirdStatusV1 CABBIRD_CALL RecordKillRuntime(void* raw, const CabbirdIl2CppApiV2* api) {
    auto& payload = *static_cast<KillPayload*>(raw);
    auto& c = *payload.context;
    try {
        if (!api || api->api_version != 2u || !payload.unit) return Ok();
        rt::Runtime r(*api);
        auto* handle = payload.unit;
        auto* handleClass = r.ClassOf(handle);
        if (auto* valid = r.TryMethod(handleClass, "IsValid", "System.Boolean")) {
            try { if (!r.Value<bool>(r.Invoke(valid, handle))) return Ok(); } catch (...) {}
        }
        auto* getEntity = r.TryMethod(handleClass, "get_entity", "Lens.Gameplay.Modules.BigWorld.Entity");
        auto* entity = getEntity ? r.Invoke(getEntity, handle) : nullptr;
        if (!entity) return Ok();
        auto* data = r.Ref(entity, "data");
        if (!data) return Ok();
        auto* dataClass = r.ClassOf(data);
        auto* cfgMethod = r.TryMethod(dataClass, "get_config", "Azur.Gameplay.Table.TDEnemy");
        auto* cfg = cfgMethod ? r.Invoke(cfgMethod, data) : nullptr;
        if (!cfg) return Ok();
        int petId = r.PropertyValue<std::int32_t>(cfg, "petId");
        if (petId <= 0) return Ok();
        int monsterType = -1;
        try {
            if (auto* mt = r.TryMethod(dataClass, "get_monsterType", "Lens.Gameplay.Modules.BigWorld.EMonsterType"))
                monsterType = r.Value<int>(r.Invoke(mt, data));
        } catch (...) {}
        if (monsterType < 0) {
            try { monsterType = r.PropertyValue<std::int32_t>(data, "monsterType"); } catch (...) {}
        }
        const bool bossData = r.TypeName(data).find("KiBoBoss") != std::string::npos;
        const bool boss = monsterType == 1 || bossData;
        const bool elite = !boss && monsterType == 2;
        const bool normal = !boss && !elite && monsterType == 3;
        std::uint64_t uuid{};
        try {
            if (auto* um = r.TryMethod(r.ClassOf(entity), "get_UUID", "System.UInt64"))
                uuid = r.Value<std::uint64_t>(r.Invoke(um, entity));
        } catch (...) {}
        if (uuid == 0u) {
            try { uuid = r.Read<std::uint64_t>(data, "UUID", "System.UInt64"); } catch (...) {}
        }
        const auto today = LocalDate();
        {
            std::scoped_lock lock(c.mutex);
            if (!c.ledger.baseline) return Ok();
            if (c.ledger.date != today) {
                // Let the next scan rebuild the day baseline from the live captures.
                c.ledger.baseline = false;
                c.normalBaseline = false;
                c.normalSeen.clear();
                ++c.revision;
                return Ok();
            }
            if (uuid != 0u && !c.killedUnits.insert(uuid).second) return Ok();
            if (boss) ++c.ledger.bossKills;
            else if (elite) ++c.ledger.eliteKills;
            else if (normal) ++c.ledger.normalKills;
            else return Ok();
            ++c.revision;
        }
        SaveLedger(c);
    } catch (...) {}
    return Ok();
}

using DeathOriginal = void(CABBIRD_CALL*)(void*, void*, const CabbirdMethodInfoV1*);

std::atomic<std::uintptr_t> g_deathPassthrough{};
std::atomic<std::uintptr_t> g_dyingPassthrough{};
std::atomic<const CabbirdUnityMethodHookServiceV2*> g_hookService{};
std::atomic<CabbirdGenerationHandleV1> g_deathHookHandle{};
std::atomic<CabbirdGenerationHandleV1> g_dyingHookHandle{};

void CABBIRD_CALL DeathDetour(void* self, void* entityHandle,
                              const CabbirdMethodInfoV1* method) noexcept {
    auto original = reinterpret_cast<DeathOriginal>(g_deathPassthrough.load(std::memory_order_acquire));
    auto* hooks = g_hookService.load(std::memory_order_acquire);
    const auto handle = g_deathHookHandle.load(std::memory_order_acquire);
    const MethodHookLease lease(hooks, handle);
    if (lease) {
        auto* c = Context::active.load(std::memory_order_acquire);
        if (c && hooks && hooks->with_runtime) {
            KillPayload payload{c, reinterpret_cast<rt::Object*>(entityHandle)};
            static_cast<void>(hooks->with_runtime(hooks->user, lease.lease, RecordKillRuntime, &payload));
        }
    }
    if (original) original(self, entityHandle, method);
}

void CABBIRD_CALL DyingDetour(void* self, void* entityHandle,
                             const CabbirdMethodInfoV1* method) noexcept {
    auto original = reinterpret_cast<DeathOriginal>(g_dyingPassthrough.load(std::memory_order_acquire));
    auto* hooks = g_hookService.load(std::memory_order_acquire);
    const auto handle = g_dyingHookHandle.load(std::memory_order_acquire);
    const MethodHookLease lease(hooks, handle);
    if (lease) {
        auto* c = Context::active.load(std::memory_order_acquire);
        if (c && hooks && hooks->with_runtime) {
            KillPayload payload{c, reinterpret_cast<rt::Object*>(entityHandle)};
            static_cast<void>(hooks->with_runtime(hooks->user, lease.lease, RecordKillRuntime, &payload));
        }
    }
    if (original) original(self, entityHandle, method);
}

void EnsureDeathHook(Context& c) noexcept {
    const auto now = GetTickCount64();
    if (now < c.nextDeathHookTry) return;
    c.nextDeathHookTry = now + 2000;
    if (!c.hooks || !c.hooks->create || !c.hooks->begin_callback || !c.hooks->end_callback ||
        !c.hooks->with_runtime) return;
    const auto install = [&](const char* methodName, const char* label,
                             CabbirdUnityMethodHookInfoV1& info, std::uintptr_t& passthrough, void* detour) {
        if (info.handle.id != 0u) return;
        try {
            CabbirdStringViewV1 params[1]{
                StringView("Lens.Gameplay.Modules.BigWorld.EntityHandle")};
            CabbirdUnityMethodHookRequestV1 request{sizeof(request)};
            request.method.struct_size = sizeof(request.method);
            request.method.method_kind = CABBIRD_UNITY_METHOD_V1_INSTANCE;
            request.method.module_name = StringView("GameAssembly.dll");
            request.method.type_name = StringView("Lens.Gameplay.Modules.Azur.EnemyUnit");
            request.method.method_name = StringView(methodName);
            request.method.return_type = StringView("System.Void");
            request.method.parameter_types = params;
            request.method.parameter_count = 1u;
            request.detour = detour;
            request.passthrough = &passthrough;
            request.label = StringView(label);
            CabbirdUnityMethodHookInfoV1 created{sizeof(created)};
            const auto status = c.hooks->create(c.hooks->user, &request, &created);
            if (Succeeded(status) && created.handle.id != 0u && passthrough != 0u) info = created;
            else { info = {sizeof(info)}; passthrough = 0; }
        } catch (...) {}
    };
    install("OnEntityDead", "cabbird.special-kibo-daily.kill", c.deathHookInfo, c.deathPassthrough,
            reinterpret_cast<void*>(&DeathDetour));
    install("OnEntityDying", "cabbird.special-kibo-daily.kill-dying", c.dyingHookInfo, c.dyingPassthrough,
            reinterpret_cast<void*>(&DyingDetour));
    if (c.deathHookInfo.handle.id == 0u && c.dyingHookInfo.handle.id == 0u) {
        Context::active.store(nullptr, std::memory_order_release);
        return;
    }
    g_hookService.store(c.hooks, std::memory_order_release);
    g_deathPassthrough.store(c.deathPassthrough, std::memory_order_release);
    g_dyingPassthrough.store(c.dyingPassthrough, std::memory_order_release);
    g_deathHookHandle.store(c.deathHookInfo.handle, std::memory_order_release);
    g_dyingHookHandle.store(c.dyingHookInfo.handle, std::memory_order_release);
    Context::active.store(&c, std::memory_order_release);
}

void ReleaseDeathHook(Context& c) noexcept {
    Context::active.store(nullptr, std::memory_order_release);
    try {
        if (c.hooks && c.hooks->release) {
            if (c.deathHookInfo.handle.id != 0u)
                static_cast<void>(c.hooks->release(c.hooks->user, c.deathHookInfo.handle));
            if (c.dyingHookInfo.handle.id != 0u)
                static_cast<void>(c.hooks->release(c.hooks->user, c.dyingHookInfo.handle));
        }
    } catch (...) {}
    g_deathHookHandle.store({}, std::memory_order_release);
    g_dyingHookHandle.store({}, std::memory_order_release);
    g_deathPassthrough.store(0, std::memory_order_release);
    g_dyingPassthrough.store(0, std::memory_order_release);
    g_hookService.store(nullptr, std::memory_order_release);
    c.deathHookInfo = {sizeof(c.deathHookInfo)};
    c.deathPassthrough = 0;
    c.dyingHookInfo = {sizeof(c.dyingHookInfo)};
    c.dyingPassthrough = 0;
}

CabbirdStatusV1 CABBIRD_CALL ScanGame(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(raw);
    EnsureDeathHook(c);
    RunScan(c, api);
    return Ok();
}

CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output) return MakeStatus(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        const cabbird::sdk::Host services(host);
        c->core = services.Query<CabbirdCoreServiceV1>(CABBIRD_CORE_SERVICE_V1_ID).get();
        c->ui = services.Query<CabbirdUiServiceV1>(CABBIRD_UI_SERVICE_V1_ID).get();
        c->windows = services.Query<CabbirdWindowServiceV1>(CABBIRD_WINDOW_SERVICE_V1_ID).get();
        c->il2cpp = services.Query<CabbirdIl2CppServiceV2>(CABBIRD_IL2CPP_SERVICE_V2_ID, 2u).get();
        c->hooks = services.QuerySized<CabbirdUnityMethodHookServiceV2>(
            CABBIRD_UNITY_METHOD_HOOK_SERVICE_V2_ID, sizeof(CabbirdUnityMethodHookServiceV2),
            CABBIRD_UNITY_METHOD_HOOK_SERVICE_V2_VERSION);
        if (!c->core || !c->core->log || !c->core->plugin_directory || !c->ui || !c->windows ||
            !c->windows->register_window || !c->windows->release_window || !c->windows->state ||
            !c->windows->begin || !c->windows->end || !c->il2cpp ||
            c->il2cpp->struct_size < sizeof(CabbirdIl2CppServiceV2) || !c->il2cpp->with_runtime_v2 ||
            !c->hooks || !c->hooks->create || !c->hooks->release || !c->hooks->begin_callback ||
            !c->hooks->end_callback || !c->hooks->with_runtime)
            return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);

        std::size_t size{};
        auto status = c->core->plugin_directory(c->core->user, nullptr, &size);
        if (!Succeeded(status) && status.code != CABBIRD_STATUS_V1_BUFFER_TOO_SMALL)
            return status;
        if (size == 0u) return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);
        std::string directory(size, '\0');
        status = c->core->plugin_directory(c->core->user, directory.data(), &size);
        if (!Succeeded(status)) return status;
        while (!directory.empty() && directory.back() == '\0') directory.pop_back();
        const auto pluginDir = std::filesystem::path(std::u8string_view(
            reinterpret_cast<const char8_t*>(directory.data()), directory.size()));
        // Keep state outside plugins/cabbird.special-kibo-daily: that folder is watched as
        // the plugin package, and writing inside it would make Cabbird reload us in a loop.
        c->statePath = pluginDir.parent_path().parent_path() / "config" / "plugins" /
            "cabbird.special-kibo-daily" / "special-kibo-daily-state.txt";
        std::error_code mkdirError;
        std::filesystem::create_directories(c->statePath.parent_path(), mkdirError);
 if (!LoadLedger(*c)) c->ledger.date = LocalDate();
 LoadNormalCaptures(*c);
 LoadEggCaptures(*c);
        *output = c.release();
        return Ok();
    } catch (...) { return MakeStatus(CABBIRD_STATUS_V1_FAILED); }
}

CabbirdStatusV1 CABBIRD_CALL Start(void* raw) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        const auto title = c.text.Text("window.title", "Kibo Daily");
        CabbirdWindowSpecV1 spec{sizeof(spec)};
        spec.id = StringView("cabbird.special-kibo-daily");
        spec.title = StringView(title);
        spec.initial_width = 390.0f;
        spec.initial_height = 240.0f;
        spec.minimum_width = 300.0f;
        spec.minimum_height = 170.0f;
        spec.default_open = 1;
        const auto status = c.windows->register_window(c.windows->user, &spec, &c.window);
        if (!Succeeded(status)) return status;
        c.running.store(true, std::memory_order_release);
        return Ok();
    } catch (...) { return MakeStatus(CABBIRD_STATUS_V1_FAILED); }
}

CabbirdStatusV1 CABBIRD_CALL Stop(void* raw, std::uint32_t) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        c.running.store(false, std::memory_order_release);
        ReleaseDeathHook(c);
        SaveLedger(c);
        CabbirdStatusV1 result = Ok();
        if (c.window.id != 0u) {
            const auto released = c.windows->release_window(c.windows->user, c.window);
            if (Succeeded(released) || released.code == CABBIRD_STATUS_V1_NOT_FOUND) c.window = {};
            else result = released;
        }
        return result;
    } catch (...) { return MakeStatus(CABBIRD_STATUS_V1_FAILED); }
}

void CABBIRD_CALL Unload(void* raw) noexcept {
    try { delete static_cast<Context*>(raw); } catch (...) {}
}

void CABBIRD_CALL Update(void* raw, double) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        if (!c.running.load(std::memory_order_acquire)) return;
        const auto now = std::chrono::steady_clock::now();
        if (now < c.nextPoll) return;
        c.nextPoll = now + std::chrono::seconds(2);
        static_cast<void>(c.il2cpp->with_runtime_v2(c.il2cpp->user, ScanGame, &c));
    } catch (...) {}
}

void CABBIRD_CALL Draw(void* raw, const CabbirdUiServiceV1* ui) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        if (!ui || !HAS_UI_FIELD(ui, text) || !HAS_UI_FIELD(ui, separator) ||
            !HAS_UI_FIELD(ui, button) || c.window.id == 0u) return;
        CabbirdWindowStateV1 state{sizeof(state)};
        if (!Succeeded(c.windows->state(c.windows->user, c.window, &state)) || state.open == 0) return;
        std::int32_t windowVisible{};
        if (!Succeeded(c.windows->begin(c.windows->user, c.window, 0u, &windowVisible))) return;
        struct EndWin {
            const CabbirdWindowServiceV1* windows;
            CabbirdGenerationHandleV1 handle;
            ~EndWin() { static_cast<void>(windows->end(windows->user, handle)); }
        } endWin{c.windows, c.window};
        // begin_window may return success with a collapsed/hidden window. Its
        // matching end_window must still run or Cabbird marks the UI stack unbalanced.
        if (windowVisible == 0) return;

        Ledger snapshot;
        bool waiting{};
        std::uint64_t baselineCount{};
 int page{};
 std::uint64_t selected{};
 std::vector<CaptureEntry> normalCaptures;
 std::vector<CaptureEntry> eggCaptures;
 std::uint64_t selectedNormal{};
 std::uint64_t selectedEgg{};
 std::int32_t selectedLabor{};
        {
            std::scoped_lock lock(c.mutex);
            snapshot = c.ledger;
            waiting = c.waiting;
            baselineCount = c.baselineCount;
  page = c.skdPage;
  selected = c.selectedCapture;
  normalCaptures = c.normalCaptures;
  selectedNormal = c.selectedNormal;
  eggCaptures = c.eggCaptures;
  selectedEgg = c.selectedEgg;
  selectedLabor = c.selectedLabor;
        }
        {
            SYSTEMTIME now{};
            GetLocalTime(&now);
            char clock[96]{}, resetIn[32]{};
            std::snprintf(clock, sizeof(clock), "%04u-%02u-%02u %02u:%02u:%02u",
                now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
            const std::string celebration = CalendarDayText(c.text, now);
            if (!celebration.empty()) {
                const auto used = strlen(clock);
                std::snprintf(clock + used, sizeof(clock) - used, " · %s", celebration.c_str());
            }
            const auto seconds = now.wHour * 3600 + now.wMinute * 60 + now.wSecond;
            const auto untilReset = (4 * 3600 - seconds > 0 ? 4 * 3600 - seconds : 4 * 3600 - seconds + 24 * 3600);
            std::snprintf(resetIn, sizeof(resetIn), "%02d:%02d:%02d",
                untilReset / 3600, (untilReset / 60) % 60, untilReset % 60);
            const std::string_view clockArgs[]{std::string_view(clock)};
            ui->text(ui->user, StringView(c.text.Format("status.now", "Current local time: {0}", clockArgs)));
            const std::string_view resetArgs[]{std::string_view(resetIn)};
            ui->text(ui->user, StringView(c.text.Format("status.reset_in",
                "Until next 04:00 reset: {0}", resetArgs)));
        }
        {
            const std::string summaryLabel = c.text.Text("page.summary", "Today summary") + "##skd-page-summary";
            if (ui->button(ui->user, StringView(summaryLabel), 0, 0)) {
                page = 0;
                std::scoped_lock lock(c.mutex);
                c.skdPage = 0;
            }
            if (HAS_UI_FIELD(ui, same_line)) ui->same_line(ui->user, 0, -1);
            const std::string capturesLabel = c.text.Text("page.captures", "Special Kibos") + "##skd-page-captures";
 if (ui->button(ui->user, StringView(capturesLabel), 0, 0)) {
                page = 1;
                std::scoped_lock lock(c.mutex);
  c.skdPage = 1;
 }
 if (HAS_UI_FIELD(ui, same_line)) ui->same_line(ui->user, 0, -1);
 const std::string normalLabel = c.text.Text("page.normal", "Wild Kibos") + "##skd-page-normal";
 if (ui->button(ui->user, StringView(normalLabel), 0, 0)) {
  page = 2;
  std::scoped_lock lock(c.mutex);
  c.skdPage = 2;
 }
 if (HAS_UI_FIELD(ui, same_line)) ui->same_line(ui->user, 0, -1);
 const std::string eggLabel = c.text.Text("page.eggs", "Hatched Kibos") + "##skd-page-eggs";
 if (ui->button(ui->user, StringView(eggLabel), 0, 0)) {
  page = 3;
  std::scoped_lock lock(c.mutex);
  c.skdPage = 3;
 }
ui->separator(ui->user);
        }
        if (page == 1) {
            const std::string captureCount = std::to_string(snapshot.captures.size());
            const std::string_view titleArgs[]{captureCount};
            ui->text(ui->user, StringView(c.text.Format("captures.title", "Special Kibos: {0}", titleArgs)));
            if (!snapshot.captures.empty() && snapshot.total > snapshot.captures.size()) {
                const std::string gapCount = std::to_string(snapshot.total - snapshot.captures.size());
                const std::string_view gapArgs[]{gapCount};
                ui->text(ui->user, StringView(c.text.Format("captures.partial_note",
                    "Another {0} special Kibos from earlier today only have counts, not details.", gapArgs)));
            }
            if (snapshot.captures.empty()) {
                ui->text(ui->user, StringView(c.text.Text("captures.empty", "No captured special details to show today.")));
                ui->text(ui->user, StringView(c.text.Text("captures.before_note",
                    "Earlier special Kibos only have counts; details start from this update.")));
            } else {
                ui->text(ui->user, StringView(c.text.Text("captures.hint", "Click a Kibo to expand details; click again to hide.")));
                for (const auto& entry : snapshot.captures) {
                    const auto type = SpecialTypeText(c.text, entry.special);
                    const auto sourceText = CaptureSourceText(c.text, entry);
                    std::string label = sourceText + " · " + type + " · " + entry.name + " · " + entry.caughtAt;
                    label += TalentSuffix(c.text, entry);
                    if (entry.guid == selected) label = "▶ " + label;
                    label += "##skd-capture-" + std::to_string(entry.guid);
                    if (ui->button(ui->user, StringView(label), 0, 0)) {
                        selected = selected == entry.guid ? 0 : entry.guid;
                        std::scoped_lock lock(c.mutex);
                        c.selectedCapture = selected;
                    }
                    if (entry.guid == selected) {
                        const CaptureEntry* chosen = &entry;
                ui->separator(ui->user);
                const std::string nameArg = chosen->name;
                const std::string_view nameArgs[]{nameArg};
                ui->text(ui->user, StringView(c.text.Format("capture.name", "Name: {0}", nameArgs)));
                const std::string typeArg = SpecialTypeText(c.text, chosen->special);
                const std::string_view typeArgs[]{typeArg};
                ui->text(ui->user, StringView(c.text.Format("capture.type", "Type: {0}", typeArgs)));
                const std::string sourceArg = CaptureSourceText(c.text, *chosen);
                const std::string_view sourceArgs[]{sourceArg};
                ui->text(ui->user, StringView(c.text.Format("capture.source", "Source: {0}", sourceArgs)));
                const std::string timeArg = chosen->caughtAt;
                const std::string_view timeArgs[]{timeArg};
                ui->text(ui->user, StringView(c.text.Format("capture.time", "Recorded at: {0}", timeArgs)));
                const std::string level = std::to_string(chosen->lv),
                    exp = std::to_string(chosen->exp), rank = std::to_string(chosen->rank);
                const std::string_view baseArgs[]{level, exp, rank};
                ui->text(ui->user, StringView(c.text.Format("capture.base",
                    "Level {0} / EXP {1} / Rank {2}", baseArgs)));
                const std::string favorLv = std::to_string(chosen->favorLv),
                    favorVal = std::to_string(chosen->favorVal), grade = std::to_string(chosen->grade);
const std::string gradePrefix = GradePrefix(*chosen);
const std::string_view favorArgs[]{favorLv, favorVal, grade, gradePrefix};
ui->text(ui->user, StringView(c.text.Format("capture.favor",
"Favor Lv.{0} ({1}) / Grade {3}{2}", favorArgs)));
if (chosen->hasSix) {
    const auto names = StatNames(c.text);
    ui->text(ui->user, StringView(c.text.Text("detail.six", "Six stats")));
    for (std::size_t i = 0; i < chosen->six.size(); ++i) {
        static constexpr std::array<const char*, 9> letters{
            "F", "E", "D", "C", "B", "A", "S", "SS", "SSS"};
        const auto statLevel = chosen->gradeLevels[i];
        const char* letter = statLevel >= 1 && statLevel <= 9 ? letters[statLevel - 1] : "";
        char line[128]{};
        if (i == 3)
            std::snprintf(line, sizeof(line), "%s %s: %.1f%% + %.1f%%", letter, names[i].c_str(),
                chosen->six[i].base / 100.0f, chosen->six[i].extra / 100.0f);
        else
            std::snprintf(line, sizeof(line), "%s %s: %.0f + %.0f", letter, names[i].c_str(),
                chosen->six[i].base, chosen->six[i].extra);
        ui->text(ui->user, StringView(line));
    }
}
auto laborName = [&](std::int32_t id) { return LaborName(c.text, id); };
if (chosen->baseSpeed > 0.0f && chosen->speed) {
    char value[64]{};
    std::snprintf(value, sizeof(value), "%.0f",
        std::floor(chosen->baseSpeed * chosen->speed / 10000.0 / 100.0 * 1.10));
    const std::string_view args[]{value};
    ui->text(ui->user, StringView(c.text.Format("detail.mount_speed", "Mount speed: {0}", args)));
} else if (chosen->speed) {
    char value[64]{};
    std::snprintf(value, sizeof(value), "%.2f", chosen->speed / 100.0);
    const std::string_view args[]{value};
    ui->text(ui->user, StringView(c.text.Format("detail.speed_multiplier", "Speed multiplier: {0}%", args)));
}
if (chosen->height) {
    const std::string body = BodyName(c.text, chosen->height);
    const std::string_view bodyArgs[]{body};
    ui->text(ui->user, StringView(c.text.Format("detail.body", "Body: {0}", bodyArgs)));
    char value[64]{};
    std::snprintf(value, sizeof(value), "%.0f", chosen->height / 10000.0);
    const std::string_view heightArgs[]{value};
    ui->text(ui->user, StringView(c.text.Format("detail.height", "Height: {0}cm", heightArgs)));
}
if (chosen->petStage) {
    const std::string stage = StageName(c.text, chosen->petStage);
    const std::string_view stageArgs[]{stage};
    ui->text(ui->user, StringView(c.text.Format("detail.stage", "Stage: {0}", stageArgs)));
}
if (!chosen->elementNames.empty()) {
    std::string e = c.text.Text("detail.elements", "Elements: ");
    for (const auto& name : chosen->elementNames) e += name + " ";
    ui->text(ui->user, StringView(e));
}
if (!chosen->raceNames.empty()) {
    std::string rr = c.text.Text("detail.races", "Races: ");
    for (const auto& name : chosen->raceNames) rr += name + " ";
    ui->text(ui->user, StringView(rr));
}
if (!chosen->factorNames.empty()) {
    std::string factors = c.text.Text("detail.factors", "Factors: ");
    bool factorFirst = true;
    for (int pass = 0; pass < 2; ++pass)
        for (std::size_t i = 0; i < chosen->factorNames.size(); ++i) {
            const bool innate = i < chosen->factorInnate.size() && chosen->factorInnate[i];
            if (innate != (pass == 0)) continue;
            if (!factorFirst) factors += " / ";
            factorFirst = false;
            if (innate) factors += c.text.Text("detail.innate_prefix", "Innate·");
            factors += chosen->factorNames[i];
        }
    if (HAS_UI_FIELD(ui, text_wrapped)) ui->text_wrapped(ui->user, StringView(factors));
    else ui->text(ui->user, StringView(factors));
}
DrawTalentLines(ui, c, *chosen);
if (!chosen->laborGrades.empty()) {
    std::string lab = c.text.Text("detail.labor", "Homestead work grades: ");
    for (const auto& [id, laborGrade] : chosen->laborGrades)
        lab += std::string(laborName(id)) + " " + std::to_string(laborGrade) + "  ";
    ui->text(ui->user, StringView(lab));
}
ui->separator(ui->user);
                ui->text(ui->user, StringView(c.text.Text("capture.book", "Dex entry")));
                if (chosen->desc.empty()) ui->text(ui->user, StringView(c.text.Text("capture.no_desc", "No dex description available.")));
                else if (HAS_UI_FIELD(ui, text_wrapped)) ui->text_wrapped(ui->user, StringView(chosen->desc));
                else ui->text(ui->user, StringView(chosen->desc));
                    }
                }
            }
} else if (page == 2) {
 static constexpr std::array<std::int32_t, 9> laborOptions{1, 2, 3, 4, 5, 6, 7, 9, 11};
 auto laborName = [&](std::int32_t id) { return LaborName(c.text, id); };
 auto laborCount = [&](std::int32_t id) {
  int count = 0;
  for (const auto& entry : normalCaptures)
   for (const auto& [laborId, grade] : entry.laborGrades) if (laborId == id) { ++count; break; }
  return count;
 };
 std::size_t laborColumn = 0;
 for (const auto id : laborOptions) {
  const auto count = laborCount(id);
  if (laborColumn % 3 != 0 && HAS_UI_FIELD(ui, same_line)) ui->same_line(ui->user, 0, -1);
  ++laborColumn;
  const std::string label = LaborName(c.text, id) + " (" + std::to_string(count) + ")##skd-labor-" + std::to_string(id);
  if (ui->button(ui->user, StringView(label), 0, 0)) {
   selectedLabor = selectedLabor == id ? 0 : id;
   selectedNormal = 0;
   std::scoped_lock lock(c.mutex);
   c.selectedLabor = selectedLabor;
   c.selectedNormal = 0;
  }
 }
 std::vector<const CaptureEntry*> visible;
 for (const auto& entry : normalCaptures) {
  bool matches = false;
  if (selectedLabor != 0) for (const auto& [laborId, grade] : entry.laborGrades)
   if (laborId == selectedLabor) { matches = true; break; }
  if (matches) visible.push_back(&entry);
 }
 if (selectedLabor) {
  auto gradeFor = [&](const CaptureEntry* e) {
   for (const auto& [id, grade] : e->laborGrades) if (id == selectedLabor) return grade;
   return 0;
  };
  std::stable_sort(visible.begin(), visible.end(), [&](const CaptureEntry* a, const CaptureEntry* b) {
   return gradeFor(a) > gradeFor(b);
  });
 }
 std::string heading;
 const std::string laborHeading = selectedLabor ? LaborName(c.text, selectedLabor) : std::string{};
 const std::string headingCount = std::to_string(visible.size());
 if (selectedLabor) {
  const std::string_view headingArgs[]{laborHeading, headingCount};
  heading = c.text.Format("normal.heading.labor", "{0} · {1} Kibos", headingArgs);
 } else heading = c.text.Text("normal.heading", "Kibos");
 ui->text(ui->user, StringView(heading));
 if (normalCaptures.empty()) {
  ui->text(ui->user, StringView(c.text.Text("normal.empty", "No Kibos captured since this update.")));
 } else if (selectedLabor == 0) {
  ui->text(ui->user, StringView(c.text.Text("normal.choose_labor", "Choose a trade filter above first.")));
 } else if (visible.empty()) {
  ui->text(ui->user, StringView(c.text.Text("normal.empty_labor", "No captured Kibos use this trade.")));
 } else {
  ui->text(ui->user, StringView(c.text.Text("captures.hint", "Click a Kibo to expand details; click again to hide.")));
  for (const auto* pointer : visible) {
   const auto& entry = *pointer;
   std::string label2 = entry.name + " · Lv." + std::to_string(entry.lv) + " · " + entry.caughtAt;
   if (selectedLabor) for (const auto& [laborId, grade] : entry.laborGrades)
    if (laborId == selectedLabor) { label2 += " · " + std::string(laborName(selectedLabor)) + " "
     + std::to_string(grade); break; }
   label2 += TalentSuffix(c.text, entry);
if (entry.guid == selectedNormal) label2 = "▶ " + label2;
   label2 += "##skd-normal-" + std::to_string(entry.guid);
   if (ui->button(ui->user, StringView(label2), 0, 0)) {
    selectedNormal = selectedNormal == entry.guid ? 0 : entry.guid;
    std::scoped_lock lock(c.mutex);
    c.selectedNormal = selectedNormal;
   }
 if (entry.guid == selectedNormal) {
  const CaptureEntry* chosen2 = &entry;
  ui->separator(ui->user);
 const std::string nameArg2 = chosen2->name;
  const std::string_view nameArgs2[]{nameArg2};
  ui->text(ui->user, StringView(c.text.Format("capture.name", "Name: {0}", nameArgs2)));
  const std::string timeArg2 = chosen2->caughtAt;
  const std::string_view timeArgs2[]{timeArg2};
  ui->text(ui->user, StringView(c.text.Format("capture.time", "Recorded at: {0}", timeArgs2)));
  const std::string level2 = std::to_string(chosen2->lv),
      exp2 = std::to_string(chosen2->exp), rank2 = std::to_string(chosen2->rank);
  const std::string_view baseArgs2[]{level2, exp2, rank2};
  ui->text(ui->user, StringView(c.text.Format("capture.base",
      "Level {0} / EXP {1} / Rank {2}", baseArgs2)));
  const std::string favorLv2 = std::to_string(chosen2->favorLv),
      favorVal2 = std::to_string(chosen2->favorVal), grade2 = std::to_string(chosen2->grade);
  const std::string gradePrefix2 = GradePrefix(*chosen2);
  const std::string_view favorArgs2[]{favorLv2, favorVal2, grade2, gradePrefix2};
  ui->text(ui->user, StringView(c.text.Format("capture.favor",
      "Favor Lv.{0} ({1}) / Grade {3}{2}", favorArgs2)));
  if (chosen2->hasSix) {
   const auto sixNames = StatNames(c.text);
   ui->text(ui->user, StringView(c.text.Text("detail.six", "Six stats")));
   for (std::size_t i = 0; i < chosen2->six.size(); ++i) {
    static constexpr std::array<const char*, 9> letters{
        "F", "E", "D", "C", "B", "A", "S", "SS", "SSS"};
    const auto level = chosen2->gradeLevels[i];
    const char* letter = level >= 1 && level <= 9 ? letters[level - 1] : "";
    char line2[128]{};
    if (i == 3)
     std::snprintf(line2, sizeof(line2), "%s %s: %.1f%% + %.1f%%", letter, sixNames[i].c_str(),
         chosen2->six[i].base / 100.0f, chosen2->six[i].extra / 100.0f);
    else
     std::snprintf(line2, sizeof(line2), "%s %s: %.0f + %.0f", letter, sixNames[i].c_str(),
         chosen2->six[i].base, chosen2->six[i].extra);
    ui->text(ui->user, StringView(line2));
   }
  } else {
   ui->text(ui->user, StringView(c.text.Text("normal.no_six", "This Kibo has no six-stat data yet.")));
  }
  {
   if (chosen2->baseSpeed > 0.0f && chosen2->speed) {
    char value[64]{};
    std::snprintf(value, sizeof(value), "%.0f",
        std::floor(chosen2->baseSpeed * chosen2->speed / 10000.0 / 100.0 * 1.10));
    const std::string_view args[]{value};
    ui->text(ui->user, StringView(c.text.Format("detail.mount_speed", "Mount speed: {0}", args)));
} else if (chosen2->speed) {
    char value[64]{};
    std::snprintf(value, sizeof(value), "%.2f", chosen2->speed / 100.0);
    const std::string_view args[]{value};
    ui->text(ui->user, StringView(c.text.Format("detail.speed_multiplier", "Speed multiplier: {0}%", args)));
}
if (chosen2->height) {
    const std::string body = BodyName(c.text, chosen2->height);
    const std::string_view bodyArgs[]{body};
    ui->text(ui->user, StringView(c.text.Format("detail.body", "Body: {0}", bodyArgs)));
    char value[64]{};
    std::snprintf(value, sizeof(value), "%.0f", chosen2->height / 10000.0);
    const std::string_view heightArgs[]{value};
    ui->text(ui->user, StringView(c.text.Format("detail.height", "Height: {0}cm", heightArgs)));
}
if (chosen2->petStage) {
    const std::string stage = StageName(c.text, chosen2->petStage);
    const std::string_view stageArgs[]{stage};
    ui->text(ui->user, StringView(c.text.Format("detail.stage", "Stage: {0}", stageArgs)));
}
if (!chosen2->elementNames.empty()) {
    std::string e = c.text.Text("detail.elements", "Elements: ");
    for (const auto& name : chosen2->elementNames) e += name + " ";
    ui->text(ui->user, StringView(e));
   } else if (!chosen2->elements.empty()) {
    std::string e = c.text.Text("detail.element_ids", "Element IDs: ");
    for (auto id : chosen2->elements) e += std::to_string(id) + " ";
    ui->text(ui->user, StringView(e));
   }
   if (!chosen2->raceNames.empty()) {
    std::string rr = c.text.Text("detail.races", "Races: ");
    for (const auto& name : chosen2->raceNames) rr += name + " ";
    ui->text(ui->user, StringView(rr));
   } else if (!chosen2->races.empty()) {
    std::string rr = c.text.Text("detail.race_ids", "Race IDs: ");
    for (auto id : chosen2->races) rr += std::to_string(id) + " ";
    ui->text(ui->user, StringView(rr));
   }
   if (!chosen2->factorNames.empty()) {
    std::string factors = c.text.Text("detail.factors", "Factors: ");
    bool factorFirst = true;
    for (int pass = 0; pass < 2; ++pass)
     for (std::size_t i = 0; i < chosen2->factorNames.size(); ++i) {
      const bool innate = i < chosen2->factorInnate.size() && chosen2->factorInnate[i];
      if (innate != (pass == 0)) continue;
      if (!factorFirst) factors += " / ";
      factorFirst = false;
      if (innate) factors += c.text.Text("detail.innate_prefix", "Innate·");
      factors += chosen2->factorNames[i];
     }
    if (HAS_UI_FIELD(ui, text_wrapped)) ui->text_wrapped(ui->user, StringView(factors));
    else ui->text(ui->user, StringView(factors));
   }
   DrawTalentLines(ui, c, *chosen2);
if (!chosen2->laborGrades.empty()) {
    std::string lab = c.text.Text("detail.labor", "Homestead work grades: ");
    for (const auto& [id, grade] : chosen2->laborGrades)
     lab += std::string(laborName(id)) + " " + std::to_string(grade) + "  ";
    ui->text(ui->user, StringView(lab));
   }
  }
  ui->separator(ui->user);
  ui->text(ui->user, StringView(c.text.Text("capture.book", "Dex entry")));
  if (chosen2->desc.empty()) ui->text(ui->user, StringView(c.text.Text("capture.no_desc", "No dex description available.")));
  else if (HAS_UI_FIELD(ui, text_wrapped)) ui->text_wrapped(ui->user, StringView(chosen2->desc));
  else ui->text(ui->user, StringView(chosen2->desc));
 }

  }
            }
} else if (page == 3) {
 const std::string eggCount = std::to_string(eggCaptures.size());
  const std::string_view eggCountArgs[]{eggCount};
  std::string eggHeading = c.text.Format("egg.heading", "Hatched Kibos · {0}", eggCountArgs);
 ui->text(ui->user, StringView(eggHeading));
 if (eggCaptures.empty()) {
  ui->text(ui->user, StringView(c.text.Text("egg.empty", "No ordinary Kibos hatched since this update.")));
 } else {
  ui->text(ui->user, StringView(c.text.Text("captures.hint", "Click a Kibo to expand details; click again to hide.")));
  for (const auto& entry : eggCaptures) {
   std::string label3 = entry.name + " · Lv." + std::to_string(entry.lv) + " · " + entry.caughtAt;
   label3 += TalentSuffix(c.text, entry);
if (entry.guid == selectedEgg) label3 = "▶ " + label3;
   label3 += "##skd-egg-" + std::to_string(entry.guid);
   if (ui->button(ui->user, StringView(label3), 0, 0)) {
    selectedEgg = selectedEgg == entry.guid ? 0 : entry.guid;
    std::scoped_lock lock(c.mutex);
    c.selectedEgg = selectedEgg;
   }
 if (entry.guid == selectedEgg) {
  const CaptureEntry* chosen3 = &entry;
   ui->separator(ui->user);
   const std::string nameArg3 = chosen3->name;
   const std::string_view nameArgs3[]{nameArg3};
   ui->text(ui->user, StringView(c.text.Format("capture.name", "Name: {0}", nameArgs3)));
   const std::string timeArg3 = chosen3->caughtAt;
   const std::string_view timeArgs3[]{timeArg3};
   ui->text(ui->user, StringView(c.text.Format("capture.time", "Recorded at: {0}", timeArgs3)));
   const std::string baseLevel3 = std::to_string(chosen3->lv), baseExp3 = std::to_string(chosen3->exp), baseRank3 = std::to_string(chosen3->rank);
   const std::string_view baseArgs3[]{baseLevel3, baseExp3, baseRank3};
   ui->text(ui->user, StringView(c.text.Format("capture.base", "Level {0} / EXP {1} / Rank {2}", baseArgs3)));
   const std::string favorLv3 = std::to_string(chosen3->favorLv), favorVal3 = std::to_string(chosen3->favorVal), score3 = std::to_string(chosen3->grade);
   const std::string gradePrefix3 = GradePrefix(*chosen3);
   const std::string_view favorArgs3[]{favorLv3, favorVal3, score3, gradePrefix3};
   ui->text(ui->user, StringView(c.text.Format("capture.favor", "Favor Lv.{0} ({1}) / Grade {3}{2}", favorArgs3)));
   if (chosen3->hasSix) {
    const auto sixNames3 = StatNames(c.text);
    static constexpr std::array<const char*, 9> letters3{
        "F", "E", "D", "C", "B", "A", "S", "SS", "SSS"};
    ui->text(ui->user, StringView(c.text.Text("detail.six", "Six stats")));
    for (std::size_t i = 0; i < chosen3->six.size(); ++i) {
     const auto level3 = chosen3->gradeLevels[i];
     const char* letter3 = level3 >= 1 && level3 <= 9 ? letters3[level3 - 1] : "";
     char line3[128]{};
     if (i == 3)
      std::snprintf(line3, sizeof(line3), "%s %s: %.1f%% + %.1f%%", letter3, sixNames3[i].c_str(),
          chosen3->six[i].base / 100.0f, chosen3->six[i].extra / 100.0f);
     else
      std::snprintf(line3, sizeof(line3), "%s %s: %.0f + %.0f", letter3, sixNames3[i].c_str(),
          chosen3->six[i].base, chosen3->six[i].extra);
     ui->text(ui->user, StringView(line3));
    }
   }
   if (!chosen3->factorNames.empty()) {
    std::string factors3 = c.text.Text("detail.factors", "Factors: ");
    bool factorFirst = true;
    for (int pass = 0; pass < 2; ++pass)
     for (std::size_t i = 0; i < chosen3->factorNames.size(); ++i) {
      const bool innate = i < chosen3->factorInnate.size() && chosen3->factorInnate[i];
      if (innate != (pass == 0)) continue;
      if (!factorFirst) factors3 += " / ";
      factorFirst = false;
      if (innate) factors3 += c.text.Text("detail.innate_prefix", "Innate·");
      factors3 += chosen3->factorNames[i];
     }
    if (HAS_UI_FIELD(ui, text_wrapped)) ui->text_wrapped(ui->user, StringView(factors3));
    else ui->text(ui->user, StringView(factors3));
   }
   {
   if (chosen3->baseSpeed > 0.0f && chosen3->speed) {
    char value[64]{};
    std::snprintf(value, sizeof(value), "%.0f",
        std::floor(chosen3->baseSpeed * chosen3->speed / 10000.0 / 100.0 * 1.10));
    const std::string_view args[]{value};
    ui->text(ui->user, StringView(c.text.Format("detail.mount_speed", "Mount speed: {0}", args)));
} else if (chosen3->speed) {
    char value[64]{};
    std::snprintf(value, sizeof(value), "%.2f", chosen3->speed / 100.0);
    const std::string_view args[]{value};
    ui->text(ui->user, StringView(c.text.Format("detail.speed_multiplier", "Speed multiplier: {0}%", args)));
}
if (chosen3->height) {
    const std::string body = BodyName(c.text, chosen3->height);
    const std::string_view bodyArgs[]{body};
    ui->text(ui->user, StringView(c.text.Format("detail.body", "Body: {0}", bodyArgs)));
    char value[64]{};
    std::snprintf(value, sizeof(value), "%.0f", chosen3->height / 10000.0);
    const std::string_view heightArgs[]{value};
    ui->text(ui->user, StringView(c.text.Format("detail.height", "Height: {0}cm", heightArgs)));
}
if (chosen3->petStage) {
    const std::string stage = StageName(c.text, chosen3->petStage);
    const std::string_view stageArgs[]{stage};
    ui->text(ui->user, StringView(c.text.Format("detail.stage", "Stage: {0}", stageArgs)));
}
if (!chosen3->elementNames.empty()) {
    std::string e = c.text.Text("detail.elements", "Elements: ");
    for (const auto& name : chosen3->elementNames) e += name + " ";
    ui->text(ui->user, StringView(e));
   } else if (!chosen3->elements.empty()) {
    std::string e = c.text.Text("detail.element_ids", "Element IDs: ");
    for (auto id : chosen3->elements) e += std::to_string(id) + " ";
    ui->text(ui->user, StringView(e));
   }
   if (!chosen3->raceNames.empty()) {
    std::string rr = c.text.Text("detail.races", "Races: ");
    for (const auto& name : chosen3->raceNames) rr += name + " ";
    ui->text(ui->user, StringView(rr));
   } else if (!chosen3->races.empty()) {
    std::string rr = c.text.Text("detail.race_ids", "Race IDs: ");
    for (auto id : chosen3->races) rr += std::to_string(id) + " ";
    ui->text(ui->user, StringView(rr));
   }
   DrawTalentLines(ui, c, *chosen3);
if (!chosen3->laborGrades.empty()) {
    auto laborName = [&](int id) { return LaborName(c.text, id); };
    std::string lab = c.text.Text("detail.labor", "Homestead work grades: ");
    for (const auto& [id, grade] : chosen3->laborGrades)
     lab += std::string(laborName(id)) + " " + std::to_string(grade) + "  ";
    ui->text(ui->user, StringView(lab));
   }
  }
   ui->separator(ui->user);
   if (chosen3->desc.empty()) ui->text(ui->user, StringView(c.text.Text("capture.no_desc", "No dex description available.")));
   else if (HAS_UI_FIELD(ui, text_wrapped)) ui->text_wrapped(ui->user, StringView(chosen3->desc));
   else ui->text(ui->user, StringView(chosen3->desc));
 }

  }
            }
} else if (waiting) {
            ui->text(ui->user, StringView(c.text.Text("status.waiting", "Waiting for the game world...")));
        } else {
            const std::string date = snapshot.date;
            const std::string_view dateArgs[]{date};
            ui->text(ui->user, StringView(c.text.Format("status.date",
                "Date: {0} (local date, resets at 04:00)", dateArgs)));
            const std::string total = std::to_string(snapshot.total);
            const std::string_view totalArgs[]{total};
            ui->text(ui->user, StringView(c.text.Format("status.total",
                "Today's newly obtained special Kibos: {0}", totalArgs)));
            const std::string flash = std::to_string(snapshot.exact[1]),
                star = std::to_string(snapshot.exact[3]),
                color = std::to_string(snapshot.exact[0]),
                flashStar = std::to_string(snapshot.exact[4]),
                flashColor = std::to_string(snapshot.exact[2]);
            const std::string_view breakdownArgs[]{flash, star, color, flashStar, flashColor};
            ui->text(ui->user, StringView(c.text.Format("status.breakdown",
                "Flash {0} / Star {1} / Color {2} / Flash+Star {3} / Flash+Color {4}", breakdownArgs)));
            std::uint64_t eggSource = 0, wildSource = 0;
            std::array<std::uint64_t, 5> eggExact{}, wildExact{};
            std::uint64_t unknownSource = snapshot.total > snapshot.captures.size()
                ? snapshot.total - snapshot.captures.size() : 0;
            for (const auto& entry : snapshot.captures) {
                if (!entry.catchSourceKnown) ++unknownSource;
                else if (entry.catchLevel == 0) {
                    ++eggSource;
                    if (entry.special >= 1u && entry.special <= 5u) ++eggExact[entry.special - 1u];
                } else {
                    ++wildSource;
                    if (entry.special >= 1u && entry.special <= 5u) ++wildExact[entry.special - 1u];
                }
            }
            auto sourceBreakdown = [&](const std::array<std::uint64_t, 5>& exact) {
                const std::string flash = std::to_string(exact[1]), star = std::to_string(exact[3]),
                    color = std::to_string(exact[0]), flashStar = std::to_string(exact[4]),
                    flashColor = std::to_string(exact[2]);
                const std::string_view args[]{flash, star, color, flashStar, flashColor};
                return c.text.Format("status.breakdown",
                    "Flash {0} / Star {1} / Color {2} / Flash+Star {3} / Flash+Color {4}", args);
            };
            if (snapshot.total != 0u) {
                const std::string eggText = std::to_string(eggSource),
                    wildText = std::to_string(wildSource), unknownText = std::to_string(unknownSource);
                const std::string_view capturedArgs[]{wildText};
                ui->text(ui->user, StringView(c.text.Format("status.captured_specials",
                    "Newly captured special Kibos today: {0}", capturedArgs)));
                ui->text(ui->user, StringView(sourceBreakdown(wildExact)));
                const std::string_view hatchedArgs[]{eggText};
                ui->text(ui->user, StringView(c.text.Format("status.hatched_specials",
                    "Newly hatched special Kibos today: {0}", hatchedArgs)));
                ui->text(ui->user, StringView(sourceBreakdown(eggExact)));
                if (unknownSource != 0u) {
                    const std::string_view unknownArgs[]{unknownText};
                    ui->text(ui->user, StringView(c.text.Format("status.unknown_specials",
                        "Source unknown: {0}", unknownArgs)));
                }
            }
            if (snapshot.total == 0u)
                ui->text(ui->user, StringView(c.text.Text("status.none", "No new special Kibos today yet.")));
            const std::string normalKills = std::to_string(snapshot.normalKills),
                eliteKills = std::to_string(snapshot.eliteKills),
                bossKills = std::to_string(snapshot.bossKills);
            const std::string_view normalArgs[]{normalKills};
            ui->text(ui->user, StringView(c.text.Format("status.normal_kills",
                "Normal Kibos defeated today: {0}", normalArgs)));
            const std::string_view eliteArgs[]{eliteKills};
            ui->text(ui->user, StringView(c.text.Format("status.elite_kills",
                "Elite Kibos defeated today: {0}", eliteArgs)));
            const std::string_view bossArgs[]{bossKills};
            ui->text(ui->user, StringView(c.text.Format("status.boss_kills",
                "Boss Kibos defeated today: {0}", bossArgs)));
            const std::string hatchTotal = std::to_string(eggSource + eggCaptures.size()),
                hatchSpecial = std::to_string(eggSource), hatchNormal = std::to_string(eggCaptures.size());
            const std::string_view hatchArgs[]{hatchTotal, hatchSpecial, hatchNormal};
            ui->text(ui->user, StringView(c.text.Format("status.hatch_summary",
                "Eggs hatched today: {0} (special {1}, ordinary {2})", hatchArgs)));
            if (snapshot.baseline) {
                const std::string baseline = std::to_string(baselineCount);
                const std::string_view baselineArgs[]{baseline};
                ui->text(ui->user, StringView(c.text.Format("status.baseline",
                    "Baseline: {0} existing special Kibos are not counted today.", baselineArgs)));
            }
            ui->separator(ui->user);
            ui->text(ui->user, StringView(c.text.Text("status.help",
                "Recording starts at first run; saved across restarts. Only newly obtained special Kibos count.")));
        }
    } catch (...) {}
}

} // namespace

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1* descriptor) {
    if (!descriptor || descriptor->struct_size < sizeof(*descriptor) ||
        descriptor->api_major != CABBIRD_PLUGIN_API_V1_MAJOR)
        return MakeStatus(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *descriptor = {sizeof(*descriptor), CABBIRD_PLUGIN_API_V1_MAJOR, CABBIRD_PLUGIN_API_V1_MINOR,
        StringView("cabbird.special-kibo-daily"), StringView("Kibo Daily"),
        StringView("custom"), StringView("1.0.0"), Load, Start, Stop, Unload, Update, Draw};
    return Ok();
}
