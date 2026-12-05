// plugin.cpp -- the export of the pets and the goods of the player.
//
// The game keeps its own stores in its Lua: the bag of the player, the house
// of the farm, the store of the pets and the tables that name them.  The
// scripts of the export read those stores and write the data down as JSON,
// and they are run in the Lua of the game through its own manager.
//
// The work of the plugin is small: it runs the scripts, one step per frame,
// and it writes down what they give back.  The scripts are the ones of the
// AzurLua mod "home.inventory", unchanged.
//
// DOMAIN: every call of the game runs inside the game's own thread, through
// the runtime callback of the host.  The window is another thread and it
// reads the report the export left, which is held under a lock.

#include "cabbird/plugin_support/automation.hpp"
#include "cabbird/sdk/cabbird_sdk.h"
#include "cabbird/sdk/cpp.hpp"
#include "cabbird/sdk/localization.hpp"
#include "cabbird/sdk/config_save_queue.hpp"

#include "KiboReleaseLuaScripts.hpp"

#include "release_assist.hpp"
#include "release_scan.hpp"

#include <nlohmann/json.hpp>

#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {
namespace sdk = cabbird::sdk;
using namespace cabbird::plugins;
using namespace cabbird::plugins::automation;
using sdk::Host;
using sdk::StringView;
using sdk::Succeeded;

constexpr auto kId = "cabbird.kibo-release";
constexpr auto kName = "Kibo Release";
constexpr auto kLuaManager = "Lens.Framework.Managers.LuaManager";

// The document of the settings of the plugin.
constexpr auto kConfig = "settings";

// The schema of that document.
constexpr auto kConfigSchema = R"json({
  "type": "object",
  "properties": {
    "autoRefresh": { "type": "boolean" },
    "refreshSeconds": { "type": "integer", "minimum": 5, "maximum": 300 },
    "release": { "type": "object" }
  }
})json";

// Reads a document of the plugin, and gives an empty one when the document
// is not of the shape that is wanted.
nlohmann::json ReadDocument(const std::string& text) {
    if (text.empty()) return nlohmann::json::object();
    try {
        return nlohmann::json::parse(text);
    } catch (...) {
        return nlohmann::json::object();
    }
}

struct Settings final {
    // Whether the data is written down again and again while the game runs.
    bool autoRefresh{false};
    // How often it is written down, in seconds.
    std::uint32_t refreshSeconds{10};

    // The rules of the release assistant.
    std::string release;
    std::string to_json() const {
        nlohmann::json document;
        document["autoRefresh"] = autoRefresh;
        document["refreshSeconds"] = refreshSeconds;
        document["release"] = ReadDocument(release);
        return document.dump();
    }
    void from_json(const std::string& text) {
        const auto document = ReadDocument(text);
        if (!document.is_object()) return;
        const auto refresh = document.find("autoRefresh");
        if (refresh != document.end() && refresh->is_boolean())
            autoRefresh = refresh->get<bool>();
        const auto seconds = document.find("refreshSeconds");
        if (seconds != document.end() && seconds->is_number_integer()) {
            const auto value = seconds->get<int>();
            if (value >= 5 && value <= 300) refreshSeconds = static_cast<std::uint32_t>(value);
        }
        const auto rules = document.find("release");
        if (rules != document.end() && rules->is_object()) release = rules->dump();
    }
};

// What the export is doing and what it has done.
struct Report final {
    // idle, exporting, done or failed.
    std::string stage{"idle"};
    // The name of the step that runs now.
    std::string step{};
    // The number of the kinds of goods and of the pets of the last export.
    std::string goods{};
    std::string pets{};
    std::string species{};
    // The identity of the player, for the files of two accounts do not mix.
    std::string uid{};
    // Why the export failed, if it did.
    std::string error{};
    // How many times the data was written down.
    std::uint32_t exports{};

    std::string summary(const sdk::Localizer& text) const {
        if (stage == "failed") {
            const std::array<std::string_view, 1> values{error};
            return text.Format("export.summary.failed", "the export failed: {0}", values);
        }
        if (stage == "done") {
            const std::array<std::string_view, 4> values{uid, goods, pets, species};
            return text.Format("export.summary.done",
                "UID {0} · goods {1} kinds · pets {2} ({3} kinds)", values);
        }
        if (stage == "exporting") {
            const std::array<std::string_view, 1> values{step};
            return text.Format("export.summary.exporting", "the export runs: {0}", values);
        }
        // Nothing is said before there is something to say, for a text that
        // says nothing is a text that is of no use to the player.
        return {};
    }
};

// One row of the list of the pets.
struct ReleaseRow final {
    // The place of the pet in the list of the pets of the scan.
    std::size_t index{};
    std::uint64_t guid{};
    std::string name;
    // The tier of the pet, and the text of it.
    int tier{};
    std::string tierText;
    std::string reasons;
};

struct Context final {
    explicit Context(const CabbirdHostApiV1* host) : text(host) {}
    cabbird::sdk::Localizer text;
    const CabbirdCoreServiceV1* core{};
    const CabbirdIl2CppServiceV1* il2cpp{};
    const CabbirdUnityMetadataServiceV1* metadata{};
    const CabbirdWindowServiceV1* windows{};
    const CabbirdConfigServiceV1* config{};
    const CabbirdPluginStateServiceV1* state{};
    // The worker of the host, for the files of the export are written there
    // and not in the game callback.
    const CabbirdSchedulerServiceV1* scheduler{};
    CabbirdGenerationHandleV1 window{};
    Metadata methods;
    cabbird::sdk::ConfigSaveQueue saves;
    std::wstring stateDirectory{};
    // The method that runs a piece of the Lua of the game.
    const cabbird::plugins::automation::Method* luaDoString{};
    // The step of the export that runs now.
    int step{};
    // The time the last export ended, for the timer of the refresh.
    // When the last attempt at the export was made, and not when it
    // succeeded, for the game is not ready at the beginning and the write
    // fails then.
    ULONGLONG lastAttempt{};
    // The last data that was written down, for it is not written twice.
    std::string lastGoods;
    std::string lastPets;
    Settings settings;
    std::mutex stateMutex;
    Report report;
    std::atomic_bool running{false};
    std::atomic_bool requested{false};

    // The release assistant.
    //
    // The pets of the warehouse are read in the game domain, and the rules
    // are worked out there too, for the list is shown in the window and the
    // window is another thread.
    ::homeinventory::release::Config releaseConfig;
    // The tables of the last scan, for the rules may be told again without
    // reading the warehouse once more.
    ::homeinventory::release::Tables releaseTables;
    std::vector<::homeinventory::release::Pet> releasePets;
    std::vector<::homeinventory::release::Verdict> releaseVerdicts;
    // Whether the pet of the row is chosen to be given away.
    std::vector<int> releaseChosen;
    // The rows of the list, as they are shown.  They are built when the scan
    // is done and when the filter is changed, and not on every frame.
    std::vector<ReleaseRow> releaseRows;
    // The tier the list is filtered by, or -1 for all of them.
    int releaseTierFilter{-1};
    // The text the list is searched by.
    char releaseSearch[64]{};
    // How many pets of the warehouse there are in every tier.
    std::uint32_t releaseTierCounts[4]{};
    // idle, scanning, ready, sending or failed.
    std::string releaseStage{"idle"};
    std::string releaseStatus{};
    // The pets that are given away now, and the answer of the server.
    std::vector<std::uint64_t> releasePending;
    ULONGLONG releaseDeadline{};
    std::atomic_bool releaseScanRequested{false};
    std::atomic_bool releaseDoRequested{false};
    // When the scan of the warehouse is to be tried again, and until when
    // it is to be tried, for the metadata of the game is not all there
    // while the game is loading.
    ULONGLONG releaseScanRetry{};
    ULONGLONG releaseScanDeadline{};
    // The probe of the network of the game.
    // The names of the pets that are to be given away, for the warning.
    std::vector<std::string> releasePendingNames;
    // Whether the pets are to be given away on the next press of the button.
    // The button asks twice, for the giving away of a pet cannot be undone.
    bool releaseArmed{false};
};

// The rows of the list of the pets are built from the pets of the scan.
void RebuildReleaseRows(Context& c);

std::atomic<Context*> g_active{};

inline CabbirdStatusV1 Success() { return {CABBIRD_STATUS_V1_OK, 0, {nullptr, 0}}; }

// Runs a piece of the Lua of the game and reads the string it gives back.
//
// The scripts of the export give their result in the first element of the
// array the Lua manager returns.
std::string RunLua(const Runtime& r, const cabbird::plugins::automation::Method* doString,
                   std::string_view source) {
    if (!doString) return {};
    auto& api = r.Functions();
    Root script(r, api.il2cpp_string_new(source.data()));
    if (!script.get()) return {};
    void* arguments[]{script.get()};
    cabbird::plugins::automation::Object* raw{};
    if (!r.Invoke(doString, nullptr, arguments, &raw) || raw == nullptr) return {};
    Root response(r, raw);
    if (!response.get()) return {};
    if (api.il2cpp_array_length(response.get()) == 0) return {};
    // The first element of the array is the string of the result.  It is read
    // through the array itself, for the layout of the elements is not a
    // public contract.
    Metadata methods;
    const auto* getValue = methods.Member(r, response.get(), "GetValue", "System.Object",
                                          {"System.Int32"});
    std::int32_t index = 0;
    void* indexArguments[]{&index};
    Root value(r, methods.Invoke(r, getValue, response.get(), indexArguments));
    if (!value.get()) return {};
    auto* text = api.il2cpp_string_chars(value.get());
    const auto textLength = api.il2cpp_string_length(value.get());
    if (!text || textLength <= 0) return {};
    std::string result;
    result.reserve(static_cast<std::size_t>(textLength));
    for (std::int32_t at = 0; at < textLength; ++at) {
        const auto unit = static_cast<char16_t>(text[at]);
        if (unit < 0x80) {
            result.push_back(static_cast<char>(unit));
        } else if (unit < 0x800) {
            result.push_back(static_cast<char>(0xc0 | (unit >> 6)));
            result.push_back(static_cast<char>(0x80 | (unit & 0x3f)));
        } else {
            result.push_back(static_cast<char>(0xe0 | (unit >> 12)));
            result.push_back(static_cast<char>(0x80 | ((unit >> 6) & 0x3f)));
            result.push_back(static_cast<char>(0x80 | (unit & 0x3f)));
        }
    }
    return result;
}

// The reason the server gives for a refusal, in the words of the player.
std::string ReleaseErrorText(const sdk::Localizer& text, int code) {
    switch (code) {
        case 10811:
            return text.Text("release.error.not_exist", "the pet is not there");
        case 10846:
            return text.Text("release.error.not_sent", "the request did not go out");
        case 10979:
            return text.Text("release.error.cannot_release", "the pet cannot be given away");
        case 10557:
            return text.Text("release.error.too_many", "too many pets at once");
        case 10830:
            return text.Text("release.error.locked", "the pet is locked");
        case 10879:
            return text.Text("release.error.at_work", "the pet is at work");
        case 10560:
            return text.Text("release.error.on_hero", "the pet is bound to a hero");
        case 10820:
            return text.Text("release.error.in_battle", "the pet is in a battle");
        case 10561:
            return text.Text("release.error.on_the_wheel", "the pet is on the wheel of a mount");
        case 10559:
            return text.Text("release.error.of_another_kind", "the pet is of another kind");
        default:
            return "the server refused: the code is " + std::to_string(code);
    }
}

// The name of a value in the JSON of the export, as the script of the mod
// takes it out of it.
std::string FieldOf(const std::string& json, const char* key) {
    const std::string needle = std::string("\"") + key + "\":";
    const auto at = json.find(needle);
    if (at == std::string::npos) return {};
    auto index = at + needle.size();
    while (index < json.size() && (json[index] == ' ' || json[index] == '\t')) ++index;
    if (index >= json.size()) return {};
    if (json[index] == '"') {
        const auto end = json.find('"', index + 1);
        if (end == std::string::npos) return {};
        return json.substr(index + 1, end - index - 1);
    }
    const auto end = json.find_first_of(",}\n", index);
    return json.substr(index, end == std::string::npos ? std::string::npos : end - index);
}

// Makes the directory of a path, and the directories above it.
bool MakeDirectory(const std::wstring& path) {
    auto index = path.find_first_of(L"\\/");
    while (index != std::wstring::npos) {
        const auto part = path.substr(0, index);
        if (!part.empty()) ::CreateDirectoryW(part.c_str(), nullptr);
        index = path.find_first_of(L"\\/", index + 1);
    }
    return ::CreateDirectoryW(path.c_str(), nullptr) != 0 ||
           ::GetLastError() == ERROR_ALREADY_EXISTS;
}

// One file of the export, held until the worker of the host writes it.
struct ExportFile final {
    std::wstring directory;
    std::wstring path;
    std::string data;
};

// Writes one file of the export, in the worker domain.
//
// The file is not written in the game callback: the game domain must not do
// file I/O, and the host refuses its own state service there for the same
// reason. The game domain only makes the document and hands it over.
void CABBIRD_CALL ExportWriteTask(void* raw, CabbirdGenerationHandleV1) noexcept {
    std::unique_ptr<ExportFile> job(static_cast<ExportFile*>(raw));
    if (!job) return;
    try {
        if (!MakeDirectory(job->directory)) return;
        std::ofstream stream(job->path, std::ios::binary | std::ios::trunc);
        if (!stream) return;
        stream.write(job->data.data(), static_cast<std::streamsize>(job->data.size()));
    } catch (...) {
    }
}

// Writes one file of the export.  The files of two accounts do not mix, for
// they are put in a directory of their own.
bool WriteExport(Context& c, const std::string& uid, const char* name, const std::string& data) {
    if (c.stateDirectory.empty() || !c.scheduler || !c.scheduler->schedule) return false;
    std::unique_ptr<ExportFile> job(new (std::nothrow) ExportFile());
    if (!job) return false;
    job->directory = c.stateDirectory;
    if (!uid.empty()) {
        job->directory += std::wstring(uid.begin(), uid.end());
        job->directory += L'\\';
    }
    job->path = job->directory + std::wstring(name, name + std::strlen(name));
    job->data = data;
    CabbirdGenerationHandleV1 task{};
    const auto status = c.scheduler->schedule(c.scheduler->user, 0, ExportWriteTask, job.get(), &task);
    if (!Succeeded(status)) return false;
    job.release();
    return true;
}
// Whether the game has not told the plugin yet what it has, for the game
// is still loading and the metadata of it is not all there.
bool MetadataMissing(const std::string& why) {
    return why.find("type unavailable") != std::string::npos ||
           why.find("method shape unavailable") != std::string::npos;
}


// The scan of the release assistant.
//
// The pets of the warehouse are read in the game domain, and the rules are
// worked out there, for the list is shown in the window and the window is
// another thread.
CabbirdStatusV1 ReleaseScanStep(void* user, const CabbirdIl2CppApiV1* api) noexcept {
    auto& c = *static_cast<Context*>(user);
    try {
        const Runtime runtime(*api);
        auto* manager = c.methods.Find(runtime, kLuaManager);
        const auto* doString = c.methods.Resolve(runtime, manager, "DoString", "System.Object[]",
                                                 {"System.String"}, true);
        if (!doString) {
            std::scoped_lock lock(c.stateMutex);
            c.releaseStage = "failed";
            c.releaseStatus = c.text.Text("release.status.no_lua",
                "the Lua of the game is not there");
            return Success();
        }
        const auto script = std::string(cabbird::plugins::homeinventory::scripts::krelease_scan);
        const auto result = RunLua(runtime, doString, script);
        if (result.empty()) {
            std::scoped_lock lock(c.stateMutex);
            c.releaseStage = "failed";
            c.releaseStatus = c.text.Text("release.status.scan_empty",
                "the scan gave nothing back");
            return Success();
        }
        std::vector<::homeinventory::release::Pet> pets;
        ::homeinventory::release::Tables tables;
        std::string error;
        if (!::homeinventory::release::ParseScan(result, pets, tables, error)) {
            std::scoped_lock lock(c.stateMutex);
            c.releaseStage = "failed";
            c.releaseStatus = c.text.Text("release.status.scan_failed",
                "the warehouse could not be read");
            return Success();
        }
        {
            std::scoped_lock lock(c.stateMutex);
            c.releaseTables = tables;
        }
        const auto verdicts = ::homeinventory::release::JudgeAll(c.releaseConfig, tables, pets);
        std::scoped_lock lock(c.stateMutex);
        c.releasePets = std::move(pets);
        c.releaseVerdicts = verdicts;
        c.releaseChosen.assign(c.releasePets.size(), 0);
        c.releaseStage = "ready";
        {
            const auto count = std::to_string(c.releasePets.size());
            const std::array<std::string_view, 1> values{count};
            c.releaseStatus = c.text.Format("release.status.warehouse",
                "the warehouse holds {0} pets", values);
        }
        RebuildReleaseRows(c);
        if (c.core && c.core->log) {
            std::size_t counts[4]{};
            for (const auto& verdict : verdicts) {
                switch (verdict.tier) {
                    case ::homeinventory::release::Tier::HardProtect: ++counts[0]; break;
                    case ::homeinventory::release::Tier::ValueProtect: ++counts[1]; break;
                    case ::homeinventory::release::Tier::FodderOptional: ++counts[2]; break;
                    case ::homeinventory::release::Tier::SafeRelease: ++counts[3]; break;
                }
            }
            const std::string detail = "KiboRelease: the release assistant read " +
                std::to_string(c.releasePets.size()) + " pets: " + std::to_string(counts[0]) +
                " hard, " + std::to_string(counts[1]) + " value, " + std::to_string(counts[2]) +
                " fodder, " + std::to_string(counts[3]) + " safe";
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(detail));
            // The reasons of the first level, and how many there are of each.
            // They are the ones that tell a rule that is too wide from a rule
            // that is right.
            std::map<std::string, std::size_t> byReason;
            for (const auto& verdict : verdicts) {
                if (verdict.tier != ::homeinventory::release::Tier::HardProtect) continue;
                for (const auto& reason : verdict.reasons) ++byReason[reason.key];
            }
            for (const auto& entry : byReason) {
                const std::string line = "KiboRelease: the reason " + entry.first + " holds " +
                    std::to_string(entry.second) + " pets";
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(line));
            }
        }
        return Success();
    } catch (const std::exception& e) {
        const std::string why = e.what();
        // The metadata of the game is not all there while the game is
        // loading, and the scan waits for it instead of failing.
        if (MetadataMissing(why)) {
            std::scoped_lock lock(c.stateMutex);
            if (c.releaseScanDeadline == 0) c.releaseScanDeadline = GetTickCount64() + 30000;
            c.releaseStage = "scanning";
            c.releaseStatus = c.text.Text("release.status.waiting_game",
                "the game is still loading, the warehouse is read again in a moment");
            c.releaseScanRetry = GetTickCount64() + 1000;
            return Success();
        }
        std::scoped_lock lock(c.stateMutex);
        c.releaseStage = "failed";
        c.releaseStatus = c.text.Text("release.status.unexpected", "unexpected failure");
        if (c.core && c.core->log) {
            const std::string detail =
                std::string("KiboRelease: the scan of the warehouse failed: ") + why;
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(detail));
        }
        return Success();
    } catch (...) {
        std::scoped_lock lock(c.stateMutex);
        c.releaseStage = "failed";
        c.releaseStatus = c.text.Text("release.status.unexpected", "unexpected failure");
        return Success();
    }
}

// Gives the pets that were chosen away.
//
// The message of the game is sent in the Lua of the game, and the answer of
// the server is read with the script of the check, the same way the answer of
// a catch is read.
CabbirdStatusV1 ReleaseDoStep(void* user, const CabbirdIl2CppApiV1* api) noexcept {
    auto& c = *static_cast<Context*>(user);
    try {
        const Runtime runtime(*api);
        auto* manager = c.methods.Find(runtime, kLuaManager);
        const auto* doString = c.methods.Resolve(runtime, manager, "DoString", "System.Object[]",
                                                 {"System.String"}, true);
        if (!doString) {
            std::scoped_lock lock(c.stateMutex);
            c.releaseStage = "failed";
            c.releaseStatus = c.text.Text("release.status.no_lua",
                "the Lua of the game is not there");
            return Success();
        }
        std::vector<std::uint64_t> pending;
        {
            std::scoped_lock lock(c.stateMutex);
            pending = c.releasePending;
            c.releaseStage = "sending";
            const auto count = std::to_string(pending.size());
            const std::array<std::string_view, 1> values{count};
            c.releaseStatus = c.text.Format("release.status.sending",
                "the game is asked to give {0} pets away", values);
        }
        // The ids of the pets are given to the script as they are, for they
        // are sixty-four bits and they must not go through a float.
        std::string ids;
        for (const auto guid : pending) {
            if (!ids.empty()) ids += ",";
            ids += std::to_string(guid);
        }
        std::string script = std::string(cabbird::plugins::homeinventory::scripts::krelease_do);
        const auto at = script.find("SCRIPT_IDS");
        if (at != std::string::npos) script.replace(at, 10, ids);
        const auto result = RunLua(runtime, doString, script);
        // The state of the request is kept in the loaded packages of the game,
        // for every script the game runs has a world of its own.
        const std::string stateScript =
            "local s = package.loaded['__home_inv_release']\n"
            "if type(s) ~= 'table' then return '' end\n"
            "local parts = {}\n"
            "for k, v in pairs(s) do\n"
            "  if type(k) == 'string' and k ~= 'texts' and k ~= 'originals' then\n"
            "    parts[#parts + 1] = tostring(k) .. '=' .. tostring(v)\n"
            "  end\n"
            "end\n"
            "table.sort(parts)\n"
            "return table.concat(parts, ',')\n";
        const auto state = RunLua(runtime, doString, stateScript);
        if (c.core && c.core->log) {
            const std::string detail = "KiboRelease: the release of the pets: " + result;
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(detail));
        }
        if (result.empty() || result.rfind("asked", 0) != 0) {
            std::scoped_lock lock(c.stateMutex);
            c.releaseStage = "failed";
            c.releaseStatus = c.text.Text("release.status.not_taken",
                "the game did not take the request");
            return Success();
        }
        c.releaseDeadline = GetTickCount64() + 15000;
        return Success();
    } catch (const std::exception& e) {
        {
            std::scoped_lock lock(c.stateMutex);
            c.releaseStage = "failed";
            c.releaseStatus = c.text.Text("release.status.unexpected", "unexpected failure");
            if (c.core && c.core->log) {
                const std::string detail =
                    std::string("KiboRelease: the release of the pets failed: ") + e.what();
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(detail));
            }
        }
        return Success();
    } catch (...) {
        std::scoped_lock lock(c.stateMutex);
        c.releaseStage = "failed";
        c.releaseStatus = c.text.Text("release.status.unexpected", "unexpected failure");
        return Success();
    }
}


CabbirdStatusV1 ReleaseCheckStep(void* user, const CabbirdIl2CppApiV1* api) noexcept {
    auto& c = *static_cast<Context*>(user);
    try {
        const Runtime runtime(*api);
        auto* manager = c.methods.Find(runtime, kLuaManager);
        const auto* doString = c.methods.Resolve(runtime, manager, "DoString", "System.Object[]",
                                                 {"System.String"}, true);
        if (!doString) return Success();
        const auto result = RunLua(runtime, doString,
                                   cabbird::plugins::homeinventory::scripts::krelease_check);
        if (result.empty()) {
            if (c.core && c.core->log) {
                const std::string detail =
                    "KiboRelease: the release of the pets: the answer of the check is nothing";
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(detail));
            }
            return Success();
        }
        // The answer is "done|code|count|asked".
        std::vector<std::string> parts;
        std::size_t at = 0;
        while (true) {
            const auto bar = result.find('|', at);
            if (bar == std::string::npos) { parts.push_back(result.substr(at)); break; }
            parts.push_back(result.substr(at, bar - at));
            at = bar + 1;
        }
        if (parts.size() < 3) {
            if (c.core && c.core->log) {
                const std::string detail =
                    "KiboRelease: the release of the pets: the answer has too few parts: " + result;
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(detail));
            }
            return Success();
        }

        if (c.core && c.core->log) {
            const auto answer = std::atoi(parts.size() > 1 ? parts[1].c_str() : "0");
            if (answer != 0) {
                const std::string detail =
                    "KiboRelease: the release of the pets: the server refused: " + result;
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(detail));
            }
        }
        const auto done = parts[0] == "true";
        if (!done) {
            if (GetTickCount64() >= c.releaseDeadline) {
                std::scoped_lock lock(c.stateMutex);
                c.releaseStage = "failed";
                c.releaseStatus = c.text.Text("release.status.no_answer",
                    "the server did not answer");
                if (c.core && c.core->log) {
                    const std::string detail =
                        "KiboRelease: the release of the pets: the server did not answer: " + result;
                    c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(detail));
                }
            }
            return Success();
        }
        const auto code = std::atoi(parts[1].c_str());
        const auto count = std::atoi(parts[2].c_str());

        // The pets that are gone are named in the last part of the answer, for
        // the server may have taken some of them and refused the others.
        std::vector<std::uint64_t> gone;
        if (parts.size() > 5 && !parts[5].empty()) {
            const std::string text = parts[5];
            std::size_t from = 0;
            while (from < text.size()) {
                const auto comma = text.find(',', from);
                const auto piece = text.substr(from, comma == std::string::npos ? comma : comma - from);
                if (!piece.empty()) {
                    try {
                        gone.push_back(std::stoull(piece));
                    } catch (...) {
                    }
                }
                if (comma == std::string::npos) break;
                from = comma + 1;
            }
        }

        std::scoped_lock lock(c.stateMutex);
        if (code != 0) {
            // Some of the pets were refused.
            const auto reason = ReleaseErrorText(c.text, code);
            if (!gone.empty()) {
                c.releaseStage = "ready";
                const auto given = std::to_string(gone.size());
                const std::array<std::string_view, 2> values{given, reason};
                c.releaseStatus = c.text.Format("release.status.gave_some",
                    "the server gave {0} pets away and refused the rest: {1}", values);
            } else {
                c.releaseStage = "failed";
                c.releaseStatus = reason;
            }
            if (c.core && c.core->log) {
                std::string detail = "KiboRelease: the release of the pets: the server refused: ";
                detail += reason;
                detail += " | ";
                detail += parts.size() > 4 ? parts[4] : "";
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(detail));
            }
        } else {
            c.releaseStage = "ready";
            const auto countText = std::to_string(count);
            const std::array<std::string_view, 1> values{countText};
            c.releaseStatus = c.text.Format("release.status.gave_all",
                "the server gave {0} pets away", values);
        }
        // The pets that are gone are taken off the list.
        if (!gone.empty()) {
            std::vector<::homeinventory::release::Pet> pets;
            std::vector<::homeinventory::release::Verdict> verdicts;
            std::vector<int> chosen;
            for (std::size_t index = 0; index < c.releasePets.size(); ++index) {
                const auto& pet = c.releasePets[index];
                if (std::find(gone.begin(), gone.end(), pet.guid) != gone.end()) continue;
                pets.push_back(pet);
                verdicts.push_back(c.releaseVerdicts[index]);
                chosen.push_back(c.releaseChosen[index]);
            }
            c.releasePets = std::move(pets);
            c.releaseVerdicts = std::move(verdicts);
            c.releaseChosen = std::move(chosen);
        }
        c.releasePending.clear();
        if (c.core && c.core->log) {
            const std::string detail = "KiboRelease: the release of the pets: " + c.releaseStatus;
            c.core->log(c.core->user,
                        code == 0 ? CABBIRD_CORE_LOG_LEVEL_V1_INFO : CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                        StringView(detail));
        }
        return Success();
    } catch (const std::exception& e) {
        if (c.core && c.core->log) {
            const std::string detail =
                std::string("KiboRelease: the release of the pets: the check failed: ") + e.what();
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(detail));
        }
        return Success();
    } catch (...) {
        if (c.core && c.core->log) {
            const std::string detail =
                "KiboRelease: the release of the pets: the check failed in an unknown way";
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(detail));
        }
        return Success();
    }
}

// The text of a reason of the rules.
//
// The rules name their texts by a key, for the key is known at the run and
// not at the compile.  The catalog of the plugin has the Chinese of every
// reason, and the English of it is the fallback of the call.
std::string ReasonText(const sdk::Localizer& text, const std::string& key,
                        const std::vector<std::string_view>& arguments) {
    if (key == "release.reason.exempt_box")
        return text.Text("release.reason.exempt_box", "a house that is not looked at");
    if (key == "release.reason.ranch")
        return text.Text("release.reason.ranch", "at work in the pasture");
    if (key == "release.reason.home")
        return text.Text("release.reason.home", "at work in the homestead");
    if (key == "release.reason.show")
        return text.Text("release.reason.show", "on a stand");
    if (key == "release.reason.hero")
        return text.Text("release.reason.hero", "bound to a hero");
    if (key == "release.reason.roulette")
        return text.Text("release.reason.roulette", "on the wheel of a mount");
    if (key == "release.reason.locked")
        return text.Text("release.reason.locked", "locked");
    if (key == "release.reason.special")
        return text.Text("release.reason.special", "of another colour");
    if (key == "release.reason.fed")
        return text.Text("release.reason.fed", "a fruit was given for it");
    if (key == "release.reason.raised")
        return text.Text("release.reason.raised", "it was raised by hand");
    if (key == "release.reason.starter")
        return text.Text("release.reason.starter", "one of the first pets of the game");
    if (key == "release.reason.whitelist")
        return text.Text("release.reason.whitelist", "of a species that is kept");
    if (key == "release.reason.game_says_no")
        return text.Text("release.reason.game_says_no", "the game says it cannot be given away");
    if (key == "release.reason.protected_name")
        return text.Text("release.reason.protected_name", "the player keeps it");
    if (key == "release.reason.ss")
        return text.Text("release.reason.ss", "of SS or SSS");
    if (key == "release.reason.doubles")
        return text.Text("release.reason.doubles", "of two S or better");
    if (key == "release.reason.fastest")
        return text.Text("release.reason.fastest", "the fastest mount of its species");
    if (key == "release.reason.one_gold")
        return text.Text("release.reason.one_gold", "one gold word");
    if (key == "release.reason.one_s")
        return text.Text("release.reason.one_s", "of one S");
    if (key == "release.reason.last_of_species")
        return text.Text("release.reason.last_of_species", "the last one of its species");
    if (key == "release.reason.favor" && arguments.size() >= 1) {
        const std::array<std::string_view, 1> values{arguments[0]};
        return text.Format("release.reason.favor", "favour {0}", values);
    }
    if (key == "release.reason.grade" && arguments.size() >= 1) {
        const std::array<std::string_view, 1> values{arguments[0]};
        return text.Format("release.reason.grade", "grade {0}", values);
    }
    if (key == "release.reason.gold" && arguments.size() >= 1) {
        const std::array<std::string_view, 1> values{arguments[0]};
        return text.Format("release.reason.gold", "{0} gold words", values);
    }
    if (key == "release.reason.labor" && arguments.size() >= 3) {
        const std::array<std::string_view, 3> values{arguments[0], arguments[1], arguments[2]};
        return text.Format("release.reason.labor", "{0} of the best {1} of the warehouse ({2})", values);
    }
    if (key == "release.reason.talent" && arguments.size() >= 1) {
        const std::array<std::string_view, 1> values{arguments[0]};
        return text.Format("release.reason.talent", "a talent of the third level: {0}", values);
    }
    if (key == "release.reason.talent_function" && arguments.size() >= 1) {
        const std::array<std::string_view, 1> values{arguments[0]};
        return text.Format("release.reason.talent_function", "a talent of its own: {0} Lv.3", values);
    }
    if (key == "release.reason.talent_weak" && arguments.size() >= 2) {
        const std::array<std::string_view, 2> values{arguments[0], arguments[1]};
        return text.Format("release.reason.talent_weak",
            "a talent of the third level, not of the best {0}: {1}", values);
    }
    if (key == "release.reason.mount_speed" && arguments.size() >= 1) {
        const std::array<std::string_view, 1> values{arguments[0]};
        return text.Format("release.reason.mount_speed", "a fast mount ({0}%)", values);
    }
    return key;
}

// The text of the tier of a pet.
std::string TierText(const sdk::Localizer& text, ::homeinventory::release::Tier tier) {
    switch (tier) {
        case ::homeinventory::release::Tier::HardProtect:
            return text.Text("release.tier.hard_protect", "hard protect");
        case ::homeinventory::release::Tier::ValueProtect:
            return text.Text("release.tier.value_protect", "value protect");
        case ::homeinventory::release::Tier::FodderOptional:
            return text.Text("release.tier.fodder_optional", "fodder");
        case ::homeinventory::release::Tier::SafeRelease:
            return text.Text("release.tier.safe_release", "safe to give away");
    }
    return text.Text("release.tier.safe_release", "safe to give away");
}

// Builds the rows of the list from the pets of the scan.
//
// The rows are built once and not on every frame, for there are hundreds of
// pets and the window is drawn many times a second.
void RebuildReleaseRows(Context& c) {
    std::vector<ReleaseRow> rows;
    std::uint32_t counts[4]{};
    const auto tierOf = [](::homeinventory::release::Tier tier) {
        switch (tier) {
            case ::homeinventory::release::Tier::HardProtect: return 0;
            case ::homeinventory::release::Tier::ValueProtect: return 1;
            case ::homeinventory::release::Tier::FodderOptional: return 2;
            case ::homeinventory::release::Tier::SafeRelease: return 3;
        }
        return 3;
    };
    for (std::size_t index = 0; index < c.releasePets.size(); ++index) {
        const auto tier = tierOf(c.releaseVerdicts[index].tier);
        ++counts[tier];
        if (c.releaseTierFilter >= 0 && tier != c.releaseTierFilter) continue;
        ReleaseRow row;
        row.index = index;
        row.guid = c.releasePets[index].guid;
        row.name = c.releasePets[index].name;
        row.tier = tier;
        row.tierText = TierText(c.text, c.releaseVerdicts[index].tier);
        std::string reasons;
        for (const auto& reason : c.releaseVerdicts[index].reasons) {
            if (!reasons.empty()) reasons += " / ";
            std::vector<std::string_view> arguments;
            arguments.reserve(reason.arguments.size());
            for (const auto& argument : reason.arguments) arguments.push_back(argument);
            reasons += ReasonText(c.text, reason.key, arguments);
        }
        row.reasons = reasons;
        rows.push_back(std::move(row));
    }
    std::string search;
    for (const auto character : std::string(c.releaseSearch))
        if (character != '\0') search.push_back(character);
    if (!search.empty()) {
        std::vector<ReleaseRow> kept;
        for (auto& row : rows)
            if (row.name.find(search) != std::string::npos) kept.push_back(std::move(row));
        rows = std::move(kept);
    }
    c.releaseRows = std::move(rows);
    for (int index = 0; index < 4; ++index) c.releaseTierCounts[index] = counts[index];
}

// The panel of the release assistant.
//
// The pets of the warehouse are shown with the tier the rules gave them and
// the reasons of it, and the ones that are chosen are given away when the
// player says so.
void DrawRelease(Context& c, const CabbirdUiServiceV1* ui) {
    std::string stage;
    std::string status;
    {
        std::scoped_lock lock(c.stateMutex);
        stage = c.releaseStage;
        status = c.releaseStatus;
    }
    ui->text(ui->user, StringView(c.text.Text("release.title", "Release assistant")));
    if (ui->button_enabled && ui->button_enabled(ui->user,
            StringView(c.text.Text("action.scan_pets", "Read the pets of the warehouse")),
            0.0f, 0.0f, stage != "scanning" && stage != "sending")) {
        {
            std::scoped_lock lock(c.stateMutex);
            c.releaseScanRetry = 0;
            c.releaseScanDeadline = 0;
        }
        c.releaseScanRequested.store(true, std::memory_order_release);
    }
    if (!status.empty()) ui->text(ui->user, StringView(status));

    // The rules the player may change.
    //
    // The rules are told again to the pets of the warehouse as soon as they
    // are changed, for the player is to see the result of the change at once.
    const auto rulesChanged = [&c]() {
        std::scoped_lock lock(c.stateMutex);
        if (c.releasePets.empty() || c.releaseTables.geneRarity.empty()) return;
        const auto verdicts =
            ::homeinventory::release::JudgeAll(c.releaseConfig, c.releaseTables, c.releasePets);
        if (verdicts.size() != c.releasePets.size()) return;
        c.releaseVerdicts = verdicts;
        RebuildReleaseRows(c);
    };
    if (ui->input_uint32 && ui->checkbox) {
        auto grade = static_cast<std::uint32_t>(c.releaseConfig.minGradeRank);
        if (ui->input_uint32(ui->user, StringView(c.text.Text("release.min_grade",
                                "The grade that is kept")), &grade, 1, 1)) {
            if (grade >= 1 && grade <= 9) {
                c.releaseConfig.minGradeRank = static_cast<int>(grade);
                c.settings.release = c.releaseConfig.to_json();
                c.saves.Queue(c.settings.to_json());
                rulesChanged();
            }
        }
        auto labor = static_cast<std::uint32_t>(c.releaseConfig.laborTopN);
        if (ui->input_uint32(ui->user, StringView(c.text.Text("release.labor_top",
                                "The best of the warehouse that are kept for their work")),
            &labor, 1, 1)) {
            if (labor >= 1 && labor <= 50) {
                c.releaseConfig.laborTopN = static_cast<int>(labor);
                c.settings.release = c.releaseConfig.to_json();
                c.saves.Queue(c.settings.to_json());
                rulesChanged();
            }
        }
        auto talent = static_cast<std::uint32_t>(c.releaseConfig.matchedTalentLaborTopN);
        if (ui->input_uint32(ui->user, StringView(c.text.Text("release.talent_top",
                                "The best of the warehouse that are kept for their talent")),
            &talent, 1, 5)) {
            if (talent >= 1 && talent <= 50) {
                c.releaseConfig.matchedTalentLaborTopN = static_cast<int>(talent);
                c.settings.release = c.releaseConfig.to_json();
                c.saves.Queue(c.settings.to_json());
                rulesChanged();
            }
        }
        auto speed = static_cast<std::uint32_t>(c.releaseConfig.minMountSpeedCoeff);
        if (ui->input_uint32(ui->user, StringView(c.text.Text("release.mount_speed",
                                "The smallest speed of a mount that is kept")), &speed, 1, 100)) {
            if (speed >= 100 && speed <= 20000) {
                c.releaseConfig.minMountSpeedCoeff = static_cast<int>(speed);
                c.settings.release = c.releaseConfig.to_json();
                c.saves.Queue(c.settings.to_json());
                rulesChanged();
            }
        }
        auto starters = c.releaseConfig.protectStarters ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.text.Text("release.protect_starters",
                            "Keep the first pets of the game and their lines")), &starters)) {
            c.releaseConfig.protectStarters = starters != 0;
            c.settings.release = c.releaseConfig.to_json();
            c.saves.Queue(c.settings.to_json());
            rulesChanged();
        }
        auto one = c.releaseConfig.keepOnePerSpecies ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.text.Text("release.keep_one",
                            "Keep one pet of every species")), &one)) {
            c.releaseConfig.keepOnePerSpecies = one != 0;
            c.settings.release = c.releaseConfig.to_json();
            c.saves.Queue(c.settings.to_json());
            rulesChanged();
        }
        auto fastest = c.releaseConfig.protectFastestPerMount ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.text.Text("release.keep_fastest",
                            "Keep the fastest mount of every species")), &fastest)) {
            c.releaseConfig.protectFastestPerMount = fastest != 0;
            c.settings.release = c.releaseConfig.to_json();
            c.saves.Queue(c.settings.to_json());
            rulesChanged();
        }
    }

    {
        std::size_t marked = 0;
        {
            std::scoped_lock lock(c.stateMutex);
            for (const auto& row : c.releaseRows)
                if (row.index < c.releaseChosen.size() && c.releaseChosen[row.index]) ++marked;
        }
        const auto count = std::to_string(marked);
        const std::array<std::string_view, 1> arguments{count};
        const auto canRelease = marked != 0 && stage != "sending" && stage != "scanning";
        const auto label = c.releaseArmed
            ? c.text.Format("action.release_confirm", "Confirm the release ({0})", arguments)
            : c.text.Format("action.release_selected", "Release ({0})", arguments);
        if (ui->button && canRelease) {
            const auto pressed = ui->button(ui->user, StringView(label), 0.0f, 0.0f);
            if (pressed) {
                if (!c.releaseArmed) {
                    // The first press: the pets that are to be given away are
                    // named, and the button asks for the second press.
                    std::vector<std::string> names;
                    {
                        std::scoped_lock lock(c.stateMutex);
                        for (const auto& row : c.releaseRows)
                            if (row.index < c.releaseChosen.size() && c.releaseChosen[row.index])
                                names.push_back(row.name);
                    }
                    c.releasePendingNames = names;
                    c.releaseArmed = true;
                    if (c.core && c.core->log) {
                        std::string detail = "KiboRelease: the pets that are to be given away: ";
                        for (const auto& name : names) {
                            detail += name;
                            detail += ", ";
                        }
                        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(detail));
                    }
                } else {
                    // The second press: the pets are given away.
                    std::vector<std::uint64_t> pending;
                    {
                        std::scoped_lock lock(c.stateMutex);
                        for (const auto& row : c.releaseRows)
                            if (row.index < c.releaseChosen.size() && c.releaseChosen[row.index])
                                pending.push_back(row.guid);
                        c.releasePending = pending;
                    }
                    c.releaseArmed = false;
                    if (c.core && c.core->log) {
                        const std::string detail = "KiboRelease: " +
                            std::to_string(pending.size()) +
                            " pets are asked to be given away";
                        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                                    StringView(detail));
                    }
                    if (!pending.empty())
                        c.releaseDoRequested.store(true, std::memory_order_release);
                }
            }
        }
        if (c.releaseArmed) {
            ui->text(ui->user, StringView(c.text.Text("release.warning",
                "Releasing a pet cannot be undone, please be careful")));
            std::string list;
            for (const auto& name : c.releasePendingNames) {
                if (!list.empty()) list += ", ";
                list += name;
            }
            ui->text(ui->user, StringView(list));
        }
    }

    // The filter of the list: the tier, and the name.
    {
        std::uint32_t counts[4]{};
        int filter = 0;
        std::string search;
        {
            std::scoped_lock lock(c.stateMutex);
            for (int index = 0; index < 4; ++index) counts[index] = c.releaseTierCounts[index];
            filter = c.releaseTierFilter;
            for (const auto character : std::string(c.releaseSearch))
                if (character != '\0') search.push_back(character);
        }
        bool changed = false;
        if (ui->button_selected) {
            // The buttons of the filter, one for the whole list and one for
            // every tier of it.  Every one of them says how many there are.
            // The texts of the numbers live as long as the buttons are drawn,
            // for a text that is only a view of a string that is gone is a
            // text that is nothing.
            const auto every = std::to_string(counts[0] + counts[1] + counts[2] + counts[3]);
            const auto hard = std::to_string(counts[0]);
            const auto value = std::to_string(counts[1]);
            const auto fodder = std::to_string(counts[2]);
            const auto safe = std::to_string(counts[3]);
            const std::array<std::string_view, 1> everyView{every};
            const std::array<std::string_view, 1> hardView{hard};
            const std::array<std::string_view, 1> valueView{value};
            const std::array<std::string_view, 1> fodderView{fodder};
            const std::array<std::string_view, 1> safeView{safe};
            const auto press = [&](const std::string& label, int wanted, int value) {
                if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                if (ui->button_selected(ui->user, StringView(label), 0.0f, 0.0f, wanted, 1)) {
                    filter = value;
                    changed = true;
                }
            };
            const auto allLabel = c.text.Format("release.filter.all", "All {0}", everyView);
            if (ui->button_selected(ui->user, StringView(allLabel), 0.0f, 0.0f, filter < 0, 1)) {
                filter = -1;
                changed = true;
            }
            const auto hardLabel = c.text.Format("release.filter.hard_protect", "hard protect {0}", hardView);
            press(hardLabel, filter == 0, 0);
            const auto valueLabel = c.text.Format("release.filter.value_protect", "value protect {0}", valueView);
            press(valueLabel, filter == 1, 1);
            const auto fodderLabel = c.text.Format("release.filter.fodder_optional", "fodder {0}", fodderView);
            press(fodderLabel, filter == 2, 2);
            const auto safeLabel = c.text.Format("release.filter.safe_release", "safe to give away {0}", safeView);
            press(safeLabel, filter == 3, 3);
        }
        // The button that chooses every pet of the list that is shown, and
        // the one that takes the choice away again.
        if (ui->button) {
            std::size_t shown = 0;
            std::size_t picked = 0;
            {
                std::scoped_lock lock(c.stateMutex);
                for (const auto& row : c.releaseRows) {
                    ++shown;
                    if (row.index < c.releaseChosen.size() && c.releaseChosen[row.index]) ++picked;
                }
            }
            const auto every = shown != 0 && picked == shown;
            const auto count = std::to_string(shown);
            const std::array<std::string_view, 1> countView{count};
            const auto label = every
                ? c.text.Format("release.clear_all", "Clear the choice ({0})", countView)
                : c.text.Format("release.select_all", "Choose every one ({0})", countView);
            if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
            if (ui->button(ui->user, StringView(label), 0.0f, 0.0f)) {
                std::scoped_lock lock(c.stateMutex);
                for (const auto& row : c.releaseRows)
                    if (row.index < c.releaseChosen.size())
                        c.releaseChosen[row.index] = every ? 0 : 1;
            }
        }
        if (ui->input_text) {
            char buffer[64]{};
            std::memcpy(buffer, c.releaseSearch, sizeof(buffer));
            if (ui->input_text(ui->user, StringView(c.text.Text("release.search", "Search the name")),
                    buffer, sizeof(buffer), 0)) {
                std::memcpy(c.releaseSearch, buffer, sizeof(buffer));
                changed = true;
            }
        }
        if (changed) {
            std::scoped_lock lock(c.stateMutex);
            c.releaseTierFilter = filter;
            RebuildReleaseRows(c);
        }
    }

    // The list of the pets.
    std::vector<ReleaseRow> rows;
    std::vector<int> chosen;
    {
        std::scoped_lock lock(c.stateMutex);
        rows = c.releaseRows;
        chosen = c.releaseChosen;
    }
    if (rows.empty()) return;

    // How many of the pets are chosen, for the button that gives them away.
    std::size_t marked = 0;
    for (const auto& row : rows)
        if (row.index < chosen.size() && chosen[row.index]) ++marked;

    // The list is in a child of its own, for it is long and it must be able
    // to be read without moving the rest of the window.  The height is a
    // number of its own, for a child that fills the rest of a window that is
    // already full is a child of nothing.
    const auto child = ui->begin_child && ui->end_child;
    if (child) ui->begin_child(ui->user, StringView("kibo-release-list"), 0.0f, 240.0f, 0);
    if (ui->begin_table && ui->table_next_row && ui->table_next_column && ui->end_table) {
        if (ui->begin_table(ui->user, StringView("kibo-release-grid"), 4,
                CABBIRD_UI_TABLE_V1_SIZING_STRETCH_PROP, 0, 0)) {
            for (const auto& row : rows) {
                ui->table_next_row(ui->user);
                ui->table_next_column(ui->user);
                auto picked = row.index < chosen.size() ? chosen[row.index] : 0;
                if (ui->checkbox(ui->user, StringView("##rel" + std::to_string(row.index)), &picked)) {
                    chosen[row.index] = picked;
                    // The choice is kept, for it is the choice of the player
                    // and not of a frame.
                    std::scoped_lock lock(c.stateMutex);
                    c.releaseChosen = chosen;
                }
                ui->table_next_column(ui->user);
                ui->text(ui->user, StringView(row.name));
                ui->table_next_column(ui->user);
                ui->text(ui->user, StringView(row.tierText));
                ui->table_next_column(ui->user);
                ui->text(ui->user, StringView(row.reasons));
            }
            ui->end_table(ui->user);
        }
    }
    if (child) ui->end_child(ui->user);
}

// The one step of the export that runs now.
CabbirdStatusV1 ExportStep(void* user, const CabbirdIl2CppApiV1* api) noexcept {
    auto& c = *static_cast<Context*>(user);
    try {
        c.lastAttempt = GetTickCount64();
        const Runtime runtime(*api);
        // The manager of the Lua of the game, and the check that the Lua has
        // started at all.
        auto* manager = c.methods.Find(runtime, kLuaManager);
        const auto* started = c.methods.Resolve(runtime, manager, "IsLuaStarted", "System.Boolean",
                                                {}, true);
        if (!c.methods.Unbox<bool>(runtime, c.methods.Invoke(runtime, started), "System.Boolean")) {
            // The Lua of the game has not started yet: the world is not there.
            return Success();
        }
        if (!c.luaDoString) {
            const auto* doString = c.methods.Resolve(runtime, manager, "DoString", "System.Object[]",
                                                     {"System.String"}, true);
            c.luaDoString = doString;
        }
        if (!c.luaDoString) return Success();

        const char* script = nullptr;
        std::string stepName;
        switch (c.step) {
            case 0:
                script = cabbird::plugins::homeinventory::scripts::kexport;
                stepName = "goods";
                break;
            case 1:
                script = cabbird::plugins::homeinventory::scripts::kpet_init;
                stepName = "pets";
                break;
            case 2:
                script = cabbird::plugins::homeinventory::scripts::kpet_batch;
                stepName = "pets";
                break;
            default:
                script = cabbird::plugins::homeinventory::scripts::kpet_finish;
                stepName = "pets";
                break;
        }
        {
            std::scoped_lock lock(c.stateMutex);
            c.report.stage = "exporting";
            c.report.step = stepName;
        }
        if (c.core && c.core->log) {
            const std::string detail = "KiboRelease: the export runs the step of " + stepName;
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(detail));
        }
        const auto result = RunLua(runtime, c.luaDoString, script);
        if (result.empty()) {
            std::scoped_lock lock(c.stateMutex);
            c.report.stage = "failed";
            c.report.error = c.text.Text("export.error.nothing",
                "the script of the export gave nothing back");
            c.step = 4;
            return Success();
        }
        if (c.step == 0) {
            // The goods of the player: the bag, the seeds and the buildings.
            const auto uid = FieldOf(result, "player_uid");
            const auto goods = FieldOf(result, "item_count");
            {
                std::scoped_lock lock(c.stateMutex);
                c.report.uid = uid;
                c.report.goods = goods;
            }
            if (result != c.lastGoods) {
                if (!WriteExport(c, uid, "inventory.json", result)) {
                    std::scoped_lock lock(c.stateMutex);
                    c.report.stage = "failed";
                    c.report.error = c.text.Text("export.error.goods_not_written",
                    "the goods could not be written down");
                    c.step = 4;
                    return Success();
                }
                c.lastGoods = result;
            }
            c.step = 1;
            return Success();
        }
        if (c.step == 1) {
            if (result != "ready") {
                std::scoped_lock lock(c.stateMutex);
                c.report.stage = "failed";
                c.report.error = c.text.Text("export.error.pets_not_read",
                    "the pets could not be read");
                if (c.core && c.core->log) {
                    const std::string detail =
                        "KiboRelease: the export failed: the pets could not be read: " + result;
                    c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                                StringView(detail));
                }
                c.step = 4;
                return Success();
            }
            c.step = 2;
            return Success();
        }
        if (c.step == 2) {
            // The pets are read in batches, for there are many of them.
            if (result != "done" && result != "more") {
                std::scoped_lock lock(c.stateMutex);
                c.report.stage = "failed";
                c.report.error = c.text.Text("export.error.pets_not_read",
                    "the pets could not be read");
                if (c.core && c.core->log) {
                    const std::string detail =
                        "KiboRelease: the export failed: the pets could not be read: " + result;
                    c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                                StringView(detail));
                }
                c.step = 4;
                return Success();
            }
            if (result == "done") c.step = 3;
            return Success();
        }
        // The pets of the player, and the state of the farm.
        const auto uid = FieldOf(result, "player_uid");
        {
            std::scoped_lock lock(c.stateMutex);
            c.report.uid = uid;
            c.report.pets = FieldOf(result, "total_pets");
            c.report.species = FieldOf(result, "unique_species");
        }
        if (result != c.lastPets) {
            if (!WriteExport(c, uid, "pets.json", result)) {
                std::scoped_lock lock(c.stateMutex);
                c.report.stage = "failed";
                c.report.error = c.text.Text("export.error.pets_not_written",
                "the pets could not be written down");
                c.step = 4;
                return Success();
            }
            c.lastPets = result;
            ++c.report.exports;
        }
        {
            std::scoped_lock lock(c.stateMutex);
            c.report.stage = "done";
            c.report.error.clear();
        }
        if (c.core && c.core->log) {
            std::string detail = "KiboRelease: the data of the player was written down";
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(detail));
        }
        c.step = 4;
        return Success();
    } catch (const std::exception& e) {
        {
            std::scoped_lock lock(c.stateMutex);
            c.report.stage = "failed";
            c.report.error = c.text.Text("export.error.unexpected", "unexpected failure");
            if (c.core && c.core->log) {
                const std::string detail = std::string("KiboRelease: the export failed: ") + e.what();
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(detail));
            }
            c.step = 4;
        }
        if (c.core && c.core->log) {
            const std::string detail = std::string("KiboRelease: the export failed: ") + e.what();
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(detail));
        }
    } catch (...) {
        {
            std::scoped_lock lock(c.stateMutex);
            c.report.stage = "failed";
            c.report.error = c.text.Text("release.status.unexpected", "unexpected failure");
            c.step = 4;
        }
        if (c.core && c.core->log) {
            const std::string detail = "KiboRelease: the export failed unexpectedly";
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(detail));
        }
    }
    return Success();
}

}  // namespace

namespace {

CabbirdStatusV1 Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output) return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {nullptr, 0}};
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        c->core = Host(host).Query<CabbirdCoreServiceV1>(CABBIRD_CORE_SERVICE_V1_ID).get();
        c->il2cpp = Host(host).Query<CabbirdIl2CppServiceV1>(CABBIRD_IL2CPP_SERVICE_V1_ID).get();
        c->metadata = Host(host).Query<CabbirdUnityMetadataServiceV1>(CABBIRD_UNITY_METADATA_SERVICE_V1_ID).get();
        c->windows = Host(host).Query<CabbirdWindowServiceV1>(CABBIRD_WINDOW_SERVICE_V1_ID).get();
        c->config = Host(host).Query<CabbirdConfigServiceV1>(CABBIRD_CONFIG_SERVICE_V1_ID).get();
        c->state = Host(host).Query<CabbirdPluginStateServiceV1>(CABBIRD_PLUGIN_STATE_SERVICE_V1_ID).get();
        c->scheduler = Host(host).Query<CabbirdSchedulerServiceV1>(
            CABBIRD_SCHEDULER_SERVICE_V1_ID, CABBIRD_SCHEDULER_SERVICE_V1_VERSION).get();
        if (!c->core || !c->core->log || !c->il2cpp || !c->il2cpp->with_runtime || !c->metadata ||
            !c->metadata->resolve_method || !c->windows || !c->windows->register_window ||
            !c->windows->release_window || !c->windows->begin || !c->windows->end || !c->config ||
            !c->config->register_schema || !c->config->read || !c->config->write_atomic ||
            !c->scheduler || !c->scheduler->schedule) {
            return {CABBIRD_STATUS_V1_UNAVAILABLE, 0, {nullptr, 0}};
        }
        c->saves.Bind(host, c->config, kConfig, 1);
        // The schema of the settings of the plugin.
        CabbirdGenerationHandleV1 schema{};
        const auto registered = c->config->register_schema(c->config->user, StringView(kConfig), 1,
                                                           {reinterpret_cast<const std::uint8_t*>(
                                                                kConfigSchema),
                                                            std::strlen(kConfigSchema)},
                                                           &schema);
        if (!Succeeded(registered)) return {CABBIRD_STATUS_V1_UNAVAILABLE, 0, {nullptr, 0}};
        // The settings of the plugin, as they were left the last time.
        {
            std::size_t size{};
            std::uint32_t version{};
            const auto asked = c->config->read(c->config->user, StringView(kConfig), &version, {}, &size);
            if ((Succeeded(asked) || asked.code == CABBIRD_STATUS_V1_BUFFER_TOO_SMALL) && size > 0 &&
                size <= 4096 && version == 1) {
                std::vector<std::uint8_t> bytes(size);
                const auto reading = c->config->read(c->config->user, StringView(kConfig), &version,
                                                     {bytes.data(), bytes.size()}, &size);
                if (Succeeded(reading) && version == 1 && size <= bytes.size())
                    c->settings.from_json(std::string(reinterpret_cast<const char*>(bytes.data()), size));
                // The rules of the release assistant are a part of the
                // settings, and they are given back to the rules.
                if (!c->settings.release.empty())
                    c->releaseConfig.from_json(c->settings.release);
            }
        }
        // The directory the files of the export are written into.
        if (c->state && c->state->directory) {
            std::vector<char> buffer(4096);
            size_t size = buffer.size();
            const auto status = c->state->directory(c->state->user, buffer.data(), &size);
            if (status.code == CABBIRD_STATUS_V1_OK && size > 0 && size < buffer.size()) {
                std::string text(buffer.data(), size);
                while (!text.empty() && text.back() == '\0') text.pop_back();
                const auto characters = MultiByteToWideChar(CP_UTF8, 0, text.c_str(),
                                                            static_cast<int>(text.size()), nullptr, 0);
                if (characters > 0) {
                    std::wstring wide(static_cast<std::size_t>(characters), L'\0');
                    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                        wide.data(), characters);
                    while (!wide.empty() && wide.back() == L'\0') wide.pop_back();
                    while (wide.size() > 1 && (wide.back() == L'\\' || wide.back() == L'/')) wide.pop_back();
                    if (!wide.empty()) c->stateDirectory = wide + L'\\';
                }
                if (c->core && c->core->log) {
                    const std::string detail = "KiboRelease: the files are written into " + text;
                    c->core->log(c->core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(detail));
                }
            }
        }
        *output = c.release();
        return Success();
    } catch (...) {
        return {CABBIRD_STATUS_V1_FAILED, 0, {nullptr, 0}};
    }
}

CabbirdStatusV1 Start(void* raw) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        CabbirdWindowSpecV1 spec{};
        spec.struct_size = sizeof(spec);
        spec.id = StringView(kId);
        const auto title = c.text.Text("window.title", "Kibo Release");
        spec.title = StringView(title);
        spec.initial_width = 520;
        spec.initial_height = 460;
        spec.minimum_width = 280;
        spec.minimum_height = 160;
        spec.default_open = 0;
        const auto status = c.windows->register_window(c.windows->user, &spec, &c.window);
        if (!Succeeded(status)) return status;
        g_active.store(&c, std::memory_order_release);
        c.running.store(true, std::memory_order_release);
        // The data is written down when the player asks for it, and not
        // when the plugin is loaded, for the game is not ready then and the
        // write would fail.
        return Success();
    } catch (...) {
        return {CABBIRD_STATUS_V1_FAILED, 0, {nullptr, 0}};
    }
}

CabbirdStatusV1 Stop(void* raw, std::uint32_t) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        c.running.store(false, std::memory_order_release);
        if (!c.saves.Flush() && c.core && c.core->log) {
            const std::string detail = "KiboRelease: the settings could not be saved";
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(detail));
        }
        if (c.window.id) {
            const auto released = c.windows->release_window(c.windows->user, c.window);
            if (Succeeded(released) || released.code == CABBIRD_STATUS_V1_NOT_FOUND) c.window = {};
        }
        return Success();
    } catch (...) {
        return {CABBIRD_STATUS_V1_FAILED, 0, {nullptr, 0}};
    }
}

void Unload(void* raw) noexcept {
    g_active.store(nullptr, std::memory_order_release);
    try {
        delete static_cast<Context*>(raw);
    } catch (...) {}
}

// The release assistant runs in the game domain, for the pets of the
// warehouse are read there.
void UpdateRelease(void* raw) noexcept;

void Update(void* raw, double) noexcept {
    // The release assistant is asked for on its own, and it is asked for
    // before the export, for the export returns early when it is done.
    UpdateRelease(raw);
    try {
        auto& c = *static_cast<Context*>(raw);
        if (!c.running.load(std::memory_order_acquire)) return;
        if (!c.il2cpp || !c.il2cpp->with_runtime) return;
        // The export runs one step per frame, for the pets are read in
        // batches and the game must not be held still while they are read.
        if (c.step == 4) {
            // The export is done.  It starts again when it is asked for, or
            // when the refresh is on and its time has come.
            if (c.requested.exchange(false)) {
                c.step = 0;
            } else if (c.settings.autoRefresh &&
                       GetTickCount64() - c.lastAttempt >= c.settings.refreshSeconds * 1000) {
                c.step = 0;
                c.lastGoods.clear();
                c.lastPets.clear();
            } else {
                return;
            }
        } else {
            c.requested.store(false, std::memory_order_release);
        }
        c.il2cpp->with_runtime(c.il2cpp->user, ExportStep, &c);
    } catch (...) {}
}

// The release assistant runs in the game domain, for the pets of the
// warehouse are read there.
void UpdateRelease(void* raw) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        if (!c.running.load(std::memory_order_acquire)) return;
        if (!c.il2cpp || !c.il2cpp->with_runtime) return;
        // The scan waits for the metadata of the game when the game is
        // still loading, and it gives up when the game has not come in
        // half a minute.
        {
            std::scoped_lock lock(c.stateMutex);
            if (c.releaseScanRetry != 0 && GetTickCount64() >= c.releaseScanRetry) {
                c.releaseScanRetry = 0;
                if (GetTickCount64() < c.releaseScanDeadline) {
                    c.releaseScanRequested.store(true, std::memory_order_release);
                } else {
                    c.releaseStage = "failed";
                    c.releaseStatus = c.text.Text("release.status.no_lua",
                        "the Lua of the game is not there");
                }
            }
        }
        if (c.releaseScanRequested.exchange(false)) {
            {
                std::scoped_lock lock(c.stateMutex);
                c.releaseStage = "scanning";
                c.releaseStatus = c.text.Text("release.status.scanning",
                    "the warehouse is being read");
            }
            c.il2cpp->with_runtime(c.il2cpp->user, ReleaseScanStep, &c);
            return;
        }
        if (c.releaseDoRequested.exchange(false)) {
            c.il2cpp->with_runtime(c.il2cpp->user, ReleaseDoStep, &c);
            return;
        }
        std::string stage;
        {
            std::scoped_lock lock(c.stateMutex);
            stage = c.releaseStage;
        }
        if (stage == "sending") c.il2cpp->with_runtime(c.il2cpp->user, ReleaseCheckStep, &c);
    } catch (...) {}
}

void Draw(void* raw, const CabbirdUiServiceV1* ui) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        if (!ui || ui->struct_size < sizeof(*ui) || !ui->button || !ui->text || !c.window.id) return;
        const WindowFrame window(c.windows, c.window);
        if (!window) return;
        Report report;
        std::string releaseStage;
        {
            std::scoped_lock lock(c.stateMutex);
            report = c.report;
            releaseStage = c.releaseStage;
        }
        if (ui->button(ui->user, StringView(c.text.Text("action.export", "Export the data")), 0.0f, 0.0f)) {
            c.requested.store(true, std::memory_order_release);
        }
        ui->text(ui->user, StringView(report.summary(c.text)));
        if (ui->checkbox) {
            auto autoRefresh = c.settings.autoRefresh ? 1 : 0;
            if (ui->checkbox(ui->user, StringView(c.text.Text("settings.auto_refresh",
                                "Write the data down again and again")), &autoRefresh)) {
                c.settings.autoRefresh = autoRefresh != 0;
                c.saves.Queue(c.settings.to_json());
            }
        }
        if (ui->input_uint32) {
            auto seconds = c.settings.refreshSeconds;
            if (ui->input_uint32(ui->user, StringView(c.text.Text("settings.refresh_seconds",
                                "Seconds between two exports")), &seconds, 1, 5)) {
                if (seconds >= 5 && seconds <= 300) {
                    c.settings.refreshSeconds = seconds;
                    c.saves.Queue(c.settings.to_json());
                }
            }
        }
        DrawRelease(c, ui);
    } catch (...) {}
}

}  // namespace

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1* descriptor) {
    if (!descriptor || descriptor->struct_size < sizeof(*descriptor))
        return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {nullptr, 0}};
    *descriptor = {sizeof(*descriptor), CABBIRD_PLUGIN_API_V1_MAJOR, CABBIRD_PLUGIN_API_V1_MINOR,
                   StringView(kId), StringView(kName), StringView("Cabbird"), StringView("1.0.0"),
                   Load, Start, Stop, Unload, Update, Draw};
    return Success();
}
