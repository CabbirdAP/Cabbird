// Native warehouse scanning, release rules and inventory export.
// Game publishes immutable snapshots; Render sends typed requests. All file
// writes run on Worker, and no plugin source is evaluated in the game VM.

#include "cabbird/plugin_support/automation.hpp"
#include "cabbird/plugin_support/inventory_native.hpp"
#include "cabbird/plugin_support/inventory_release.hpp"
#include "cabbird/plugin_support/native_runtime.hpp"
#include "cabbird/plugin_support/xlua_values.hpp"
#include "cabbird/sdk/cabbird_sdk.h"
#include "cabbird/sdk/cpp.hpp"
#include "cabbird/sdk/localization.hpp"
#include "cabbird/sdk/config_save_queue.hpp"
#include "cabbird/sdk/services/game_lifecycle.h"
#include "cabbird/sdk/services/ui_resources.h"

#include "lock_batch.hpp"
#include "pet_names.hpp"
#include "release_assist.hpp"
#include "release_scan.hpp"

#include <nlohmann/json.hpp>

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <deque>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {
namespace sdk = cabbird::sdk;
using namespace cabbird::plugins;
namespace inventory = cabbird::plugins::inventory;
using NativeRuntime = cabbird::plugins::native::Runtime;
using cabbird::plugins::automation::WindowFrame;
using sdk::Host;
using sdk::StringView;
using sdk::Succeeded;

constexpr auto kId = "cabbird.kibo-release";
constexpr auto kName = "Kibo Release";

// The document of the settings of the plugin.
constexpr auto kConfig = "settings";

// The schema of that document.
constexpr auto kConfigSchema = R"json({
  "type": "object",
  "properties": {
    "autoRefresh": { "type": "boolean" },
    "refreshSeconds": { "type": "integer", "minimum": 5, "maximum": 300 },
    "lockDelayMs": { "type": "integer", "minimum": 300, "maximum": 10000 },
    "nameLanguage": { "type": "string", "enum": ["auto", "game", "zh-CN", "zh-TW"] },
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

// The settings of the language of the names of the pets, as they are saved.
// auto follows the language of the window.
constexpr std::array<const char*, 4> kNameLanguages{"auto", "game", "zh-CN", "zh-TW"};

// The colours of the starlit pets, 1001 to 1015, by the two colours of the
// table pet_color of the game (colorRgb1 and colorRgb2).  The window shows
// a strip of the two beside the name of the colour.
constexpr int kStarColorFirst = 1001;
// The size of the strip, in pixels of the window.
constexpr std::uint32_t kSwatchWidth = 60, kSwatchHeight = 22;
constexpr std::array<std::array<std::uint8_t, 6>, 15> kStarColors{{
    {191, 68, 0, 255, 210, 69},   {184, 0, 4, 191, 31, 0},     {227, 151, 0, 213, 217, 0},
    {0, 132, 106, 107, 191, 112}, {42, 126, 0, 191, 187, 72},  {0, 118, 121, 132, 191, 174},
    {0, 50, 177, 0, 198, 255},    {62, 0, 191, 0, 37, 191},    {20, 20, 191, 38, 25, 25},
    {249, 0, 255, 111, 29, 191},  {0, 228, 140, 4, 49, 191},   {191, 18, 0, 191, 11, 17},
    {171, 49, 44, 191, 92, 100},  {13, 85, 163, 141, 163, 191}, {199, 46, 11, 191, 118, 32},
}};

// The kind of a pet of the game that is starlit, and the one that is
// starlit and flashes (Protocal.Cs.PetSpecialType).
constexpr int kSpecialStarlit = 4;
constexpr int kSpecialStarlitFlash = 5;

struct Settings final {
    // Whether the data is written down again and again while the game runs.
    bool autoRefresh{false};
    // How often it is written down, in seconds.
    std::uint32_t refreshSeconds{10};
    // The pause between two lock requests, in milliseconds.
    std::uint32_t lockDelayMs{1500};
    // The language the names of the pets are shown in: one of
    // kNameLanguages.
    int nameLanguage{0};

    // The rules of the release assistant.
    std::string release;
    std::string to_json() const {
        nlohmann::json document;
        document["autoRefresh"] = autoRefresh;
        document["refreshSeconds"] = refreshSeconds;
        document["lockDelayMs"] = lockDelayMs;
        document["nameLanguage"] = kNameLanguages[static_cast<std::size_t>(nameLanguage)];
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
        const auto delay = document.find("lockDelayMs");
        if (delay != document.end() && delay->is_number_integer()) {
            const auto value = delay->get<std::int64_t>();
            if (value >= 300 && value <= 10000) lockDelayMs = static_cast<std::uint32_t>(value);
        }
        const auto language = document.find("nameLanguage");
        if (language != document.end() && language->is_string()) {
            const auto value = language->get<std::string>();
            for (std::size_t index = 0; index < kNameLanguages.size(); ++index)
                if (value == kNameLanguages[index]) nameLanguage = static_cast<int>(index);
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

    // The report is the same when it says the same thing.  The window reads
    // the report, and the report is published when it changes and not on
    // every frame.
    bool operator==(const Report& other) const {
        return stage == other.stage && step == other.step && goods == other.goods &&
               pets == other.pets && species == other.species && uid == other.uid &&
               error == other.error && exports == other.exports;
    }
};

// One row of the list of the pets.
struct ReleaseRow final {
    // The identity of the pet.  It names the row, for the choice of the
    // player must not move when the list of the pets does.
    std::uint64_t guid{};
    // The form of the pet and the fields the preview needs to tell which
    // pet of a species the game will keep.
    int petId{};
    int petTalentId{};
    int gradeRank{};
    int grade{};
    int lv{};
    // The name as it is shown, and the one the game wrote, for the search
    // finds a pet by either.
    std::string name;
    std::string gameName;
    // The tier the pet is worth, locked or not, and the text of it.
    int tier{};
    // Whether the pet is never given away: it is of the hard tier or it is
    // locked. A locked safe-release pet is listed in the safe tier but is
    // still blocked here until it has been unlocked.
    bool hardProtected{false};
    std::string tierText;
    std::string reasons;
    // The letter of the grade of the pet, the mark of the lock, and the
    // marks of the works of the pet.
    std::string gradeText;
    std::string lockText;
    std::string laborText;
    // Whether the pet is starlit, and its colour: 1 to 15, or zero when the
    // colour is not known.  The kind and the colour lead the reasons.
    bool starlit{false};
    int starColor{0};
    // Whether the pet is locked, and whether the rules would still keep it
    // if it were not, for the second press of an unlock says how many of
    // the pets are worth keeping.
    bool locked{false};
    bool keepIfUnlocked{false};
    // The house the pet lives in, for the search finds it by that too.
    std::string boxName;
    // The name of the box of the pet.  The window gives every box a name of
    // its own, and the name tells which pet it belongs to.
    std::string checkName;
    // The label of the button that shows the pet in its box in the game.
    std::string locateLabel;
};

// The picture of the warehouse.
//
// The game domain makes it and the window reads it.  It is never changed
// once it is published, for the window may hold it while the game domain
// makes the next one.
struct ReleaseView final {
    // Grows every time the picture is made again.
    std::uint64_t generation{};
    std::uint64_t rulesVersion{};
    // Every pet of the warehouse, and not only the ones that are shown.
    std::vector<ReleaseRow> rows;
    // The choices of the custom rule pickers, made with the rows so the
    // window reads nothing the game domain can change.
    std::vector<std::pair<int, std::string>> pickerTalents;
    std::vector<std::pair<int, std::string>> pickerGenes;
    // How many pets of the warehouse there are in every tier.
    std::uint32_t tierCounts[4]{};
    // The words of the buttons of the filter, made once when the picture is
    // made.  The window does not make them again every frame, for the making
    // of a word is an allocation and the window must not allocate.
    std::string filterLabels[6];
    // How many pets are locked and how many are not within every upper
    // filter: all, the four tiers, and starlit.  The lower
    // filter's counts and its words are scoped by the selected upper filter.
    std::uint32_t lockCounts[6][2]{};
    std::string lockFilterLabels[6][3];
    // idle, scanning, ready, sending, locking or failed.
    std::string stage{"idle"};
    std::string status{};
};

// What the window tells the game domain.
//
// The window does not touch the things of the game, for they belong to the
// game thread.  It says what it wants and the game thread does it.
struct WindowAsk final {
    // The rules of the release assistant as the player left them.
    ::cabbird::plugins::kibo_release::Config rules;
    // Grows every time the rules change.
    std::uint64_t rulesVersion{};
    // The settings of the export.
    bool autoRefresh{false};
    std::uint32_t refreshSeconds{300};
    // The pause between two lock requests, in milliseconds.
    std::uint32_t lockDelayMs{1500};
    // The language of the names: an index of kNameLanguages.
    int nameLanguage{0};
};

// The pets that are to be given away.
//
// The window asks twice, for the giving away of a pet cannot be undone.
//
// The window says which pets they are and what is to be written down about
// them.  The window does not write the log itself, for the log of the host
// takes a lock and the window must not take one.
struct ReleaseRequest final {
    std::uint64_t viewGeneration{};
    std::uint64_t rulesVersion{};
    std::vector<std::uint64_t> guids;
    // The names of the pets, in the same order.
    std::vector<std::string> names;
    // A dry run only shows what would be given away; nothing is sent.
    bool dryRun{false};
};

// The pets that are to be locked or unlocked.  An unlock asks twice in the
// window, for it takes a protection away; a lock asks once.
struct LockRequest final {
    std::uint64_t viewGeneration{};
    std::uint64_t rulesVersion{};
    std::vector<std::uint64_t> guids;
    bool lock{true};
};

enum class LocatePhase : std::uint8_t {
    none,
    opening,
    waitingOpen,
    waitingFilter,
    waitingCell,
};

// One file of the export, held until the worker of the host writes it.
struct ExportFile final {
    std::wstring directory;
    std::wstring path;
    std::string data;
    // The name of the file, for the log says which one it is about.
    std::string name;
    bool completed{};
    bool succeeded{};
};

enum class HelpSlot : std::size_t {
    autoRefresh,
    minGrade,
    laborTop,
    laborScore,
    goldGenes,
    mountSpeed,
    starters,
    eggExclusive,
    keepOne,
    keepFastest,
    sOrAbove,
    matchedTalent,
    safetyOnly,
    customRules,
    filterAll,
    filterHardProtect,
    filterValueProtect,
    filterFodderOptional,
    filterSafeRelease,
    filterStarlit,
    count,
};

struct HelpEntry final {
    std::string text;
};

// One rule of the player, as the window edits it.  The text fields are kept
// here for the input boxes, for the window must not allocate every frame.
struct CustomRuleDraft final {
    char label[64]{};
    std::vector<int> speciesIds;
    std::vector<int> talentIds;
    std::vector<int> geneIds;
    std::uint32_t minAptitude{};
    std::uint32_t minLabor{};
    int genesAll{1};
    int enabled{1};
};

// What a release would do, made when the player asks for the preview.
struct ReleasePreview final {
    bool open{false};
    std::uint64_t viewGeneration{};
    std::uint64_t rulesVersion{};
    // How many pets would actually be given away, how many were chosen and
    // how many of those that would be given away are recommended to keep.
    int count{};
    int chosen{};
    int valuable{};
    std::vector<std::uint64_t> guids;
    std::vector<std::string> names;
    std::string summary;
    std::string valuableText;
    std::string valuableNames;
    std::string keptText;
    std::string speciesText;
    std::string petsText;
    std::string staleText;
};

struct Context final {
    explicit Context(const CabbirdHostApiV1* host) : text(host) {}
    cabbird::sdk::Localizer text;
    const CabbirdCoreServiceV1* core{};
    const CabbirdIl2CppServiceV2* il2cpp{};
    const CabbirdWindowServiceV1* windows{};
    const CabbirdConfigServiceV1* config{};
    const CabbirdPluginStateServiceV1* state{};
    // The worker of the host, for the files of the export are written there
    // and not in the game callback.
    const CabbirdSchedulerServiceV1* scheduler{};
    const CabbirdGameLifecycleServiceV1* lifecycle{};
    // The pictures of the colours of the starlit pets, when the host draws
    // pictures.
    const CabbirdTextureServiceV1* textures{};
    std::array<CabbirdGenerationHandleV1, kStarColors.size()> starSwatches{};
    CabbirdGenerationHandleV1 cleanup{};
    CabbirdGenerationHandleV1 window{};
    cabbird::plugins::native::Cache runtimeMetadata;
    inventory::Export exportData, scanData;
    inventory::Release nativeRelease;
    std::uint32_t releaseOwner{};
    bool scanActive{};
    cabbird::sdk::ConfigSaveQueue saves;
    std::wstring stateDirectory{};
    // The step of the export that runs now.
    int step{4};
    // The time the last export ended, for the timer of the refresh.
    // When the last attempt at the export was made, and not when it
    // succeeded, for the game is not ready at the beginning and the write
    // fails then.
    ULONGLONG lastAttempt{};
    // The last data that was written down, for it is not written twice.
    std::string lastGoods;
    std::string lastPets;
    Settings settings;
    // What the export has to say.  It is made in the game domain and the
    // window reads it.
    Report report;
    // The report that was published last.  The report is published when it
    // changes and not on every frame, for the window reads it and the making
    // of a report every frame is an allocation for nothing.
    Report publishedReport;
    std::atomic<std::shared_ptr<const Report>> exportReport;
    std::atomic_bool running{false};
    std::atomic_bool requested{false};

    // The window owns the things below, for the game domain never reads
    // them and it is the only one that writes them.
    //
    // The values of the settings that the window shows and the player
    // changes.  They are told to the game domain in the ask, and the game
    // domain is the one that writes them down.
    bool uiAutoRefresh{false};
    std::uint32_t uiRefreshSeconds{10};
    // The words of the window that do not change.  They are made once, for
    // the making of a word is an allocation and the window must not
    // allocate.
    std::string labelScanPets;
    std::string labelExport;
    std::string labelSearch;
    std::string labelCancel;
    std::string labelWarning;
    std::string labelAutoRefresh;
    std::string labelRefreshSeconds;
    // The words of the rules that the player may change.
    std::string labelMinGrade;
    std::string labelProtectMinGrade;
    std::string labelLaborTop;
    std::string labelProtectLaborScore;
    std::string labelProtectGoldGenes;
    std::string labelMountSpeed;
    std::string labelProtectStarters;
    std::string labelProtectEggExclusive;
    std::string labelKeepOne;
    std::string labelKeepFastest;
    std::string labelProtectSOrAbove;
    std::string labelProtectMatchedTalent;
    std::array<HelpEntry, static_cast<std::size_t>(HelpSlot::count)> helps;
    // The word of the export, and the report it was made from.  The report
    // is kept, for a report that is let go may be made again at the same
    // place and the word would be the old one.
    std::shared_ptr<const Report> summaryReport;
    std::string summaryText;

    // The release assistant.
    //
    // The pets of the warehouse are read in the game domain, and the rules
    // are worked out there too, for the list is shown in the window and the
    // window is another thread.  The two do not touch the same things: the
    // game domain publishes a picture of the warehouse and the window tells
    // it what it wants.
    ::cabbird::plugins::kibo_release::Config releaseConfig;
    // The tables of the last scan, for the rules may be told again without
    // reading the warehouse once more.
    ::cabbird::plugins::kibo_release::Tables releaseTables;
    // The names of the works and the talents as the game wrote them.  The
    // tables have them in the language that is chosen.
    std::vector<std::pair<int, std::string>> gameLaborNames;
    std::vector<std::pair<int, std::string>> gameTalentNames;
    // The names of the tables of the game in Chinese.
    ::cabbird::plugins::kibo_release::PetNames names;
    // How many pets keep the name the game wrote, for it is not a name of
    // the table: a name the player gave, or a pet the table does not know.
    std::size_t releaseNamesKept{};
    // The language the names of the rows are in.  A change of the language
    // in the window puts the rows into the new one.
    int releaseNameLanguage{-1};
    std::vector<::cabbird::plugins::kibo_release::Pet> releasePets;
    std::vector<::cabbird::plugins::kibo_release::Verdict> releaseVerdicts;
    // The rows of the list, as the game domain has them.  They are built
    // when the scan is done and when the rules change, and not on every
    // frame.
    std::vector<ReleaseRow> releaseRows;
    // How many pets of the warehouse there are in every tier.
    std::uint32_t releaseTierCounts[4]{};
    // The version of the rules the rows were made with.  It is the version
    // the game domain has worked out, and it is not the version of the
    // window.
    std::uint64_t releaseRulesVersion{};
    // How many times the picture of the warehouse was made.
    std::uint64_t releaseGeneration{};
    // The picture of the warehouse, for the window to read.
    std::atomic<std::shared_ptr<const ReleaseView>> releaseView;
    // What the window wants, for the game domain to do.
    std::atomic<std::shared_ptr<const WindowAsk>> windowAsk;
    // The file that is to be written by the worker of the host, and the
    // lock that guards it.  The game domain puts the file there and the
    // worker takes it away.
    std::mutex exportLock_;
    std::deque<std::shared_ptr<ExportFile>> exportPending_;
    std::shared_ptr<ExportFile> exportActive_;
    // The local record of the pets the server confirmed as given away.
    // Every record that is queued and not yet written is counted, for the
    // stop warning must not miss one of them.  The serial keeps the names
    // apart when two records are queued in the same millisecond.
    std::mutex releaseRecordLock_;
    std::deque<std::shared_ptr<ExportFile>> releaseRecordPending_;
    std::size_t releaseRecordUnfinished_{};
    std::uint64_t releaseRecordSerial_{};
    // The rules that were in force when the release was asked for.  The
    // guard of every batch and the record of what was released use them, so
    // a change of the rules in the window while the pets are on their way
    // only counts for the next release.
    ::cabbird::plugins::kibo_release::Config releaseSentConfig;
    std::uint64_t releaseSentRulesVersion{};
    // The pets that are to be given away.
    std::atomic<std::shared_ptr<const ReleaseRequest>> releaseRequest;
    // The pet whose box the player wants to see.  Zero when there is none.
    std::atomic<std::uint64_t> releaseLocateRequest{0};
    // The pets the window chose, and their names.  The window fills them and
    // puts them into the request that the game domain takes away, for the
    // game domain never reads them itself.
    std::vector<std::uint64_t> releaseChosenGuids;
    std::vector<std::string> releaseChosenNames;
    // The names of the pets that are chosen, as they are shown to the
    // player.  They are made when the button is armed.
    std::string releaseChosenNamesText;
    std::string releaseValueWarning;
    // idle, scanning, ready, sending, locking or failed.
    std::string releaseStage{"idle"};
    std::string releaseStatus{};
    // The pets that are given away now, and the answer of the server.
    std::vector<std::uint64_t> releasePending;
    bool releaseDryRun{};
    ULONGLONG releaseDeadline{};
    // Poll the managed reply inbox at a bounded rate.
    ULONGLONG releaseCheckAt{};
    std::atomic_bool releaseScanRequested{false};
    // When the scan of the warehouse is to be tried again, and until when
    // it is to be tried, for the metadata of the game is not all there
    // while the game is loading.
    ULONGLONG releaseScanRetry{};
    ULONGLONG releaseScanDeadline{};
    // The pets that are locked or unlocked now, one request at a time.
    ::cabbird::plugins::kibo_release::LockBatch lockBatch;
    std::vector<std::uint64_t> lockPending;
    bool lockTarget{true};
    std::atomic<std::shared_ptr<const LockRequest>> lockRequest;
    ULONGLONG lockCheckAt{};
    std::atomic_bool lockStopRequested{false};
    // The number of pets the progress was last told for.
    std::size_t lockReported{~0ull};
    // The pet the game domain is showing in its box, and how far that has
    // got.  Only the game domain reads or writes these.
    std::uint64_t locateGuid{};
    int locateBox{};
    LocatePhase locatePhase{LocatePhase::none};
    ULONGLONG locateDeadline{};

    // The window owns the things below, for the game domain never reads
    // them and it is the only one that writes them.
    //
    // The rules as the player left them.
    ::cabbird::plugins::kibo_release::Config releaseRules;
    // The version of the rules of the window.  It grows every time the
    // player changes one, and the game domain works the rows out again when
    // it is not the version it has.
    std::uint64_t releaseRulesWindowVersion{};
    // The pets the player chose, by their identity.
    std::unordered_set<std::uint64_t> releaseChosen;
    // The tier the list is filtered by: -1 for all of them, 0..3 for the four
    // release tiers, or 4 for the starlit pets.
    int releaseTierFilter{-1};
    // The text the list is searched by.
    char releaseSearch[64]{};
    // The rows that are shown, and the picture they were taken from.
    std::vector<std::size_t> releaseVisible;
    std::uint64_t releaseVisibleGeneration{};
    bool releaseVisibleDirty{true};
    // Whether the pets are to be given away on the next press of the button.
    // The button asks twice, for the giving away of a pet cannot be undone.
    bool releaseArmed{false};
    // The word of the button of the release, and the number of pets it says.
    // They are made when the number changes and not every frame.
    std::string releaseLabel;
    std::size_t releaseLabelCount{~0ull};
    // Whether the button was armed the last time the word was made, for
    // the word of the two is not the same.
    bool releaseLabelArmed{false};
    // How many of the pets that were chosen are of the hard tier and are
    // not given away.
    // The pets that are chosen and are of the hard tier, and the word that
    // says how many of them there are.  The word is made when the number
    // changes and not every frame.
    std::size_t releaseBlockedCount{~0ull};
    std::string releaseBlockedLabel;
    // The word of the button that chooses every pet of the list.
    std::string selectAllLabel;
    std::size_t selectAllCount{~0ull};
    bool selectAllEvery{false};
    // Which of the words the button had: safe pets, every one, or every one
    // of a list filtered by the lock.
    int selectAllKind{-1};
    // The lock the list is filtered by: 0 any, 1 locked, 2 not locked.
    int releaseLockFilter{0};
    // The pause between two lock requests as the window shows it, in
    // milliseconds.
    std::uint32_t uiLockDelayMs{1500};
    // The language of the names as the window shows it.
    int uiNameLanguage{0};
    std::string labelNameLanguage;
    std::array<std::string, 4> nameLanguageLabels;
    // The words of the buttons of the letters of the grade, and the heads of
    // the columns of the list.
    std::array<std::string, 9> gradeLabels;
    std::array<std::string, 7> columnLabels;
    std::string labelLockDelay;
    std::string labelUnlockWarning;
    std::string labelUnlockCancel;
    std::string labelLockStop;
    // The words of the buttons of the lock, made when the numbers change.
    std::string lockLabel;
    std::size_t lockLabelCount{~0ull};
    std::string unlockLabel;
    std::size_t unlockLabelCount{~0ull};
    bool unlockLabelArmed{false};
    // An unlock asks twice.  The pets it was armed for are kept, and the
    // window looks them up every frame to find out that the choice is not
    // the one that was armed.
    bool unlockArmed{false};
    std::unordered_set<std::uint64_t> unlockArmedGuids;
    std::string unlockNamesText;
    std::size_t unlockKeepCount{~0ull};
    std::string unlockKeepLabel;
    // The pure safety switch and the custom rules of the player.
    std::string labelSafetyOnly;
    std::string labelSafetyOnlyActive;
    std::string labelCustomRules;
    std::string labelCustomRulesTitle;
    std::string labelAddRule;
    std::string labelCopyRule;
    std::string labelMoveUpRule;
    std::string labelMoveDownRule;
    std::string labelRuleEmptyHint;
    std::string labelDeleteRule;
    std::string labelRuleEnabled;
    std::string labelRuleLabel;
    std::string labelRuleSpecies;
    std::string labelRuleAptitude;
    std::string labelRuleTalents;
    std::string labelRuleGenes;
    std::string labelRuleGenesAll;
    std::string labelRuleGenesAny;
    std::string labelRuleMinLabor;
    std::string labelRuleEmpty;
    std::string labelRuleClose;
    std::string labelRuleLimit;
    std::string labelRuleApply;
    std::string labelRuleAny;
    std::string labelRuleSelected;
    std::string labelRuleClear;
    std::string labelRuleDone;
    std::string labelRuleNoOptions;
    std::string labelRulePickerSpecies;
    std::string labelRulePickerTalents;
    std::string labelRulePickerGenes;
    // The list the player is choosing a condition from: 0 none, 1 species,
    // 2 talents, 3 genes.  It belongs to the rule at rulePickerRule.
    int rulePickerKind{0};
    int rulePickerRule{-1};
    std::vector<std::pair<int, std::string>> rulePickerItems;
    std::array<std::string, 10> ruleAptitudeLabels;
    bool customRulesOpen{false};
    std::vector<CustomRuleDraft> customRuleDrafts;
    // A notice kept after applying rules that had no condition set.
    std::string customRuleNotice;
    // The preview of a release.
    std::string labelPreviewOpen;
    std::string labelPreviewTitle;
    std::string labelPreviewClose;
    std::string labelPreviewDryRun;
    std::string labelPreviewConfirm;
    std::string labelPreviewStale;
    std::string labelPreviewSpeciesHeader;
    std::string labelPreviewPetsHeader;
    std::string labelPreviewEmpty;
    std::string labelPreviewDryResult;
    ReleasePreview releasePreview;
};

// The language the names are shown in now.
::cabbird::plugins::kibo_release::NameLanguage CurrentNameLanguage(const Context& c) {
    return ::cabbird::plugins::kibo_release::ResolveNameLanguage(
        kNameLanguages[static_cast<std::size_t>(c.settings.nameLanguage)], c.text.Locale());
}

// Puts the names of the works and the talents of the tables into the
// language that is chosen.  A name is put into it when the game wrote the
// Japanese name of the table, and any other stays the one of the game.
void ApplyNames(Context& c) {
    using ::cabbird::plugins::kibo_release::PetNames;
    const auto language = CurrentNameLanguage(c);
    const auto apply = [&](const std::vector<std::pair<int, std::string>>& game, PetNames::Kind kind) {
        auto names = game;
        for (auto& [id, name] : names)
            if (const auto* translated = c.names.Translate(language, kind, id, name)) name = *translated;
        return names;
    };
    c.releaseTables.laborNames = apply(c.gameLaborNames, PetNames::Labor);
    c.releaseTables.talentNames = apply(c.gameTalentNames, PetNames::Talent);
    c.releaseNameLanguage = c.settings.nameLanguage;
}

// Tells the log how many names stay the ones the game wrote, for a name the
// table does not know is shown as it is.
void LogNamesKept(Context& c) {
    if (CurrentNameLanguage(c) == ::cabbird::plugins::kibo_release::NameLanguage::Game) return;
    c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView("KiboRelease: " +
        std::to_string(c.releaseNamesKept) + " of " + std::to_string(c.releasePets.size()) +
        " pet names are shown as the game wrote them"));
}

// The rows of the list of the pets are built from the pets of the scan.
void BuildReleaseRows(Context& c);
void PublishReleaseView(Context& c);
void SayRelease(Context& c, const char* stage, std::string status);

// Tells the game domain what the window wants.
//
// The window and the game domain are threads of their own, and the window
// says what it wants instead of touching the things of the game.
void PublishAsk(Context& c) {
    auto ask = std::make_shared<WindowAsk>();
    ask->rules = c.releaseRules;
    ask->rulesVersion = c.releaseRulesWindowVersion;
    ask->autoRefresh = c.uiAutoRefresh;
    ask->refreshSeconds = c.uiRefreshSeconds;
    ask->lockDelayMs = c.uiLockDelayMs;
    ask->nameLanguage = c.uiNameLanguage;
    c.windowAsk.store(std::move(ask), std::memory_order_release);
}

inline CabbirdStatusV1 Success() { return {CABBIRD_STATUS_V1_OK, 0, {nullptr, 0}}; }

// The reason the server gives for a refusal, in the words of the player.
std::string ReleaseErrorText(const sdk::Localizer& text, int code) {
    switch (code) {
        case -1:
            // The server did not answer at all, for the answer of the
            // server that says nothing is not a refusal.
            return text.Text("release.status.no_answer", "the server did not answer");
        case -3:
            return text.Text("release.error.account_changed", "Account changed; read the warehouse again");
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
        default: {
            // The code of the server is not known, and it is told as it is.
            const std::string number = std::to_string(code);
            const std::array<std::string_view, 1> values{number};
            return text.Format("release.error.other", "the server refused: the code is {0}", values);
        }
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

// Used by Worker tasks and by Lifecycle Stop after the host drains callbacks.
bool WriteExportFile(Context& c, const ExportFile& job) {
    const auto write = [&]() {
        if (!MakeDirectory(job.directory)) return false;
        const std::wstring temporary = job.path + L".tmp";
        {
            std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
            if (!stream) return false;
            stream.write(job.data.data(), static_cast<std::streamsize>(job.data.size()));
            stream.flush();
            if (!stream) return false;
            stream.close();
            if (!stream) return false;
        }
        if (MoveFileExW(temporary.c_str(), job.path.c_str(), MOVEFILE_REPLACE_EXISTING))
            return true;
        DeleteFileW(temporary.c_str());
        return false;
    };
    try { if (write()) return true; } catch (...) {}
    if (c.core && c.core->log) {
        const std::string detail = "KiboRelease: the file could not be written: " + job.name;
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(detail));
    }
    return false;
}

void CABBIRD_CALL ExportWriteTask(void* raw, CabbirdGenerationHandleV1) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        std::shared_ptr<ExportFile> job;
        {
            std::scoped_lock lock(c.exportLock_);
            if (c.exportPending_.empty()) return;
            job = std::move(c.exportPending_.front());
            c.exportPending_.pop_front();
        }
        const bool succeeded = WriteExportFile(c, *job);
        std::scoped_lock lock(c.exportLock_);
        job->succeeded = succeeded;
        job->completed = true;
    } catch (...) {}
}

// Game alone owns the report and deduplication state. Worker only acknowledges I/O.
void CollectExportResult(Context& c) {
    std::shared_ptr<ExportFile> job;
    {
        std::scoped_lock lock(c.exportLock_);
        if (!c.exportActive_ || !c.exportActive_->completed) return;
        job = std::move(c.exportActive_);
    }
    if (!job->succeeded) {
        c.report.stage = "failed";
        c.report.error = job->name == "inventory.json"
            ? c.text.Text("export.error.goods_not_written", "the goods could not be written down")
            : c.text.Text("export.error.pets_not_written", "the pets could not be written down");
        c.step = 4;
        return;
    }
    if (job->name == "inventory.json") {
        c.lastGoods = std::move(job->data);
        c.step = 1;
    } else {
        c.lastPets = std::move(job->data);
        ++c.report.exports;
        c.report.stage = "done";
        c.report.error.clear();
        c.step = 4;
    }
}

// The name of the directory of one account.
//
// The name comes from the game, and it is put into a path, so it is looked
// at before it is used.  A name that has a path in it is not a name, and a
// name that is not made of letters and marks is not one either.
bool SafeFolderName(const std::string& uid, std::string& out) {
    out.clear();
    if (uid.empty() || uid.size() > 64) return false;
    for (const auto character : uid) {
        const auto value = static_cast<unsigned char>(character);
        const auto letter = (value >= '0' && value <= '9') || (value >= 'A' && value <= 'Z') ||
                            (value >= 'a' && value <= 'z') || value == '-' || value == '_';
        if (!letter) return false;
    }
    out = uid;
    return true;
}

// Writes one file of the export.  The files of two accounts do not mix, for
// they are put in a directory of their own.
bool WriteExport(Context& c, const std::string& uid, const char* name, const std::string& data) {
    if (c.stateDirectory.empty() || !c.scheduler || !c.scheduler->schedule) return false;
    auto job = std::make_shared<ExportFile>();
    job->directory = c.stateDirectory;
    std::string folder;
    if (SafeFolderName(uid, folder)) {
        job->directory += std::wstring(folder.begin(), folder.end());
        job->directory += L'\\';
    } else if (!uid.empty()) {
        // The name of the account is not one that may be used, so the file
        // goes into the directory of the plugin itself.
        if (c.core && c.core->log) {
            const std::string detail =
                "KiboRelease: the name of the account is not one that may be used, and the "
                "files are written into the directory of the plugin";
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(detail));
        }
    }
    job->path = job->directory + std::wstring(name, name + std::strlen(name));
    job->name = name;
    job->data = data;
    {
        // The file is handed to the worker of the host and not taken away
        // from here, for the worker may never come to it and the file must
        // not be lost.
        std::scoped_lock lock(c.exportLock_);
        c.exportPending_.push_back(job);
        c.exportActive_ = job;
    }
    CabbirdGenerationHandleV1 task{};
    const auto status = c.scheduler->schedule(c.scheduler->user, 0, ExportWriteTask, &c, &task);
    if (!Succeeded(status)) {
        // The worker was not given the task, so the file is taken
        // back out of the queue.  A file that is left there may be
        // written later, and then it is an old file that is written
        // over a new one.
        std::scoped_lock lock(c.exportLock_);
        const auto found = std::find(c.exportPending_.begin(), c.exportPending_.end(), job);
        if (found != c.exportPending_.end()) c.exportPending_.erase(found);
        c.exportActive_.reset();
        return false;
    }
    return true;
}

void CABBIRD_CALL ReleaseRecordWriteTask(void* raw, CabbirdGenerationHandleV1) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        std::shared_ptr<ExportFile> job;
        {
            std::scoped_lock lock(c.releaseRecordLock_);
            if (c.releaseRecordPending_.empty()) return;
            job = std::move(c.releaseRecordPending_.front());
            c.releaseRecordPending_.pop_front();
        }
        const bool succeeded = WriteExportFile(c, *job);
        {
            std::scoped_lock lock(c.releaseRecordLock_);
            job->succeeded = succeeded;
            job->completed = true;
            if (c.releaseRecordUnfinished_ > 0) --c.releaseRecordUnfinished_;
        }
    } catch (...) {}
}

// Hands one local record of a release to the worker.  The record is never
// changed again and every record has a name of its own.
bool QueueReleaseRecord(Context& c, const std::string& data) {
    if (c.stateDirectory.empty() || !c.scheduler || !c.scheduler->schedule) return false;
    SYSTEMTIME now{};
    ::GetLocalTime(&now);
    char stamp[64]{};
    std::snprintf(stamp, sizeof(stamp), "release-%04u%02u%02u-%02u%02u%02u-%03u.json",
        now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
    auto job = std::make_shared<ExportFile>();
    job->directory = c.stateDirectory + L"release-history";
    job->name = stamp;
    job->data = data;
    {
        std::scoped_lock lock(c.releaseRecordLock_);
        const auto serial = ++c.releaseRecordSerial_;
        if (serial > 1) {
            const std::string base(stamp, std::strlen(stamp) - 5);
            job->name = base + "-" + std::to_string(serial) + ".json";
        }
        job->path = job->directory + L'\\' + std::wstring(job->name.begin(), job->name.end());
        c.releaseRecordPending_.push_back(job);
        ++c.releaseRecordUnfinished_;
    }
    CabbirdGenerationHandleV1 task{};
    const auto status = c.scheduler->schedule(c.scheduler->user, 0, ReleaseRecordWriteTask, &c, &task);
    if (!Succeeded(status)) {
        std::scoped_lock lock(c.releaseRecordLock_);
        const auto found = std::find(c.releaseRecordPending_.begin(), c.releaseRecordPending_.end(), job);
        if (found != c.releaseRecordPending_.end()) c.releaseRecordPending_.erase(found);
        if (c.releaseRecordUnfinished_ > 0) --c.releaseRecordUnfinished_;
        return false;
    }
    return true;
}

// Each Game callback copies at most sixty pets. Only native snapshots and
// runtime-owned metadata survive between callbacks.
CabbirdStatusV1 ReleaseScanStep(void* user, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(user);
    try {
        NativeRuntime runtime(*api, &c.runtimeMetadata);
        inventory::Data data(runtime);
        if (!c.scanActive) {
            c.scanData.Begin(runtime, data, true);
            c.scanActive = true;
        }
        if (!c.scanData.Batch(runtime, data)) return Success();
        const auto document = c.scanData.Finish(runtime, data, true);
        std::vector<::cabbird::plugins::kibo_release::Pet> pets;
        ::cabbird::plugins::kibo_release::Tables tables;
        std::string uid, error;
        if (!::cabbird::plugins::kibo_release::ParseScan(document.dump(), pets, tables, uid, error))
            throw std::runtime_error(error);
        c.releaseOwner = c.scanData.owner;
        c.scanData.Clear(); c.scanActive = false;
        c.releaseScanRetry = c.releaseScanDeadline = 0;
        c.releaseTables = std::move(tables);
        c.gameLaborNames = c.releaseTables.laborNames;
        c.gameTalentNames = c.releaseTables.talentNames;
        ApplyNames(c);
        c.releasePets = std::move(pets);
        c.releaseVerdicts = ::cabbird::plugins::kibo_release::JudgeAll(c.releaseConfig, c.releaseTables, c.releasePets);
        std::map<std::string, std::size_t> unknown;
        for (const auto& pet : c.releasePets) for (const auto& field : pet.uncertainReasons) ++unknown[field];
        for (const auto& [field, count] : unknown) c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
            StringView("KiboRelease: cannot confirm " + field + " for " + std::to_string(count) + " pets"));
        BuildReleaseRows(c);
        LogNamesKept(c);
        const auto count = std::to_string(c.releasePets.size());
        const std::array<std::string_view, 1> values{count};
        SayRelease(c, "ready", c.text.Format("release.status.warehouse", "the warehouse holds {0} pets", values));
        return Success();
    } catch (const std::exception& e) {
        c.scanData.Clear(); c.scanActive = false;
        const std::string why = e.what();
        if (why.find("unavailable") != std::string::npos) {
            if (!c.releaseScanDeadline) c.releaseScanDeadline = GetTickCount64() + 30000;
            c.releaseScanRetry = GetTickCount64() + 1000;
            SayRelease(c, "scanning", c.text.Text("release.status.waiting_game",
                "The game data is unavailable; retrying shortly"));
        } else SayRelease(c, "failed", c.text.Text("release.status.scan_failed", "the warehouse could not be read"));
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
            StringView("KiboRelease: native scan failed: " + why));
    } catch (...) {
        c.scanData.Clear(); c.scanActive = false;
        SayRelease(c, "failed", c.text.Text("release.status.unexpected", "unexpected failure"));
    }
    return Success();
}

bool LiveRulesAllow(Context& c, NativeRuntime& runtime, cabbird::plugins::native::Object* pet) {
    using cabbird::plugins::native::Require;
    cabbird::plugins::kibo_release::Pet current;
    const auto guid = runtime.Read<std::uint64_t>(pet, "guid", "System.UInt64");
    current.guid = guid;
    current.petId = runtime.Read<std::int32_t>(pet, "configId", "System.Int32");
    current.isLock = runtime.Read<bool>(pet, "isLock", "System.Boolean");
    current.canNotRelease = runtime.Read<bool>(pet, "canNotRelease", "System.Boolean");
    // The hard tier of the rules is made of the live state of the pet: where
    // it is kept, whether it is in use, and whether anything was put into it.
    // A field left at its default here would hide that protection, so every
    // one of them is read the way the scan reads it.
    current.lv = runtime.Read<std::int32_t>(pet, "lv", "System.Int32");
    current.catchLv = static_cast<int>(runtime.Read<std::uint32_t>(pet, "catchLevel", "System.UInt32"));
    current.favorLv = static_cast<int>(runtime.Read<std::uint32_t>(pet, "favorLv", "System.UInt32"));
    current.heroId = runtime.Read<std::uint64_t>(pet, "heroId", "System.UInt64");
    current.mountRoulettePos = static_cast<int>(runtime.Read<std::uint32_t>(pet, "roulettePos", "System.UInt32"));
    current.showBuildGuid = runtime.Read<std::uint32_t>(pet, "showBuildGuid", "System.UInt32");
    current.special = runtime.Read<std::int32_t>(pet, "special", "Protocal.Cs.PetSpecialType");
    const auto workState = runtime.Read<std::int32_t>(pet, "workStatus", "Protocal.Cs.PetStationedWorkStatusType");
    const auto workBuild = runtime.Read<std::uint32_t>(pet, "workBuild", "System.UInt32");
    auto* store = inventory::Store(runtime);
    const auto flag = [&](const char* method) {
        auto id = guid;
        return runtime.Value<bool>(inventory::Call(runtime, store, method, "System.Boolean",
                                                   {"System.UInt64"}, {&id}));
    };
    current.isFlash = flag("GetIsFlash");
    current.isColor = flag("GetIsColor") ||
        runtime.Read<std::uint32_t>(pet, "color", "System.UInt32") != 0;
    current.isSpecial = flag("GetIsSpecial");
    auto* comprehension = runtime.Ref(pet, "comprehension",
                                      "System.Collections.Generic.List<Protocal.Cs.Comprehension>");
    Require(comprehension != nullptr, "Pet comprehension is unavailable");
    for (auto* item : runtime.Items(comprehension)) {
        Require(item != nullptr, "Pet comprehension entry is unavailable");
        current.comprehensionFed.push_back(
            runtime.Value<bool>(inventory::Call(runtime, item, "get_feedFruit", "System.Boolean")));
    }
    inventory::Export home;
    home.ReadAssignments(runtime);
    current.inHomeHub = home.hub.count(guid) != 0 || workState != 0;
    if (const auto found = home.ranched.find(guid); found != home.ranched.end())
        current.ranchBlockId = static_cast<int>(found->second.block);
    current.workBuildId = home.stationed.count(guid) != 0 || home.builds.count(workBuild) != 0 ? 1 : 0;
    inventory::Data data(runtime);
    const auto box = runtime.Read<std::uint32_t>(pet, "boxId", "System.UInt32") / 100;
    if (box) {
        for (const auto* method : {"getPetBoxCustomName", "getPetBoxDisplayName", "getPetBoxName"}) {
            current.boxName = data.Text(data.Optional(data.petStore, method, {data.x.Box(box)}));
            if (!current.boxName.empty()) break;
        }
        Require(!current.boxName.empty(), "Pet box name is unavailable");
    }
    // The overall grade rank is the one thing the rules cannot tell without
    // the tables of the store.  It is read as the scan reads it; a pet whose
    // rank cannot be read is uncertain, and an uncertain pet is never given
    // away.
    cabbird::plugins::native::Object* raw = nullptr;
    if (auto* list = data.Optional(data.petStore, "getPetList")) {
        for (auto* key : data.x.Keys(list)) {
            auto* item = data.x.Get(list, key);
            auto* field = data.x.Get(item, "guid");
            if (field && data.Identity(field) == guid) { raw = item; break; }
        }
    }
    for (const auto* method : {"getPetProperty", "getPetProperty_New", "getPetPropertyMap",
                               "getPetOriginalProperty_New"}) {
        if (current.gradeRank > 0) break;
        auto* property = raw ? data.Optional(data.petStore, method, {raw}) : nullptr;
        if (!property) property = data.Optional(data.petStore, method, {data.x.Box(guid)});
        if (!property || !data.x.IsTable(property)) continue;
        current.gradeRank = static_cast<int>(data.Number(data.Get(property, "gradeRank")));
    }
    if (current.gradeRank <= 0) {
        current.uncertain = true;
        current.uncertainReasons.push_back("grade_rank");
    }
    // One pet alone is the last of its species to the rules, and every pet
    // would be refused.  That rule is for the whole warehouse: ReleaseDoStep
    // has seen to it already.
    auto rules = c.releaseSentConfig;
    rules.keepOnePerSpecies = false;
    const auto verdict = cabbird::plugins::kibo_release::JudgeAll(
        rules, c.releaseTables, {current})[0];
    return !verdict.locked && verdict.tier != cabbird::plugins::kibo_release::Tier::HardProtect;
}

CabbirdStatusV1 ReleaseDoStep(void* user, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(user);
    try {
        if (c.releaseSentConfig.safetyOnly) {
            c.releasePending.clear();
            c.releaseDryRun = false;
            SayRelease(c, "ready", c.text.Text("release.status.safety_only",
                "Safety mode is on: no pet may be given away"));
            return Success();
        }
        NativeRuntime runtime(*api, &c.runtimeMetadata);
        // A locked pet never leaves, whether the one-per-species rule is on or
        // off.  Read the live warehouse so a lock set after the scan holds.
        std::unordered_set<std::uint64_t> lockedNow;
        for (auto* pet : runtime.Items(inventory::OwnPets(runtime, inventory::Store(runtime)))) {
            if (pet && runtime.Read<bool>(pet, "isLock", "System.Boolean"))
                lockedNow.insert(runtime.Read<std::uint64_t>(pet, "guid", "System.UInt64"));
        }
        if (!lockedNow.empty()) {
            const auto before = c.releasePending.size();
            c.releasePending.erase(std::remove_if(c.releasePending.begin(), c.releasePending.end(),
                [&lockedNow](std::uint64_t guid) { return lockedNow.count(guid) != 0; }),
                c.releasePending.end());
            const auto refused = before - c.releasePending.size();
            if (refused) c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(
                "KiboRelease: " + std::to_string(refused) + " locked pets stay"));
        }
        if (c.releasePending.empty()) {
            c.releaseDryRun = false;
            SayRelease(c, "ready", c.text.Text("release.status.kept_locked",
                "Nothing was released: locked pets are never given away"));
            return Success();
        }
        if (c.releaseSentConfig.keepOnePerSpecies) {
            // By the warehouse as it is now, which may not be the one that
            // was scanned.
            std::vector<std::pair<std::uint64_t, int>> warehouse;
            for (auto* pet : runtime.Items(inventory::OwnPets(runtime, inventory::Store(runtime)))) {
                if (pet) warehouse.emplace_back(runtime.Read<std::uint64_t>(pet, "guid", "System.UInt64"),
                                                runtime.Read<std::int32_t>(pet, "configId", "System.Int32"));
            }
            auto allowed = ::cabbird::plugins::kibo_release::LeaveOnePerSpecies(
                c.releasePets, warehouse, c.releasePending);
            if (allowed.size() != c.releasePending.size()) {
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView("KiboRelease: " +
                    std::to_string(c.releasePending.size() - allowed.size()) +
                    " pets stay, for one of every species is kept"));
            }
            c.releasePending = std::move(allowed);
            if (c.releasePending.empty()) {
                c.releaseDryRun = false;
                SayRelease(c, "ready", c.text.Text("release.status.kept_one",
                    "nothing was given away: one pet of every species is kept"));
                return Success();
            }
        }
        if (c.releaseDryRun) {
            const auto count = std::to_string(c.releasePending.size());
            const std::array<std::string_view, 1> values{count};
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(
                "KiboRelease: dry run, " + count + " pets would have been given away"));
            SayRelease(c, "ready", c.text.Format("release.status.dry_run",
                "Dry run: {0} pets would have been given away; nothing was released", values));
            c.releasePending.clear();
            c.releaseDryRun = false;
            return Success();
        }
        c.nativeRelease.Begin(runtime, c.releaseOwner, c.releasePending, GetTickCount64(),
            [&c](auto& r, auto* pet) { return LiveRulesAllow(c, r, pet); });
        const auto count = std::to_string(c.releasePending.size());
        const std::array<std::string_view, 1> values{count};
        SayRelease(c, "sending", c.text.Format("release.status.sending", "the game is asked to give {0} pets away", values));
        c.releaseDeadline = GetTickCount64() + 22000 + c.releasePending.size() * 12000;
        c.releaseCheckAt = 0;
    } catch (const std::exception& e) {
        c.releaseDryRun = false;
        SayRelease(c, "failed", c.text.Text("release.status.not_taken", "the game did not take the request"));
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
            StringView(std::string("KiboRelease: native release refused: ") + e.what()));
    } catch (...) {
        c.releaseDryRun = false;
        SayRelease(c, "failed", c.text.Text("release.status.unexpected", "unexpected failure"));
    }
    return Success();
}

nlohmann::json PetRecordJson(const ::cabbird::plugins::kibo_release::Pet& pet) {
    nlohmann::json row;
    row["guid"] = pet.guid;
    row["pet_id"] = pet.petId;
    row["name"] = pet.name;
    row["lv"] = pet.lv;
    row["grade"] = pet.grade;
    row["grade_rank"] = pet.gradeRank;
    row["locked"] = pet.isLock;
    row["box_name"] = pet.boxName;
    row["mount_speed"] = pet.mountSpeed;
    row["pet_talent_id"] = pet.petTalentId;
    row["comprehension_levels"] = pet.comprehensionLevels;
    row["comprehension_fed"] = pet.comprehensionFed;
    row["labor"] = nlohmann::json::array();
    for (const auto& [id, score] : pet.laborInfo)
        row["labor"].push_back({{"id", id}, {"score", score}});
    row["genes"] = nlohmann::json::array();
    for (const auto& [id, position] : pet.genes)
        row["genes"].push_back({{"id", id}, {"position", position}});
    row["talents"] = pet.talentIds;
    row["color_mat_id"] = pet.colorMatId;
    row["special"] = pet.special;
    row["favor_lv"] = pet.favorLv;
    row["catch_lv"] = pet.catchLv;
    row["hero_id"] = pet.heroId;
    row["can_not_release"] = pet.canNotRelease;
    row["uncertain"] = pet.uncertain;
    return row;
}

void RecordConfirmedRelease(Context& c, const std::vector<std::uint64_t>& gone) {
    if (gone.empty()) return;
    try {
        SYSTEMTIME now{};
        ::GetLocalTime(&now);
        char time[48]{};
        std::snprintf(time, sizeof(time), "%04u-%02u-%02u %02u:%02u:%02u.%03u",
            now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
        nlohmann::json document;
        document["time"] = time;
        document["rules_version"] = c.releaseSentRulesVersion;
        document["rules"] = ReadDocument(c.releaseSentConfig.to_json());
        document["pets"] = nlohmann::json::array();
        for (const auto guid : gone) {
            const auto found = std::find_if(c.releasePets.begin(), c.releasePets.end(),
                [guid](const auto& pet) { return pet.guid == guid; });
            if (found != c.releasePets.end()) document["pets"].push_back(PetRecordJson(*found));
        }
        if (!QueueReleaseRecord(c, document.dump())) {
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                StringView("KiboRelease: the release record could not be queued"));
        }
    } catch (...) {
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
            StringView("KiboRelease: the release record could not be made"));
    }
}

CabbirdStatusV1 ReleaseCheckStep(void* user, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(user);
    try {
        NativeRuntime runtime(*api, &c.runtimeMetadata);
        c.nativeRelease.Tick(runtime, GetTickCount64(),
            [&c](auto& r, auto* pet) { return LiveRulesAllow(c, r, pet); });
        if (!c.nativeRelease.Done()) return Success();
        const auto& gone = c.nativeRelease.Confirmed();
        RecordConfirmedRelease(c, gone);
        std::erase_if(c.releasePets, [&](const auto& pet) {
            return std::find(gone.begin(), gone.end(), pet.guid) != gone.end();
        });
        c.releaseVerdicts = ::cabbird::plugins::kibo_release::JudgeAll(c.releaseConfig, c.releaseTables, c.releasePets);
        BuildReleaseRows(c);
        const auto code = c.nativeRelease.Code();
        const auto count = std::to_string(gone.size());
        if (code) {
            const auto reason = ReleaseErrorText(c.text, code);
            const std::array<std::string_view, 2> values{count, reason};
            SayRelease(c, "failed", c.text.Format("release.status.gave_some",
                "the server gave {0} pets away and refused the rest: {1}", values));
        } else {
            const std::array<std::string_view, 1> values{count};
            SayRelease(c, "ready", c.text.Format("release.status.gave_all", "the server gave {0} pets away", values));
        }
        c.releasePending.clear();
    } catch (const std::exception& e) {
        if (GetTickCount64() >= c.releaseDeadline)
            SayRelease(c, "failed", c.text.Text("release.status.no_answer", "the server did not answer"));
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
            StringView(std::string("KiboRelease: native release check failed: ") + e.what()));
    } catch (...) {
        if (GetTickCount64() >= c.releaseDeadline)
            SayRelease(c, "failed", c.text.Text("release.status.no_answer", "the server did not answer"));
    }
    return Success();
}

// The reason a batch of locks stopped, in the words of the player.  The codes
// of the server are the ones of the release.
std::string LockErrorText(const sdk::Localizer& text, int code) {
    switch (code) {
        case -4:
            return text.Text("lock.error.interrupted", "the game data could not be read");
        case -5:
            return text.Text("lock.error.stopped", "stopped by the player");
        case 10846:
            return text.Text("lock.error.not_sent", "the lock request did not go out");
        default:
            return ReleaseErrorText(text, code);
    }
}

// Tells the window how far the batch of locks is, when that has changed.
void SayLockProgress(Context& c) {
    const auto handled = c.lockBatch.Handled();
    if (handled == c.lockReported) return;
    c.lockReported = handled;
    const auto done = std::to_string(handled);
    const auto total = std::to_string(c.lockBatch.Total());
    const std::array<std::string_view, 2> values{done, total};
    SayRelease(c, "locking", c.lockBatch.Lock()
        ? c.text.Format("lock.status.locking", "locking {0}/{1}", values)
        : c.text.Format("lock.status.unlocking", "unlocking {0}/{1}", values));
}

CabbirdStatusV1 LockBeginStep(void* user, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(user);
    try {
        NativeRuntime runtime(*api, &c.runtimeMetadata);
        c.lockStopRequested.store(false, std::memory_order_release);
        c.lockBatch.Begin(runtime, c.releaseOwner, std::move(c.lockPending), c.lockTarget);
        c.lockPending.clear();
        c.lockReported = ~0ull;
        c.lockCheckAt = 0;
        SayLockProgress(c);
    } catch (const std::exception& e) {
        c.lockPending.clear();
        SayRelease(c, "failed", c.text.Text("lock.status.not_taken", "the game did not take the lock request"));
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
            StringView(std::string("KiboRelease: lock batch refused: ") + e.what()));
    } catch (...) {
        c.lockPending.clear();
        SayRelease(c, "failed", c.text.Text("release.status.unexpected", "unexpected failure"));
    }
    return Success();
}

// The batch is over: the pets that changed are changed in the scan as well,
// for the server has said so, and the rows are made again.
void FinishLock(Context& c, NativeRuntime& runtime) {
    const auto lock = c.lockBatch.Lock();
    const auto code = c.lockBatch.Code();
    const std::unordered_set<std::uint64_t> settled(c.lockBatch.Settled().begin(), c.lockBatch.Settled().end());
    for (auto& pet : c.releasePets)
        if (settled.count(pet.guid) != 0) pet.isLock = lock;
    c.releaseVerdicts = ::cabbird::plugins::kibo_release::JudgeAll(c.releaseConfig, c.releaseTables, c.releasePets);
    BuildReleaseRows(c);
    const auto count = std::to_string(settled.size());
    const auto total = std::to_string(c.lockBatch.Total());
    c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView("KiboRelease: " +
        std::string(lock ? "lock" : "unlock") + " batch done: " + count + "/" + total +
        ", code " + std::to_string(code)));
    if (code) {
        const auto reason = LockErrorText(c.text, code);
        const std::array<std::string_view, 3> values{count, total, reason};
        // A refusal of the server or a stop leaves the scan true.  A batch
        // that was cut off leaves the last pet unknown, so the stage fails
        // and the player reads the warehouse again before the next batch.
        const auto cut = code == -1 || code == -3 || code == -4 || code == 10846;
        SayRelease(c, cut ? "failed" : "ready", lock
            ? c.text.Format("lock.status.locked_some", "locked {0} of {1}; the rest were not done: {2}", values)
            : c.text.Format("lock.status.unlocked_some", "unlocked {0} of {1}; the rest were not done: {2}", values));
    } else {
        const std::array<std::string_view, 1> values{count};
        SayRelease(c, "ready", lock
            ? c.text.Format("lock.status.locked_all", "locked {0} pets", values)
            : c.text.Format("lock.status.unlocked_all", "unlocked {0} pets", values));
    }
    c.lockBatch.Reset(runtime);
    c.lockReported = ~0ull;
    // The game shows the new lock when the server tells it so.  The pets it
    // does not show yet are told in the log, for the next scan reads them.
    // Another account or a warehouse that cannot be read has nothing to show.
    if (settled.empty() || code == -3 || code == -4) return;
    try {
        std::size_t behind = 0;
        for (auto* pet : runtime.Items(inventory::OwnPets(runtime, inventory::Store(runtime)))) {
            if (pet && settled.count(runtime.Read<std::uint64_t>(pet, "guid", "System.UInt64")) != 0 &&
                runtime.Read<bool>(pet, "isLock", "System.Boolean") != lock) ++behind;
        }
        if (behind) c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView("KiboRelease: " +
            std::to_string(behind) + " pets do not show the new lock in the game yet"));
    } catch (const std::exception& e) {
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
            StringView(std::string("KiboRelease: the lock state could not be read back: ") + e.what()));
    }
}

CabbirdStatusV1 LockCheckStep(void* user, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(user);
    try {
        NativeRuntime runtime(*api, &c.runtimeMetadata);
        try {
            if (c.lockStopRequested.exchange(false)) c.lockBatch.RequestStop();
            c.lockBatch.Tick(runtime, GetTickCount64(), c.settings.lockDelayMs);
        } catch (const std::exception& e) {
            // The game data went away under the batch, as it does when the
            // map changes.  The batch stops; the pets that changed stay so.
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                StringView(std::string("KiboRelease: lock batch stopped: ") + e.what()));
            c.lockBatch.Stop(runtime, -4);
        }
        if (c.lockBatch.Finished()) FinishLock(c, runtime);
        else SayLockProgress(c);
    } catch (const std::exception& e) {
        SayRelease(c, "failed", c.text.Text("release.status.unexpected", "unexpected failure"));
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
            StringView(std::string("KiboRelease: lock batch failed: ") + e.what()));
    } catch (...) {
        SayRelease(c, "failed", c.text.Text("release.status.unexpected", "unexpected failure"));
    }
    return Success();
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
    if (key == "release.reason.gift")
        return text.Text("release.reason.gift", "given by a hero or the story");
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
    if (key == "release.reason.uncertain")
        return text.Text("release.reason.uncertain", "something about it could not be read");
    if (key == "release.reason.egg_exclusive")
        return text.Text("release.reason.egg_exclusive", "egg-exclusive pet");
    if (key == "release.reason.fastest")
        return text.Text("release.reason.fastest", "the fastest mount of its species");
    if (key == "release.reason.one_gold")
        return text.Text("release.reason.one_gold", "one gold word");
    if (key == "release.reason.one_s")
        return text.Text("release.reason.one_s", "an aptitude of S or better");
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
    if (key == "release.reason.labor_score" && arguments.size() >= 2) {
        const std::array<std::string_view, 2> values{arguments[0], arguments[1]};
        return text.Format("release.reason.labor_score", "{0} work score {1}", values);
    }
    if (key == "release.reason.talent" && arguments.size() >= 1) {
        const std::array<std::string_view, 1> values{arguments[0]};
        return text.Format("release.reason.talent", "a talent of the third level: {0}", values);
    }
    if (key == "release.reason.talent_function" && arguments.size() >= 1) {
        const std::array<std::string_view, 1> values{arguments[0]};
        return text.Format("release.reason.talent_function", "a talent of its own: {0} Lv.3", values);
    }
    if (key == "release.reason.mount_speed" && arguments.size() >= 1) {
        const std::array<std::string_view, 1> values{arguments[0]};
        return text.Format("release.reason.mount_speed", "a fast mount (speed {0})", values);
    }
    if (key == "release.reason.custom" && arguments.size() >= 1) {
        const std::array<std::string_view, 1> values{arguments[0]};
        return text.Format("release.reason.custom", "custom rule: {0}", values);
    }
    if (key == "release.reason.safety_only")
        return text.Text("release.reason.safety_only", "safety mode");
    return key;
}

// The name of the colour of a starlit pet.  The game gives the colours no
// names, so they are the names of the plugin.
std::string StarColorName(const sdk::Localizer& text, int id) {
    switch (id) {
        case 1001: return text.Text("star.color.1001", "Flame orange gold");
        case 1002: return text.Text("star.color.1002", "Crimson flame");
        case 1003: return text.Text("star.color.1003", "Amber gold");
        case 1004: return text.Text("star.color.1004", "Emerald green");
        case 1005: return text.Text("star.color.1005", "Spring green");
        case 1006: return text.Text("star.color.1006", "Aqua blue");
        case 1007: return text.Text("star.color.1007", "Sky blue");
        case 1008: return text.Text("star.color.1008", "Deep violet blue");
        case 1009: return text.Text("star.color.1009", "Ocean indigo");
        case 1010: return text.Text("star.color.1010", "Neon purple");
        case 1011: return text.Text("star.color.1011", "Aurora turquoise");
        case 1012: return text.Text("star.color.1012", "Scarlet flame");
        case 1013: return text.Text("star.color.1013", "Rose red");
        case 1014: return text.Text("star.color.1014", "Silver mist blue");
        case 1015: return text.Text("star.color.1015", "Sunset gold");
    }
    return "#" + std::to_string(id);
}

// Gives the strips of the colours of the starlit pets back to the host.
void ReleaseSwatches(Context& c) noexcept {
    if (!c.textures) return;
    for (auto& swatch : c.starSwatches) {
        if (swatch.id) static_cast<void>(c.textures->release(c.textures->user, swatch));
        swatch = {};
    }
}

// The text of the tier of a pet.
std::string TierText(const sdk::Localizer& text, ::cabbird::plugins::kibo_release::Tier tier) {
    switch (tier) {
        case ::cabbird::plugins::kibo_release::Tier::HardProtect:
            return text.Text("release.tier.hard_protect", "already kept");
        case ::cabbird::plugins::kibo_release::Tier::ValueProtect:
            return text.Text("release.tier.value_protect", "recommended to keep");
        case ::cabbird::plugins::kibo_release::Tier::FodderOptional:
            return text.Text("release.tier.fodder_optional", "fodder");
        case ::cabbird::plugins::kibo_release::Tier::SafeRelease:
            return text.Text("release.tier.safe_release", "safe to give away");
    }
    return text.Text("release.tier.safe_release", "safe to give away");
}

// Builds the rows of the list from the pets of the scan.
//
// The rows are built once and not on every frame, for there are hundreds of
// pets and the window is drawn many times a second.  Every pet of the
// warehouse is in the rows, and the window shows the ones that are wanted.
void BuildReleaseRows(Context& c) {
    std::vector<ReleaseRow> rows;
    std::uint32_t counts[4]{};
    const auto tierOf = [](::cabbird::plugins::kibo_release::Tier tier) {
        switch (tier) {
            case ::cabbird::plugins::kibo_release::Tier::HardProtect: return 0;
            case ::cabbird::plugins::kibo_release::Tier::ValueProtect: return 1;
            case ::cabbird::plugins::kibo_release::Tier::FodderOptional: return 2;
            case ::cabbird::plugins::kibo_release::Tier::SafeRelease: return 3;
        }
        return 3;
    };
    using ::cabbird::plugins::kibo_release::Tier;
    const auto language = CurrentNameLanguage(c);
    const auto lockedMark = c.text.Text("release.locked_mark", "locked");
    const auto locateText = c.text.Text("release.locate", "Locate");
    std::size_t kept = 0;
    for (std::size_t index = 0; index < c.releasePets.size(); ++index) {
        const auto& pet = c.releasePets[index];
        const auto& verdict = c.releaseVerdicts[index];
        // A locked pet is already hard protected.  Its worth is still kept in
        // the evaluation for the unlock warning, but its listed tier is the
        // hard-protection tier rather than "recommended to keep".
        const auto tier = tierOf(verdict.tier);
        ++counts[tier];
        ReleaseRow row;
        row.guid = pet.guid;
        row.petId = pet.petId;
        row.petTalentId = pet.petTalentId;
        row.gradeRank = pet.gradeRank;
        row.grade = pet.grade;
        row.lv = pet.lv;
        row.gameName = pet.name;
        const auto* name = c.names.PetName(language, pet.petId, pet.name);
        if (language != ::cabbird::plugins::kibo_release::NameLanguage::Game && !name) ++kept;
        row.name = name ? *name : pet.name.empty() ? "#" + std::to_string(pet.petId) : pet.name;
        row.tier = tier;
        row.hardProtected = verdict.locked || verdict.tier == Tier::HardProtect;
        row.tierText = TierText(c.text, verdict.tier);
        std::string reasons;
        for (const auto& reason : verdict.reasons) {
            if (!reasons.empty()) reasons += " / ";
            std::vector<std::string_view> arguments;
            arguments.reserve(reason.arguments.size());
            for (const auto& argument : reason.arguments) arguments.push_back(argument);
            reasons += ReasonText(c.text, reason.key, arguments);
        }
        // A starlit pet says its kind and its colour first.  The kind of the
        // game tells that it is starlit, and the colour only names it.
        row.starlit = pet.special == kSpecialStarlit || pet.special == kSpecialStarlitFlash;
        if (row.starlit) {
            if (pet.colorMatId >= kStarColorFirst &&
                pet.colorMatId < kStarColorFirst + static_cast<int>(kStarColors.size()))
                row.starColor = pet.colorMatId - kStarColorFirst + 1;
            auto star = pet.special == kSpecialStarlitFlash
                ? c.text.Text("star.kind.flash", "starlit and flashing")
                : c.text.Text("star.kind.starlit", "starlit");
            if (pet.colorMatId) {
                const auto color = StarColorName(c.text, pet.colorMatId);
                const std::array<std::string_view, 2> values{star, color};
                star = c.text.Format("star.text", "{0}: {1}", values);
            }
            reasons = reasons.empty() ? star : star + " / " + reasons;
        }
        row.reasons = reasons;
        row.gradeText = ::cabbird::plugins::kibo_release::GradeLetter(c.releaseTables, pet.gradeRank);
        row.locked = verdict.locked;
        if (row.locked) row.lockText = lockedMark;
        row.keepIfUnlocked = row.locked &&
            ::cabbird::plugins::kibo_release::WorthKeepingWithoutLock(verdict);
        // The marks of the works, the best first.
        auto labors = pet.laborInfo;
        std::stable_sort(labors.begin(), labors.end(),
            [](const auto& left, const auto& right) { return left.second > right.second; });
        for (const auto& [laborId, grade] : labors) {
            if (!row.laborText.empty()) row.laborText += " / ";
            const auto found = std::find_if(c.releaseTables.laborNames.begin(), c.releaseTables.laborNames.end(),
                [laborId = laborId](const auto& entry) { return entry.first == laborId; });
            row.laborText += found != c.releaseTables.laborNames.end() && !found->second.empty()
                ? found->second : "#" + std::to_string(laborId);
            row.laborText += " " + std::to_string(grade);
        }
        if (row.laborText.empty()) row.laborText = "-";
        row.boxName = pet.boxName;
        row.checkName = "##rel" + std::to_string(row.guid);
        row.locateLabel = locateText + "##locate" + std::to_string(row.guid);
        rows.push_back(std::move(row));
    }
    c.releaseNamesKept = kept;
    c.releaseRows = std::move(rows);
    for (int index = 0; index < 4; ++index) c.releaseTierCounts[index] = counts[index];
}

// Publishes the picture of the warehouse for the window to read.
//
// A picture is never changed once it is published, for the window may hold
// it while the game domain makes the next one.
void PublishReleaseView(Context& c) {
    auto view = std::make_shared<ReleaseView>();
    view->generation = ++c.releaseGeneration;
    view->rulesVersion = c.releaseRulesVersion;
    view->rows = c.releaseRows;
    {
        const auto byName = [](const std::pair<int, std::string>& a, const std::pair<int, std::string>& b) {
            return a.second != b.second ? a.second < b.second : a.first < b.first;
        };
        for (const auto& [id, name] : c.releaseTables.talentNames) {
            if (id <= 0) continue;
            std::string label = name.empty() ? "#" + std::to_string(id) : name;
            const auto laborId = ::cabbird::plugins::kibo_release::LaborOfTalent(id);
            for (const auto& [talentId, level] : c.releaseTables.talentLevel) {
                if (talentId == id) {
                    if (level > 0) label += " Lv" + std::to_string(level);
                    break;
                }
            }
            if (laborId > 0) {
                for (const auto& [labor, laborName] : c.releaseTables.laborNames) {
                    if (labor == laborId && !laborName.empty()) {
                        label += " · " + laborName;
                        break;
                    }
                }
            }
            view->pickerTalents.emplace_back(id, std::move(label));
        }
        std::sort(view->pickerTalents.begin(), view->pickerTalents.end(), byName);
        auto genes = c.releaseTables.geneRarity;
        genes.erase(std::remove_if(genes.begin(), genes.end(),
            [](const auto& gene) { return gene.first <= 0; }), genes.end());
        std::sort(genes.begin(), genes.end(), [](const auto& a, const auto& b) {
            return a.second != b.second ? a.second > b.second : a.first < b.first;
        });
        for (const auto& [id, rarity] : genes) {
            std::string label = "#" + std::to_string(id);
            for (const auto& [geneId, name] : c.releaseTables.geneNames) {
                if (geneId == id && !name.empty() && name != std::to_string(id)) {
                    label = name;
                    break;
                }
            }
            if (rarity > 0) {
                label += " ";
                for (int star = 0; star < std::min(rarity, 5); ++star) label += "★";
            }
            view->pickerGenes.emplace_back(id, std::move(label));
        }
    }
    for (int index = 0; index < 4; ++index) view->tierCounts[index] = c.releaseTierCounts[index];
    view->stage = c.releaseStage;
    view->status = c.releaseStatus;
    // The words of the buttons of the filter are made here, once for the
    // picture, and not in the window every frame.
    {
        const auto& counts = view->tierCounts;
        const std::string all = std::to_string(counts[0] + counts[1] + counts[2] + counts[3]);
        const std::string hard = std::to_string(counts[0]);
        const std::string value = std::to_string(counts[1]);
        const std::string fodder = std::to_string(counts[2]);
        const std::string safe = std::to_string(counts[3]);
        const std::array<std::string_view, 1> allArgs{all};
        const std::array<std::string_view, 1> hardArgs{hard};
        const std::array<std::string_view, 1> valueArgs{value};
        const std::array<std::string_view, 1> fodderArgs{fodder};
        const std::array<std::string_view, 1> safeArgs{safe};
        view->filterLabels[0] = c.text.Format("release.filter.all", "All {0}", allArgs);
        view->filterLabels[1] = c.text.Format("release.filter.hard_protect", "already kept {0}", hardArgs);
        view->filterLabels[2] = c.text.Format("release.filter.value_protect", "recommended to keep {0}", valueArgs);
        view->filterLabels[3] = c.text.Format("release.filter.fodder_optional", "fodder {0}", fodderArgs);
        view->filterLabels[4] = c.text.Format("release.filter.safe_release", "safe to give away {0}", safeArgs);
        const std::string starlit = std::to_string(std::count_if(view->rows.begin(), view->rows.end(),
            [](const ReleaseRow& row) { return row.starlit; }));
        const std::array<std::string_view, 1> starArgs{starlit};
        view->filterLabels[5] = c.text.Format("release.filter.starlit", "starlit {0}", starArgs);
        // Every upper filter keeps its own lock-state counts, so the lower
        // row of buttons describes exactly the upper list that was selected.
        for (const auto& row : view->rows) {
            const auto add = [&](int upper) {
                ++view->lockCounts[static_cast<std::size_t>(upper + 1)][row.locked ? 0 : 1];
            };
            add(-1);
            add(row.tier);
            if (row.starlit) add(4);
        }
        for (int upper = -1; upper <= 4; ++upper) {
            const auto slot = static_cast<std::size_t>(upper + 1);
            const std::string locked = std::to_string(view->lockCounts[slot][0]);
            const std::string open = std::to_string(view->lockCounts[slot][1]);
            const std::array<std::string_view, 1> lockedArgs{locked};
            const std::array<std::string_view, 1> openArgs{open};
            view->lockFilterLabels[slot][0] =
                c.text.Text("release.filter.lock_any", "any lock state");
            view->lockFilterLabels[slot][1] =
                c.text.Format("release.filter.locked", "locked {0}", lockedArgs);
            view->lockFilterLabels[slot][2] =
                c.text.Format("release.filter.unlocked", "not locked {0}", openArgs);
        }
    }
    c.releaseView.store(std::move(view), std::memory_order_release);
}

void LogLocate(Context& c, CabbirdCoreLogLevelV1 level, const std::string& detail) {
    if (c.core && c.core->log)
        c.core->log(c.core->user, level, StringView(detail));
}

// The box is zero-based in the game store, while the page uses one-based
// positions.  A negative answer means that the pet is not in any box.
int LocatePetBox(NativeRuntime& runtime, std::uint64_t guid) {
    auto* manager = runtime.Invoke(runtime.Method("Lens.Gameplay.UI.StoreManager",
        "get_Instance", "Lens.Gameplay.UI.StoreManager", {}, true), nullptr, {});
    native::Require(manager != nullptr, "game store manager unavailable");
    auto* dictionary = runtime.Read<native::Object*>(manager,
        runtime.Field(runtime.Api().v1.il2cpp_object_get_class(manager), "m_typeDict", "@ref"));
    native::Require(dictionary != nullptr, "game store table unavailable");
    auto* type = runtime.SystemType("Lens.Gameplay.UI.PetStore");
    auto* dictionaryClass = runtime.Api().v1.il2cpp_object_get_class(dictionary);
    auto* hasStore = runtime.Invoke(runtime.Method(dictionaryClass, "ContainsKey",
        "System.Boolean", {"System.Type"}), dictionary, {type});
    native::Require(runtime.Value<bool>(hasStore), "pet store unavailable");
    auto* store = runtime.Invoke(runtime.Method(dictionaryClass, "get_Item",
        "Lens.Gameplay.UI.BaseStore", {"System.Type"}), dictionary, {type});
    native::Require(store != nullptr, "pet store unavailable");
    auto* value = runtime.Invoke(runtime.Method(runtime.Api().v1.il2cpp_object_get_class(store),
        "GetPetBoxIdx", "System.UInt32", {"System.UInt64"}), store, {&guid});
    return static_cast<int>(runtime.Value<std::uint32_t>(value));
}

void OpenPetBox(NativeRuntime& runtime, xlua::Values& values) {
    auto* options = runtime.New("Azur.Gameplay.UI.LuaUIOptions");
    runtime.Invoke(runtime.Method("Azur.Gameplay.UI.LuaUIOptions", "SetTable",
        "Azur.Gameplay.UI.LuaUIOptions", {"XLua.LuaTable"}), options, {values.NewTable()});
    bool immediate{};
    runtime.Invoke(runtime.Method("Azur.Gameplay.UI.UIManager", "Open", "System.Void",
        {"System.String", "Azur.Gameplay.UI.UIOptions", "System.Action<System.Boolean>", "System.Boolean"}, true),
        nullptr, {runtime.String("pagePetBox"), options, nullptr, &immediate});
}

CabbirdStatusV1 CABBIRD_CALL LocateStep(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(raw);
    const auto fail = [&c](const std::string& reason) {
        LogLocate(c, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
            "KiboRelease: could not locate pet " + std::to_string(c.locateGuid) + ": " + reason);
        c.locatePhase = LocatePhase::none;
    };
    try {
        NativeRuntime runtime(*api, &c.runtimeMetadata);
        xlua::Values values(runtime);
        auto* gameUi = values.GetGlobal("L_UI");
        if (!gameUi) throw std::runtime_error("game UI unavailable");
        if (c.locatePhase == LocatePhase::opening) {
            const auto box = LocatePetBox(runtime, c.locateGuid);
            if (box < 0) {
                fail("the pet is not in a box");
                return Success();
            }
            c.locateBox = box + 1;
            OpenPetBox(runtime, values);
            c.locatePhase = LocatePhase::waitingOpen;
        }
        auto pageResult = values.CallMethod(gameUi, "getPage", {values.String("pagePetBox")});
        auto* page = pageResult.empty() ? nullptr : pageResult[0];
        if (!page) {
            if (GetTickCount64() >= c.locateDeadline) fail("the pet house did not open");
            return Success();
        }
        if (c.locatePhase == LocatePhase::waitingOpen) {
            auto boxResult = values.CallMethod(page, "getCurrentPetBox", {});
            if (boxResult.empty() || !boxResult[0]) {
                if (GetTickCount64() >= c.locateDeadline) fail("the pet house is not ready");
                return Success();
            }
            auto* filtered = values.Get(page, "isInFilter");
            if (filtered && values.Boolean(filtered)) {
                values.CallMethod(page, "clearFilter", {});
                c.locatePhase = LocatePhase::waitingFilter;
            } else {
                values.CallMethod(page, "jumpToPetBoxIndex",
                    {values.Box<std::int32_t>(c.locateBox), values.Box<bool>(false)});
                c.locatePhase = LocatePhase::waitingCell;
            }
        }
        if (c.locatePhase == LocatePhase::waitingFilter) {
            auto* filtered = values.Get(page, "isInFilter");
            if (filtered && values.Boolean(filtered)) {
                if (GetTickCount64() >= c.locateDeadline) fail("the pet list filter did not clear");
                return Success();
            }
            values.CallMethod(page, "jumpToPetBoxIndex",
                {values.Box<std::int32_t>(c.locateBox), values.Box<bool>(false)});
            c.locatePhase = LocatePhase::waitingCell;
        }
        if (c.locatePhase == LocatePhase::waitingCell) {
            auto boxResult = values.CallMethod(page, "getCurrentPetBox", {});
            auto* box = boxResult.empty() ? nullptr : boxResult[0];
            auto* cell = box
                ? [&]() -> xlua::Object* {
                    auto result = values.CallMethod(box, "getPetCellByGuid",
                        {values.Box<std::uint64_t>(c.locateGuid)});
                    return result.empty() ? nullptr : result[0];
                }()
                : nullptr;
            if (cell) {
                // The page prefers a pending target over the supplied id.
                values.Set(page, "targetSelectPetId", nullptr);
                values.CallMethod(page, "selectPetById", {values.Box<std::uint64_t>(c.locateGuid)});
                auto currentResult = values.CallMethod(page, "getCurrentPetBox", {});
                auto* current = currentResult.empty() ? nullptr : currentResult[0];
                auto* selected = current ? values.Get(current, "_lastSelectGuid") : nullptr;
                // Integer() reads the guid as an unsigned 64-bit value, the
                // same type as the identity the rows carry.
                if (selected && values.Integer(selected) == c.locateGuid) {
                    LogLocate(c, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
                        "KiboRelease: located pet " + std::to_string(c.locateGuid) +
                        " in box " + std::to_string(c.locateBox));
                    c.locatePhase = LocatePhase::none;
                    return Success();
                }
            }
            if (GetTickCount64() >= c.locateDeadline) fail("the pet was not found in its box");
        }
    } catch (const std::exception& error) {
        fail(error.what());
    } catch (...) {
        fail("unknown error");
    }
    return Success();
}

// Says what the release assistant is doing now, and shows it to the window.
void SayRelease(Context& c, const char* stage, std::string status) {
    c.releaseStage = stage;
    c.releaseStatus = std::move(status);
    PublishReleaseView(c);
}

// The explanation is shown under the control only while the pointer is over
// that control.
void DrawHelp(Context& c, const CabbirdUiServiceV1* ui, HelpSlot slot) noexcept {
    if (!ui->item_hover_fraction || !ui->text_wrapped) return;
    const auto& help = c.helps[static_cast<std::size_t>(slot)];
    float fraction = 0.0f;
    if (ui->item_hover_fraction(ui->user, &fraction))
        ui->text_wrapped(ui->user, StringView(help.text));
}

void FillRuleDrafts(Context& c) {
    c.customRuleDrafts.clear();
    for (const auto& rule : c.releaseRules.customRules) {
        if (c.customRuleDrafts.size() >= 32) break;
        c.customRuleDrafts.emplace_back();
        auto& draft = c.customRuleDrafts.back();
        draft.enabled = rule.enabled ? 1 : 0;
        draft.genesAll = rule.genesAll ? 1 : 0;
        draft.minAptitude = static_cast<std::uint32_t>(std::clamp(rule.minAptitudeRank, 0, 9));
        draft.minLabor = static_cast<std::uint32_t>(std::clamp(rule.minLaborScore, 0, 999));
        std::snprintf(draft.label, sizeof(draft.label), "%s", rule.label.c_str());
        draft.speciesIds = rule.speciesIds;
        draft.talentIds = rule.talentIds;
        draft.geneIds = rule.geneIds;
    }
}

void ApplyRuleDrafts(Context& c) {
    std::vector<cabbird::plugins::kibo_release::CustomRule> rules;
    c.customRuleNotice.clear();
    int emptyKept = 0;
    const auto keepIds = [](std::vector<int> ids, int highest) {
        ids.erase(std::remove_if(ids.begin(), ids.end(),
            [highest](int id) { return id < 1 || id > highest; }), ids.end());
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        return ids;
    };
    for (std::size_t index = 0; index < c.customRuleDrafts.size(); ++index) {
        const auto& draft = c.customRuleDrafts[index];
        cabbird::plugins::kibo_release::CustomRule rule;
        rule.enabled = draft.enabled != 0;
        rule.genesAll = draft.genesAll != 0;
        // Species ids are the same pet ids the scan reads, six digits today.
        rule.speciesIds = keepIds(draft.speciesIds, 0x7fffffff);
        rule.talentIds = keepIds(draft.talentIds, 999999999);
        rule.geneIds = keepIds(draft.geneIds, 999999999);
        rule.minAptitudeRank = std::clamp(static_cast<int>(draft.minAptitude), 0, 9);
        rule.minLaborScore = std::clamp(static_cast<int>(draft.minLabor), 0, 999);
        if (rule.speciesIds.empty() && rule.talentIds.empty() && rule.geneIds.empty() &&
            rule.minAptitudeRank == 0 && rule.minLaborScore == 0) ++emptyKept;
        rule.label = draft.label;
        while (!rule.label.empty() && (rule.label.back() == ' ' || rule.label.back() == '\t')) rule.label.pop_back();
        std::size_t first = 0;
        while (first < rule.label.size() && (rule.label[first] == ' ' || rule.label[first] == '\t')) ++first;
        if (first) rule.label.erase(0, first);
        if (rule.label.size() > 60) {
            std::size_t length = 60;
            while (length > 0 && (static_cast<unsigned char>(rule.label[length]) & 0xC0) == 0x80) --length;
            rule.label.resize(length);
        }
        if (rule.label.empty()) {
            rule.label = c.text.Text("release.custom.default_label", "Custom rule");
            rule.label += " " + std::to_string(index + 1);
        }
        rules.push_back(std::move(rule));
    }
    c.releaseRules.customRules = std::move(rules);
    if (emptyKept > 0) {
        const std::string count = std::to_string(emptyKept);
        const std::array<std::string_view, 1> values{count};
        c.customRuleNotice = c.text.Format("release.rule.empty_kept_notice",
            "{0} rule(s) have no condition set: they match nothing yet. Add a condition to use them", values);
    }
}

std::string RuleChoiceText(Context& c, const std::vector<int>& ids) {
    if (ids.empty()) return c.labelRuleAny;
    const std::string count = std::to_string(ids.size());
    const std::array<std::string_view, 1> values{count};
    return c.text.Format("release.rule.selected", "Selected: {0}", values);
}

void FillRulePicker(Context& c, const ReleaseView& view) {
    c.rulePickerItems.clear();
    const auto byName = [](const std::pair<int, std::string>& a, const std::pair<int, std::string>& b) {
        return a.second != b.second ? a.second < b.second : a.first < b.first;
    };
    if (c.rulePickerKind == 1) {
        std::unordered_set<int> seen;
        for (const auto& row : view.rows) {
            if (row.petId <= 0 || !seen.insert(row.petId).second) continue;
            std::string name = row.name.empty() ? "#" + std::to_string(row.petId) : row.name;
            c.rulePickerItems.emplace_back(row.petId, std::move(name));
        }
        std::sort(c.rulePickerItems.begin(), c.rulePickerItems.end(), byName);
    } else if (c.rulePickerKind == 2) {
        c.rulePickerItems = view.pickerTalents;
    } else if (c.rulePickerKind == 3) {
        c.rulePickerItems = view.pickerGenes;
    }
}

// The panel of the release assistant.
//
// The pets of the warehouse are shown with the tier the rules gave them and
// the reasons of it, and the ones that are chosen are given away when the
// player says so.
//
// The window is a thread of its own.  It reads the picture the game domain
// published and it tells the game domain what it wants, and it touches
// nothing else.
void DrawRelease(Context& c, const CabbirdUiServiceV1* ui) {
    const auto view = c.releaseView.load(std::memory_order_acquire);
    if (!view) return;
    const auto stage = view->stage;

    // The rows that are shown: the tier that is wanted and the name that is
    // searched for.  They are found again when the picture changes or when
    // the player asks for another list.
    const auto findVisible = [&c, &view]() {
        c.releaseVisible.clear();
        // The search is a buffer of its own, and it ends with a zero, for
        // the window must not make a string of it every frame.
        const std::string_view search(c.releaseSearch);
        for (std::size_t index = 0; index < view->rows.size(); ++index) {
            const auto& row = view->rows[index];
            if (c.releaseTierFilter == 4) {
                if (!row.starlit) continue;
            } else if (c.releaseTierFilter >= 0 && row.tier != c.releaseTierFilter) {
                continue;
            }
            if (c.releaseLockFilter == 1 && !row.locked) continue;
            if (c.releaseLockFilter == 2 && row.locked) continue;
            if (!search.empty() && row.name.find(search) == std::string::npos &&
                row.gameName.find(search) == std::string::npos &&
                row.boxName.find(search) == std::string::npos) continue;
            c.releaseVisible.push_back(index);
        }
        c.releaseVisibleGeneration = view->generation;
        c.releaseVisibleDirty = false;
    };
    if (c.releaseVisibleDirty || c.releaseVisibleGeneration != view->generation) {
        // The choice of the player is of the pets that are there.
        std::unordered_set<std::uint64_t> present;
        for (const auto& row : view->rows) present.insert(row.guid);
        for (auto it = c.releaseChosen.begin(); it != c.releaseChosen.end();) {
            if (present.count(*it) == 0) it = c.releaseChosen.erase(it);
            else ++it;
        }
        // The names of the pets that were to be given away are of a list
        // that is not there any more.
        c.releaseArmed = false;
        c.unlockArmed = false;
        c.releaseChosenGuids.clear();
        c.releaseChosenNames.clear();
        c.releaseChosenNamesText.clear();
        findVisible();
    }

    if (ui->button_enabled && ui->button_enabled(ui->user,
            StringView(c.labelScanPets),
            0.0f, 0.0f, stage != "scanning" && stage != "sending" && stage != "locking")) {
        c.releaseScanRequested.store(true, std::memory_order_release);
    }
    if (!view->status.empty()) ui->text(ui->user, StringView(view->status));
    if (stage == "locking") {
        if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
        if (ui->button(ui->user, StringView(c.labelLockStop), 0.0f, 0.0f))
            c.lockStopRequested.store(true, std::memory_order_release);
    }
    if (ui->begin_popup_modal && ui->end_popup && ui->open_popup && ui->input_text &&
        (ui->button_selected || ui->button)) {
        const bool openRules = ui->button_selected
            ? ui->button_selected(ui->user, StringView(c.labelCustomRules), 240.0f, 38.0f, 1, 1) != 0
            : ui->button(ui->user, StringView(c.labelCustomRules), 0.0f, 0.0f) != 0;
        if (openRules) {
            FillRuleDrafts(c);
            c.rulePickerKind = 0;
            c.rulePickerRule = -1;
            c.customRulesOpen = true;
            c.customRuleNotice.clear();
            ui->open_popup(ui->user, StringView(c.labelCustomRulesTitle));
        }
        DrawHelp(c, ui, HelpSlot::customRules);
    }

    // The language of the names of the pets.
    if (ui->button_selected) {
        ui->text(ui->user, StringView(c.labelNameLanguage));
        for (int value = 0; value < static_cast<int>(c.nameLanguageLabels.size()); ++value) {
            if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
            if (ui->button_selected(ui->user, StringView(c.nameLanguageLabels[static_cast<std::size_t>(value)]),
                    0.0f, 0.0f, c.uiNameLanguage == value, 1) && c.uiNameLanguage != value) {
                c.uiNameLanguage = value;
                PublishAsk(c);
            }
        }
    }

    // The rules the player may change.
    //
    // The rules are told to the game domain, for the pets of the warehouse
    // are worked out there, and the game domain publishes the rows again.
    const auto rulesChanged = [&c]() {
        c.releaseArmed = false;
        c.unlockArmed = false;
        c.releaseChosen.clear();
        c.releaseChosenGuids.clear();
        c.releaseChosenNames.clear();
        c.releaseChosenNamesText.clear();
        c.releaseValueWarning.clear();
        c.releasePreview.open = false;
        ++c.releaseRulesWindowVersion;
        PublishAsk(c);
    };
    if (ui->input_uint32 && ui->checkbox) {
        auto minGrade = c.releaseRules.protectMinGrade ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.labelProtectMinGrade), &minGrade)) {
            c.releaseRules.protectMinGrade = minGrade != 0;
            rulesChanged();
        }
        DrawHelp(c, ui, HelpSlot::minGrade);
        // The grade is shown by its letter, as the game shows it.
        if (c.releaseRules.protectMinGrade && ui->button_selected) {
            ui->text(ui->user, StringView(c.labelMinGrade));
            for (int rank = 1; rank <= static_cast<int>(c.gradeLabels.size()); ++rank) {
                if (ui->same_line) ui->same_line(ui->user, 0.0f, 4.0f);
                if (ui->button_selected(ui->user, StringView(c.gradeLabels[static_cast<std::size_t>(rank - 1)]),
                        0.0f, 0.0f, c.releaseRules.minGradeRank == rank, 1) &&
                    c.releaseRules.minGradeRank != rank) {
                    c.releaseRules.minGradeRank = rank;
                    rulesChanged();
                }
            }
        }
        auto laborTop = c.releaseRules.protectLaborTop ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.labelLaborTop), &laborTop)) {
            c.releaseRules.protectLaborTop = laborTop != 0;
            rulesChanged();
        }
        DrawHelp(c, ui, HelpSlot::laborTop);
        if (c.releaseRules.protectLaborTop) {
            auto labor = static_cast<std::uint32_t>(c.releaseRules.laborTopN);
            if (ui->input_uint32(ui->user, StringView("##release-labor-top-value"), &labor, 1, 1)) {
                if (labor >= 1 && labor <= 50) {
                    c.releaseRules.laborTopN = static_cast<int>(labor);
                    rulesChanged();
                }
            }
        }
        auto laborScore = c.releaseRules.protectLaborScore ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.labelProtectLaborScore), &laborScore)) {
            c.releaseRules.protectLaborScore = laborScore != 0;
            rulesChanged();
        }
        DrawHelp(c, ui, HelpSlot::laborScore);
        if (c.releaseRules.protectLaborScore) {
            auto laborThreshold = static_cast<std::uint32_t>(c.releaseRules.minLaborScore);
            if (ui->input_uint32(ui->user, StringView("##release-labor-score-value"), &laborThreshold, 1, 1)) {
                if (laborThreshold >= 1 && laborThreshold <= 999) {
                    c.releaseRules.minLaborScore = static_cast<int>(laborThreshold);
                    rulesChanged();
                }
            }
        }
        auto goldGenes = c.releaseRules.protectGoldGenes ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.labelProtectGoldGenes), &goldGenes)) {
            c.releaseRules.protectGoldGenes = goldGenes != 0;
            rulesChanged();
        }
        DrawHelp(c, ui, HelpSlot::goldGenes);
        if (c.releaseRules.protectGoldGenes) {
            auto goldCount = static_cast<std::uint32_t>(c.releaseRules.minNonInnateGoldGenes);
            if (ui->input_uint32(ui->user, StringView("##release-gold-genes-value"), &goldCount, 1, 1)) {
                if (goldCount >= 1 && goldCount <= 50) {
                    c.releaseRules.minNonInnateGoldGenes = static_cast<int>(goldCount);
                    rulesChanged();
                }
            }
        }
        auto mountSpeed = c.releaseRules.protectMountSpeed ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.labelMountSpeed), &mountSpeed)) {
            c.releaseRules.protectMountSpeed = mountSpeed != 0;
            rulesChanged();
        }
        DrawHelp(c, ui, HelpSlot::mountSpeed);
        if (c.releaseRules.protectMountSpeed) {
            auto speed = static_cast<std::uint32_t>(c.releaseRules.minMountSpeed);
            if (ui->input_uint32(ui->user, StringView("##release-mount-speed-value"), &speed, 1, 100)) {
                if (speed >= 1 && speed <= 20000) {
                    c.releaseRules.minMountSpeed = static_cast<int>(speed);
                    rulesChanged();
                }
            }
        }
        auto starters = c.releaseRules.protectStarters ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.labelProtectStarters), &starters)) {
            c.releaseRules.protectStarters = starters != 0;
            rulesChanged();
        }
        DrawHelp(c, ui, HelpSlot::starters);
        auto eggExclusive = c.releaseRules.protectEggExclusive ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.labelProtectEggExclusive), &eggExclusive)) {
            c.releaseRules.protectEggExclusive = eggExclusive != 0;
            rulesChanged();
        }
        DrawHelp(c, ui, HelpSlot::eggExclusive);
        auto one = c.releaseRules.keepOnePerSpecies ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.labelKeepOne), &one)) {
            c.releaseRules.keepOnePerSpecies = one != 0;
            rulesChanged();
        }
        DrawHelp(c, ui, HelpSlot::keepOne);
        auto fastest = c.releaseRules.protectFastestPerMount ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.labelKeepFastest), &fastest)) {
            c.releaseRules.protectFastestPerMount = fastest != 0;
            rulesChanged();
        }
        DrawHelp(c, ui, HelpSlot::keepFastest);
        auto sOrAbove = c.releaseRules.protectSOrAbove ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.labelProtectSOrAbove), &sOrAbove)) {
            c.releaseRules.protectSOrAbove = sOrAbove != 0;
            rulesChanged();
        }
        DrawHelp(c, ui, HelpSlot::sOrAbove);
        auto matched = c.releaseRules.protectMatchedLv3Talent ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.labelProtectMatchedTalent), &matched)) {
            c.releaseRules.protectMatchedLv3Talent = matched != 0;
            rulesChanged();
        }
        DrawHelp(c, ui, HelpSlot::matchedTalent);
        auto safetyOnly = c.releaseRules.safetyOnly ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.labelSafetyOnly), &safetyOnly)) {
            c.releaseRules.safetyOnly = safetyOnly != 0;
            rulesChanged();
        }
        DrawHelp(c, ui, HelpSlot::safetyOnly);
        if (c.releaseRules.safetyOnly) {
            ui->text(ui->user, StringView(c.labelSafetyOnlyActive));
        }
    }

    if (!c.releaseRules.safetyOnly) {
        // Only the pets that may be given away are counted, for a pet of
        // the hard tier is not given away and the number of the button must
        // not be one that is bigger than what the button does.
        std::size_t marked = 0;
        std::size_t blocked = 0;
        for (const auto index : c.releaseVisible) {
            const auto& row = view->rows[index];
            if (c.releaseChosen.count(row.guid) == 0) continue;
            if (row.hardProtected) ++blocked;
            else ++marked;
        }
        // A list filtered by the lock is one to lock or unlock, and its
        // choice is never given away from there.
        const auto canRelease = marked != 0 && stage == "ready" && c.releaseLockFilter == 0 &&
            view->rulesVersion == c.releaseRulesWindowVersion;
        if (c.releaseLabelCount != marked) {
            c.releaseLabelCount = marked;
            const auto count = std::to_string(marked);
            const std::array<std::string_view, 1> arguments{count};
            c.releaseLabel = c.text.Format("action.release_selected", "Release ({0})", arguments);
        }
        // The word of the note about the pets that are left out is made once
        // and is kept, for the same reason.
        if (c.releaseBlockedCount != blocked) {
            c.releaseBlockedCount = blocked;
            if (blocked == 0) {
                c.releaseBlockedLabel.clear();
            } else {
                const auto count = std::to_string(blocked);
                const std::array<std::string_view, 1> arguments{count};
                c.releaseBlockedLabel = c.text.Format("release.warning.protected",
                    "{0} pets that are already kept are not given away", arguments);
            }
        }
        if (c.releaseLockFilter == 0 && !c.releaseBlockedLabel.empty()) {
            ui->text(ui->user, StringView(c.releaseBlockedLabel));
        }
        const auto& label = c.releaseLabel;
        if (ui->button && canRelease && ui->button(ui->user, StringView(label), 0.0f, 0.0f)) {
            // The press opens the preview of the release; nothing is sent
            // until the player has read it and pressed the confirm button.
            auto& preview = c.releasePreview;
            preview = {};
            preview.viewGeneration = view->generation;
            preview.rulesVersion = view->rulesVersion;
            std::unordered_set<std::uint64_t> candidates;
            std::vector<const ReleaseRow*> chosenRows;
            for (const auto index : c.releaseVisible) {
                const auto& row = view->rows[index];
                if (c.releaseChosen.count(row.guid) == 0 || row.hardProtected) continue;
                candidates.insert(row.guid);
                chosenRows.push_back(&row);
            }
            preview.chosen = static_cast<int>(candidates.size());
            // The same rule the game domain will apply to the whole warehouse:
            // a species with a pet that is not chosen keeps it, and a species
            // whose every pet is chosen keeps its most capable chosen pet.
            std::unordered_set<std::uint64_t> keptByRule;
            if (c.releaseRules.keepOnePerSpecies) {
                std::unordered_set<int> hasStaying;
                for (const auto& row : view->rows)
                    if (candidates.count(row.guid) == 0) hasStaying.insert(row.petId);
                std::unordered_map<int, const ReleaseRow*> best;
                const auto better = [](const ReleaseRow& left, const ReleaseRow& right) {
                    if (left.petTalentId != right.petTalentId) return left.petTalentId > right.petTalentId;
                    if (left.grade != right.grade) return left.grade > right.grade;
                    return left.lv > right.lv;
                };
                for (const auto* row : chosenRows) {
                    if (hasStaying.count(row->petId)) continue;
                    auto [found, inserted] = best.emplace(row->petId, row);
                    if (!inserted && better(*row, *found->second)) found->second = row;
                }
                for (const auto& [id, row] : best) keptByRule.insert(row->guid);
                if (!keptByRule.empty()) {
                    const auto count = std::to_string(keptByRule.size());
                    const std::array<std::string_view, 1> values{count};
                    preview.keptText = c.text.Format("release.preview.kept",
                        "{0} pets stay: one of every species is kept", values);
                }
            }
            std::map<int, std::pair<int, int>> speciesCounts;
            std::map<int, std::string> speciesNames;
            for (const auto& row : view->rows) {
                ++speciesCounts[row.petId].second;
                if (speciesNames.find(row.petId) == speciesNames.end()) speciesNames[row.petId] = row.name;
            }
            int valuable = 0;
            std::string valuableNames;
            std::string petsText;
            for (const auto* row : chosenRows) {
                if (keptByRule.count(row->guid)) continue;
                preview.guids.push_back(row->guid);
                preview.names.push_back(row->name);
                ++speciesCounts[row->petId].first;
                if (row->tier == 1) {
                    ++valuable;
                    if (!valuableNames.empty()) valuableNames += ", ";
                    valuableNames += row->name;
                }
                if (!petsText.empty()) petsText += "\n";
                petsText += row->name + "  [" + row->tierText + "]";
            }
            preview.count = static_cast<int>(preview.guids.size());
            preview.valuable = valuable;
            {
                const auto count = std::to_string(preview.count);
                const std::array<std::string_view, 1> values{count};
                preview.summary = c.text.Format("release.preview.summary",
                    "{0} pets will be given away", values);
            }
            if (valuable) {
                const auto count = std::to_string(valuable);
                const std::array<std::string_view, 1> values{count};
                preview.valuableText = c.text.Format("release.preview.valuable",
                    "{0} of them are recommended to keep", values);
                preview.valuableNames = std::move(valuableNames);
            }
            for (const auto& [id, counts] : speciesCounts) {
                if (counts.first == 0) continue;
                const auto released = std::to_string(counts.first);
                const auto remaining = std::to_string(counts.second - counts.first);
                const std::array<std::string_view, 3> values{speciesNames[id], released, remaining};
                if (!preview.speciesText.empty()) preview.speciesText += "\n";
                preview.speciesText += c.text.Format("release.preview.species_line",
                    "{0}: give away {1}, remain {2}", values);
            }
            preview.petsText = std::move(petsText);
            preview.open = true;
            c.releaseArmed = false;
            c.unlockArmed = false;
            if (ui->open_popup) ui->open_popup(ui->user, StringView(c.labelPreviewTitle));
        }
    }

    // The lock of the chosen pets.  A lock asks once, for it only keeps a
    // pet; an unlock asks twice, for it takes that away.
    //
    // The buttons are drawn whether they can be pressed or not, so the list
    // below does not move when the first pet is chosen.
    if (!view->rows.empty()) {
        std::size_t toLock = 0;
        std::size_t toUnlock = 0;
        std::size_t keep = 0;
        bool armedChoice = true;
        for (const auto index : c.releaseVisible) {
            const auto& row = view->rows[index];
            if (c.releaseChosen.count(row.guid) == 0) continue;
            if (!row.locked) {
                ++toLock;
                continue;
            }
            ++toUnlock;
            if (row.keepIfUnlocked) ++keep;
            if (c.unlockArmedGuids.count(row.guid) == 0) armedChoice = false;
        }
        const auto ready = stage == "ready" && view->rulesVersion == c.releaseRulesWindowVersion;
        // The second press must unlock what the player sees and not what the
        // player saw when the button was armed.
        if (c.unlockArmed && (!ready || !armedChoice || toUnlock != c.unlockArmedGuids.size()))
            c.unlockArmed = false;
        if (c.lockLabelCount != toLock) {
            c.lockLabelCount = toLock;
            const auto count = std::to_string(toLock);
            const std::array<std::string_view, 1> arguments{count};
            c.lockLabel = c.text.Format("lock.action.lock", "Lock ({0})", arguments);
        }
        if (c.unlockLabelCount != toUnlock || c.unlockLabelArmed != c.unlockArmed) {
            c.unlockLabelCount = toUnlock;
            c.unlockLabelArmed = c.unlockArmed;
            const auto count = std::to_string(toUnlock);
            const std::array<std::string_view, 1> arguments{count};
            c.unlockLabel = c.unlockArmed
                ? c.text.Format("lock.action.unlock_confirm", "Confirm the unlock ({0})", arguments)
                : c.text.Format("lock.action.unlock", "Unlock ({0})", arguments);
        }
        const auto send = [&](bool lock) {
            auto request = std::make_shared<LockRequest>();
            request->viewGeneration = view->generation;
            request->rulesVersion = view->rulesVersion;
            request->lock = lock;
            for (const auto index : c.releaseVisible) {
                const auto& row = view->rows[index];
                if (c.releaseChosen.count(row.guid) != 0 && row.locked != lock)
                    request->guids.push_back(row.guid);
            }
            c.lockRequest.store(std::move(request), std::memory_order_release);
            // The pets are done with once they are sent, and the choice is
            // not left behind for a release that the player did not mean.
            c.releaseChosen.clear();
            c.releaseArmed = false;
            c.unlockArmed = false;
        };
        const auto button = [&](const std::string& label, bool enabled) {
            if (ui->button_enabled) return ui->button_enabled(ui->user, StringView(label), 0.0f, 0.0f, enabled) != 0;
            return enabled && ui->button(ui->user, StringView(label), 0.0f, 0.0f) != 0;
        };
        if (button(c.lockLabel, ready && toLock != 0)) send(true);
        if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
        if (button(c.unlockLabel, ready && toUnlock != 0)) {
            if (c.unlockArmed) {
                send(false);
            } else {
                // The pets are named once, on the press, and are kept.
                c.unlockArmed = true;
                c.releaseArmed = false;
                c.unlockArmedGuids.clear();
                c.unlockNamesText.clear();
                for (const auto index : c.releaseVisible) {
                    const auto& row = view->rows[index];
                    if (c.releaseChosen.count(row.guid) == 0 || !row.locked) continue;
                    c.unlockArmedGuids.insert(row.guid);
                    if (!c.unlockNamesText.empty()) c.unlockNamesText += ", ";
                    c.unlockNamesText += row.name;
                }
            }
        }
        if (ui->input_uint32) {
            // The pause is read by the batch on every step, so it may be
            // changed while the batch runs.
            auto delay = c.uiLockDelayMs;
            if (ui->input_uint32(ui->user, StringView(c.labelLockDelay), &delay, 100, 1000)) {
                if (delay >= 300 && delay <= 10000) {
                    c.uiLockDelayMs = delay;
                    PublishAsk(c);
                }
            }
        }
        if (c.unlockArmed) {
            ui->text(ui->user, StringView(c.labelUnlockWarning));
            if (c.unlockKeepCount != keep) {
                c.unlockKeepCount = keep;
                c.unlockKeepLabel.clear();
                if (keep != 0) {
                    const auto count = std::to_string(keep);
                    const std::array<std::string_view, 1> arguments{count};
                    c.unlockKeepLabel = c.text.Format("lock.warning.keep",
                        "{0} of them are worth keeping without the lock", arguments);
                }
            }
            if (!c.unlockKeepLabel.empty()) ui->text(ui->user, StringView(c.unlockKeepLabel));
            if (ui->text_wrapped) ui->text_wrapped(ui->user, StringView(c.unlockNamesText));
            else ui->text(ui->user, StringView(c.unlockNamesText));
            if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
            if (ui->button(ui->user, StringView(c.labelUnlockCancel), 0.0f, 0.0f)) c.unlockArmed = false;
        }
    }

    // The filter of the list: the tier, the lock, and the name.
    {
        int filter = c.releaseTierFilter;
        int lockFilter = c.releaseLockFilter;
        // The search is a buffer of its own, and it ends with a zero, for
        // the window must not make a string of it every frame.
        const std::string_view search(c.releaseSearch);
        bool changed = false;
        if (ui->button_selected) {
            // The buttons of the filter, one for the whole list and one for
            // every tier of it.  Every one of them says how many there are.
            // The words come from the picture, for the window must not make
            // a word of its own every frame.
            int hoveredHelp = -1;
            const auto rememberHelp = [&](HelpSlot help) {
                if (!ui->item_hover_fraction) return;
                float fraction = 0.0f;
                if (ui->item_hover_fraction(ui->user, &fraction))
                    hoveredHelp = static_cast<int>(help);
            };
            const auto press = [&](const std::string& label, int wanted, int value, HelpSlot help) {
                if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                if (ui->button_selected(ui->user, StringView(label), 0.0f, 0.0f, wanted, 1)) {
                    filter = value;
                    changed = true;
                }
                rememberHelp(help);
            };
            if (ui->button_selected(ui->user, StringView(view->filterLabels[0]), 0.0f, 0.0f, filter < 0, 1)) {
                filter = -1;
                changed = true;
            }
            rememberHelp(HelpSlot::filterAll);
            press(view->filterLabels[1], filter == 0, 0, HelpSlot::filterHardProtect);
            press(view->filterLabels[2], filter == 1, 1, HelpSlot::filterValueProtect);
            press(view->filterLabels[3], filter == 2, 2, HelpSlot::filterFodderOptional);
            press(view->filterLabels[4], filter == 3, 3, HelpSlot::filterSafeRelease);
            press(view->filterLabels[5], filter == 4, 4, HelpSlot::filterStarlit);
            if (hoveredHelp >= 0 && ui->text_wrapped)
                ui->text_wrapped(ui->user, StringView(c.helps[static_cast<std::size_t>(hoveredHelp)].text));
            // The lock, on a line of its own.
            for (int value = 0; value < 3; ++value) {
                if (value != 0 && ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                if (ui->button_selected(ui->user,
                        StringView(view->lockFilterLabels[static_cast<std::size_t>(filter + 1)][value]),
                        0.0f, 0.0f,
                        lockFilter == value, 1)) {
                    lockFilter = value;
                    changed = true;
                }
            }
        }
        // The button that chooses every pet of the list that is shown, and
        // the one that takes the choice away again.
        //
        // The all-tiers view offers only safe pets for bulk selection. Other
        // tiers require an explicit filter or individual choices.  A list
        // filtered by the lock is one to lock or unlock, and every pet of it
        // is offered: the release still leaves out the hard tier.
        const auto offer = [&c](const ReleaseRow& row) {
            if (c.releaseLockFilter != 0) return true;
            return !row.hardProtected && (c.releaseTierFilter >= 0 || row.tier == 3);
        };
        if (ui->button) {
            std::size_t offered = 0;
            std::size_t picked = 0;
            for (const auto index : c.releaseVisible) {
                const auto& row = view->rows[index];
                if (!offer(row)) continue;
                ++offered;
                if (c.releaseChosen.count(row.guid) != 0) ++picked;
            }
            const auto every = offered != 0 && picked == offered;
            const auto kind = c.releaseLockFilter == 0 && c.releaseTierFilter < 0 ? 0 : 1;
            // The word of the button is made once and is kept, for the making
            // of a word is an allocation and the window must not allocate.
            if (c.selectAllCount != offered || c.selectAllEvery != every || c.selectAllKind != kind) {
                c.selectAllCount = offered;
                c.selectAllEvery = every;
                c.selectAllKind = kind;
                const auto count = std::to_string(offered);
                const std::array<std::string_view, 1> countView{count};
                c.selectAllLabel = every
                    ? c.text.Format("release.clear_all", "Clear the choice ({0})", countView)
                    : kind == 0
                        ? c.text.Format("release.select_safe", "Choose safe pets ({0})", countView)
                        : c.text.Format("release.select_all", "Choose every one ({0})", countView);
            }
            const auto& label = c.selectAllLabel;
            if (offered != 0) {
                if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                if (ui->button(ui->user, StringView(label), 0.0f, 0.0f)) {
                    for (const auto index : c.releaseVisible) {
                        const auto& row = view->rows[index];
                        if (every) {
                            c.releaseChosen.erase(row.guid);
                            continue;
                        }
                        // The button chooses every pet that is offered.
                        if (!offer(row)) continue;
                        c.releaseChosen.insert(row.guid);
                    }
                    // The choice is not the one that was armed, for it is a
                    // different one now.
                    c.releaseArmed = false;
                    c.unlockArmed = false;
                }
            }
        }
        if (ui->input_text) {
            char buffer[64]{};
            std::memcpy(buffer, c.releaseSearch, sizeof(buffer));
            if (ui->input_text(ui->user, StringView(c.labelSearch),
                    buffer, sizeof(buffer), 0)) {
                std::memcpy(c.releaseSearch, buffer, sizeof(buffer));
                changed = true;
            }
        }
        if (changed) {
            c.releaseTierFilter = filter;
            // A choice made to lock is not carried into a list to release,
            // nor the other way round.
            if (lockFilter != c.releaseLockFilter) c.releaseChosen.clear();
            c.releaseLockFilter = lockFilter;
            c.releaseVisibleDirty = true;
            // The list is another one, and so is the choice that was armed.
            c.releaseArmed = false;
            c.unlockArmed = false;
            findVisible();
        }
    }

    // The list of the pets.
    if (!c.releaseVisible.empty()) {

    // The list is in a child of its own, for it is long and it must be able
    // to be read without moving the rest of the window.  The height is a
    // number of its own, for a child that fills the rest of a window that is
    // already full is a child of nothing.
    const auto child = ui->begin_child && ui->end_child;
    if (child) ui->begin_child(ui->user, StringView("kibo-release-list"), 0.0f, 240.0f, 0);
    if (ui->begin_table && ui->table_next_row && ui->table_next_column && ui->end_table) {
        if (ui->begin_table(ui->user, StringView("kibo-release-grid"), 8,
                CABBIRD_UI_TABLE_V1_SIZING_STRETCH_PROP, 0, 0)) {
            // The heads of the columns, as the first row.
            ui->table_next_row(ui->user);
            ui->table_next_column(ui->user);
            for (const auto& label : c.columnLabels) {
                ui->table_next_column(ui->user);
                ui->text(ui->user, StringView(label));
            }
            for (const auto index : c.releaseVisible) {
                const auto& row = view->rows[index];
                ui->table_next_row(ui->user);
                ui->table_next_column(ui->user);
                auto picked = c.releaseChosen.count(row.guid) != 0 ? 1 : 0;
                // The name of the box is the identity of the pet, for the
                // window must not make a name of its own every frame.  The
                // name is made in the picture of the warehouse.
                if (ui->checkbox(ui->user, StringView(row.checkName), &picked)) {
                    if (picked) c.releaseChosen.insert(row.guid);
                    else c.releaseChosen.erase(row.guid);
                    // The choice is not the one that was armed, for it is a
                    // different one now.  The second press must give away
                    // what the player sees and not what the player saw
                    // before.
                    c.releaseArmed = false;
                    c.unlockArmed = false;
                }
                for (const auto* cell : {&row.name, &row.gradeText, &row.lockText, &row.tierText,
                                         &row.laborText}) {
                    ui->table_next_column(ui->user);
                    ui->text(ui->user, StringView(*cell));
                }
                ui->table_next_column(ui->user);
                // The strip of the colour of a starlit pet, before the
                // reasons that name it.
                const auto swatch = row.starColor
                    ? c.starSwatches[static_cast<std::size_t>(row.starColor - 1)] : CabbirdGenerationHandleV1{};
                if (swatch.id &&
                    Succeeded(c.textures->draw(c.textures->user, swatch, static_cast<float>(kSwatchWidth),
                        static_cast<float>(kSwatchHeight), 0xffffffffu)) &&
                    ui->same_line)
                    ui->same_line(ui->user, 0.0f, 4.0f);
                ui->text(ui->user, StringView(row.reasons));
                ui->table_next_column(ui->user);
                const bool locateEnabled = stage != "sending" && stage != "locking";
                const bool locateClicked = ui->button_enabled
                    ? ui->button_enabled(ui->user, StringView(row.locateLabel), 0.0f, 0.0f, locateEnabled) != 0
                    : locateEnabled && ui->button &&
                        ui->button(ui->user, StringView(row.locateLabel), 0.0f, 0.0f) != 0;
                if (locateClicked)
                    c.releaseLocateRequest.store(row.guid, std::memory_order_release);
            }
            ui->end_table(ui->user);
        }
    }
    if (child) ui->end_child(ui->user);
    }

    // The preview of a release: the player reads what will be given away
    // before the button to release may be pressed.
    if (c.releasePreview.open && ui->begin_popup_modal && ui->end_popup) {
        auto& preview = c.releasePreview;
        int open = 1;
        if (ui->begin_popup_modal(ui->user, StringView(c.labelPreviewTitle), &open, 0)) {
            const bool stale = view->generation != preview.viewGeneration ||
                view->rulesVersion != preview.rulesVersion ||
                c.releaseRulesWindowVersion != preview.rulesVersion || stage != "ready";
            if (stale) {
                if (ui->text_wrapped) ui->text_wrapped(ui->user, StringView(c.labelPreviewStale));
                else ui->text(ui->user, StringView(c.labelPreviewStale));
                if (ui->button && ui->button(ui->user, StringView(c.labelPreviewClose), 0.0f, 0.0f)) {
                    preview.open = false;
                }
            } else {
                ui->text(ui->user, StringView(preview.summary));
                if (!preview.keptText.empty()) ui->text(ui->user, StringView(preview.keptText));
                if (preview.count == 0) ui->text(ui->user, StringView(c.labelPreviewEmpty));
                if (!preview.valuableText.empty()) {
                    ui->text(ui->user, StringView(preview.valuableText));
                    if (ui->text_wrapped) ui->text_wrapped(ui->user, StringView(preview.valuableNames));
                    else ui->text(ui->user, StringView(preview.valuableNames));
                }
                if (!preview.speciesText.empty()) {
                    if (ui->separator) ui->separator(ui->user);
                    ui->text(ui->user, StringView(c.labelPreviewSpeciesHeader));
                    if (ui->text_wrapped) ui->text_wrapped(ui->user, StringView(preview.speciesText));
                    else ui->text(ui->user, StringView(preview.speciesText));
                }
                if (!preview.petsText.empty()) {
                    if (ui->separator) ui->separator(ui->user);
                    ui->text(ui->user, StringView(c.labelPreviewPetsHeader));
                    if (ui->text_wrapped) ui->text_wrapped(ui->user, StringView(preview.petsText));
                    else ui->text(ui->user, StringView(preview.petsText));
                }
                const bool ready = preview.count > 0;
                const auto send = [&](bool dryRun) {
                    auto request = std::make_shared<ReleaseRequest>();
                    request->viewGeneration = preview.viewGeneration;
                    request->rulesVersion = preview.rulesVersion;
                    request->guids = preview.guids;
                    request->names = preview.names;
                    request->dryRun = dryRun;
                    c.releaseRequest.store(std::move(request), std::memory_order_release);
                    preview.open = false;
                };
                if (ui->button) {
                    const bool confirm = ui->button_enabled
                        ? ui->button_enabled(ui->user, StringView(c.labelPreviewConfirm), 0.0f, 0.0f, ready ? 1 : 0) != 0
                        : ready && ui->button(ui->user, StringView(c.labelPreviewConfirm), 0.0f, 0.0f) != 0;
                    if (confirm) send(false);
                    if (ui->button_enabled && ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                    const bool dry = ui->button_enabled
                        ? ui->button_enabled(ui->user, StringView(c.labelPreviewDryRun), 0.0f, 0.0f, preview.count > 0 ? 1 : 0) != 0
                        : preview.count > 0 && ui->button(ui->user, StringView(c.labelPreviewDryRun), 0.0f, 0.0f) != 0;
                    if (dry) send(true);
                    if (ui->button_enabled && ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                    if (ui->button(ui->user, StringView(c.labelPreviewClose), 0.0f, 0.0f)) {
                        preview.open = false;
                    }
                }
            }
            ui->end_popup(ui->user);
        }
        if (!open) {
            preview.open = false;
        }
    }

    // The custom rules of the player.
    if (c.customRulesOpen && ui->begin_popup_modal && ui->end_popup) {
        int open = 1;
        if (ui->begin_popup_modal(ui->user, StringView(c.labelCustomRulesTitle), &open, 0)) {
            if (!ui->input_text || !ui->input_uint32 || !ui->checkbox || !ui->button) {
                if (ui->button && ui->button(ui->user, StringView(c.labelPreviewClose), 0.0f, 0.0f))
                    c.customRulesOpen = false;
            } else if (c.rulePickerKind != 0 && c.rulePickerRule >= 0 &&
                       static_cast<std::size_t>(c.rulePickerRule) < c.customRuleDrafts.size()) {
                auto& draft = c.customRuleDrafts[static_cast<std::size_t>(c.rulePickerRule)];
                std::vector<int>& selected = c.rulePickerKind == 1 ? draft.speciesIds :
                    c.rulePickerKind == 2 ? draft.talentIds : draft.geneIds;
                const auto& title = c.rulePickerKind == 1 ? c.labelRulePickerSpecies :
                    c.rulePickerKind == 2 ? c.labelRulePickerTalents : c.labelRulePickerGenes;
                ui->text(ui->user, StringView(title));
                if (c.rulePickerItems.empty()) {
                    ui->text(ui->user, StringView(c.labelRuleNoOptions));
                } else {
                    const bool child = ui->begin_child && ui->end_child;
                    if (child) ui->begin_child(ui->user, StringView("##rule-picker-list"), 460.0f, 320.0f, 0);
                    for (const auto& [itemId, name] : c.rulePickerItems) {
                        auto picked = std::find(selected.begin(), selected.end(), itemId) != selected.end() ? 1 : 0;
                        char itemLabel[256]{};
                        std::snprintf(itemLabel, sizeof(itemLabel), "%s##rule-pick-%d", name.c_str(), itemId);
                        if (ui->checkbox(ui->user, StringView(itemLabel), &picked)) {
                            const auto found = std::find(selected.begin(), selected.end(), itemId);
                            if (picked) {
                                if (found == selected.end()) selected.push_back(itemId);
                            } else if (found != selected.end()) {
                                selected.erase(found);
                            }
                        }
                    }
                    if (child) ui->end_child(ui->user);
                }
                if (ui->button(ui->user, StringView(c.labelRuleClear), 0.0f, 0.0f)) selected.clear();
                if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                if (ui->button(ui->user, StringView(c.labelRuleDone), 0.0f, 0.0f)) {
                    c.rulePickerKind = 0;
                    c.rulePickerRule = -1;
                }
            } else {
                if (c.customRuleDrafts.empty()) ui->text(ui->user, StringView(c.labelRuleEmpty));
                if (!c.customRuleNotice.empty()) {
                    if (ui->text_wrapped) ui->text_wrapped(ui->user, StringView(c.customRuleNotice));
                    else ui->text(ui->user, StringView(c.customRuleNotice));
                }
                int removeIndex = -1;
                int copyIndex = -1;
                int moveUpIndex = -1;
                int moveDownIndex = -1;
                for (std::size_t index = 0; index < c.customRuleDrafts.size(); ++index) {
                    auto& draft = c.customRuleDrafts[index];
                    char id[64]{};
                    if (ui->separator) ui->separator(ui->user);
                    char enabledLabel[160]{};
                    std::snprintf(enabledLabel, sizeof(enabledLabel), "%s##rule-enabled-%zu",
                        c.labelRuleEnabled.c_str(), index);
                    auto enabled = draft.enabled;
                    if (ui->checkbox(ui->user, StringView(enabledLabel), &enabled)) draft.enabled = enabled;
                    if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                    ui->text(ui->user, StringView(c.labelRuleLabel));
                    if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                    std::snprintf(id, sizeof(id), "##rule-label-%zu", index);
                    ui->input_text(ui->user, StringView(id), draft.label, sizeof(draft.label), 0);
                    char copyLabel[160]{};
                    std::snprintf(copyLabel, sizeof(copyLabel), "%s##rule-copy-%zu",
                        c.labelCopyRule.c_str(), index);
                    if (ui->button(ui->user, StringView(copyLabel), 0.0f, 0.0f))
                        copyIndex = static_cast<int>(index);
                    if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                    char upLabel[160]{};
                    std::snprintf(upLabel, sizeof(upLabel), "%s##rule-up-%zu",
                        c.labelMoveUpRule.c_str(), index);
                    if (index == 0) {
                        if (ui->button_enabled) ui->button_enabled(ui->user, StringView(upLabel), 0.0f, 0.0f, 0);
                        else if (ui->button) ui->button(ui->user, StringView(upLabel), 0.0f, 0.0f);
                    } else if (ui->button(ui->user, StringView(upLabel), 0.0f, 0.0f)) {
                        moveUpIndex = static_cast<int>(index);
                    }
                    if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                    char downLabel[160]{};
                    std::snprintf(downLabel, sizeof(downLabel), "%s##rule-down-%zu",
                        c.labelMoveDownRule.c_str(), index);
                    if (index + 1 >= c.customRuleDrafts.size()) {
                        if (ui->button_enabled) ui->button_enabled(ui->user, StringView(downLabel), 0.0f, 0.0f, 0);
                        else if (ui->button) ui->button(ui->user, StringView(downLabel), 0.0f, 0.0f);
                    } else if (ui->button(ui->user, StringView(downLabel), 0.0f, 0.0f)) {
                        moveDownIndex = static_cast<int>(index);
                    }
                    if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                    char deleteLabel[160]{};
                    std::snprintf(deleteLabel, sizeof(deleteLabel), "%s##rule-delete-%zu",
                        c.labelDeleteRule.c_str(), index);
                    if (ui->button(ui->user, StringView(deleteLabel), 0.0f, 0.0f))
                        removeIndex = static_cast<int>(index);

                    const auto pickerButton = [&](const std::vector<int>& ids, int kind) {
                        char pickLabel[192]{};
                        const auto text = RuleChoiceText(c, ids);
                        std::snprintf(pickLabel, sizeof(pickLabel), "%s##rule-pick-button-%d-%zu",
                            text.c_str(), kind, index);
                        if (ui->button(ui->user, StringView(pickLabel), 0.0f, 0.0f)) {
                            c.rulePickerKind = kind;
                            c.rulePickerRule = static_cast<int>(index);
                            FillRulePicker(c, *view);
                        }
                    };

                    ui->text(ui->user, StringView(c.labelRuleSpecies));
                    if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                    pickerButton(draft.speciesIds, 1);

                    ui->text(ui->user, StringView(c.labelRuleAptitude));
                    if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                    std::snprintf(id, sizeof(id), "##rule-aptitude-%zu", index);
                    if (ui->combo) {
                        std::array<CabbirdStringViewV1, 10> choices{};
                        for (std::size_t rank = 0; rank < choices.size(); ++rank)
                            choices[rank] = StringView(c.ruleAptitudeLabels[rank]);
                        std::size_t selected = std::min<std::uint32_t>(draft.minAptitude, 9);
                        if (ui->combo(ui->user, StringView(id), choices.data(), choices.size(), &selected))
                            draft.minAptitude = static_cast<std::uint32_t>(std::min<std::size_t>(selected, 9));
                    } else {
                        ui->input_uint32(ui->user, StringView(id), &draft.minAptitude, 1, 1);
                        draft.minAptitude = std::clamp<std::uint32_t>(draft.minAptitude, 0, 9);
                    }

                    ui->text(ui->user, StringView(c.labelRuleTalents));
                    if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                    pickerButton(draft.talentIds, 2);

                    ui->text(ui->user, StringView(c.labelRuleGenes));
                    if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                    pickerButton(draft.geneIds, 3);
                    if (!draft.geneIds.empty()) {
                        if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                        if (ui->combo) {
                            const CabbirdStringViewV1 choices[2]{
                                StringView(c.labelRuleGenesAll), StringView(c.labelRuleGenesAny)};
                            std::size_t selected = draft.genesAll ? 0 : 1;
                            char modeId[64]{};
                            std::snprintf(modeId, sizeof(modeId), "##rule-genes-mode-%zu", index);
                            if (ui->combo(ui->user, StringView(modeId), choices, 2, &selected))
                                draft.genesAll = selected == 0 ? 1 : 0;
                        } else {
                            auto all = draft.genesAll;
                            char modeLabel[160]{};
                            std::snprintf(modeLabel, sizeof(modeLabel), "%s##rule-genes-mode-%zu",
                                c.labelRuleGenesAll.c_str(), index);
                            if (ui->checkbox(ui->user, StringView(modeLabel), &all)) draft.genesAll = all;
                        }
                    }

                    ui->text(ui->user, StringView(c.labelRuleMinLabor));
                    if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                    std::snprintf(id, sizeof(id), "##rule-min-labor-%zu", index);
                    ui->input_uint32(ui->user, StringView(id), &draft.minLabor, 1, 1);
                    if (draft.speciesIds.empty() && draft.talentIds.empty() && draft.geneIds.empty() &&
                        draft.minAptitude == 0 && draft.minLabor == 0) {
                        if (ui->text_wrapped) ui->text_wrapped(ui->user, StringView(c.labelRuleEmptyHint));
                        else ui->text(ui->user, StringView(c.labelRuleEmptyHint));
                    }
                }
                if (removeIndex >= 0)
                    c.customRuleDrafts.erase(c.customRuleDrafts.begin() + removeIndex);
                else if (copyIndex >= 0 && c.customRuleDrafts.size() < 32)
                    c.customRuleDrafts.insert(c.customRuleDrafts.begin() + copyIndex + 1,
                        c.customRuleDrafts[static_cast<std::size_t>(copyIndex)]);
                else if (moveUpIndex > 0)
                    std::swap(c.customRuleDrafts[static_cast<std::size_t>(moveUpIndex)],
                        c.customRuleDrafts[static_cast<std::size_t>(moveUpIndex - 1)]);
                else if (moveDownIndex >= 0 && static_cast<std::size_t>(moveDownIndex + 1) < c.customRuleDrafts.size())
                    std::swap(c.customRuleDrafts[static_cast<std::size_t>(moveDownIndex)],
                        c.customRuleDrafts[static_cast<std::size_t>(moveDownIndex + 1)]);
                if (ui->separator) ui->separator(ui->user);
                if (c.customRuleDrafts.size() < 32) {
                    if (ui->button(ui->user, StringView(c.labelAddRule), 0.0f, 0.0f)) {
                        c.customRuleDrafts.emplace_back();
                        c.customRuleDrafts.back().enabled = 1;
                        c.customRuleDrafts.back().genesAll = 1;
                        c.customRuleNotice.clear();
                    }
                } else {
                    ui->text(ui->user, StringView(c.labelRuleLimit));
                }
                if (ui->button(ui->user, StringView(c.labelRuleApply), 0.0f, 0.0f)) {
                    ApplyRuleDrafts(c);
                    c.rulePickerKind = 0;
                    c.rulePickerRule = -1;
                    rulesChanged();
                    // Keep the window open when a notice was produced, so the
                    // player can read it and fill in the rule at once.
                    if (c.customRuleNotice.empty()) c.customRulesOpen = false;
                }
                if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
                if (ui->button(ui->user, StringView(c.labelPreviewClose), 0.0f, 0.0f)) {
                    c.customRulesOpen = false;
                    c.rulePickerKind = 0;
                    c.rulePickerRule = -1;
                }
            }
            ui->end_popup(ui->user);
        }
        if (!open) {
            c.customRulesOpen = false;
            c.rulePickerKind = 0;
            c.rulePickerRule = -1;
        }
    }
}

// The native export keeps the existing JSON format and Worker write queue.
CabbirdStatusV1 ExportStep(void* user, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(user);
    try {
        c.lastAttempt = GetTickCount64();
        NativeRuntime runtime(*api, &c.runtimeMetadata);
        inventory::Data data(runtime);
        c.report.stage = "exporting";
        c.report.step = c.step == 0 ? "goods" : "pets";
        if (c.step == 0) {
            const auto document = inventory::Inventory(runtime, data).dump(2) + "\n";
            c.report.uid = FieldOf(document, "player_uid");
            c.report.goods = FieldOf(document, "item_count");
            if (document == c.lastGoods) c.step = 1;
            else if (WriteExport(c, c.report.uid, "inventory.json", document)) c.step = 5;
            else throw std::runtime_error("Inventory export could not be queued");
            return Success();
        }
        if (c.step == 1) { c.exportData.Begin(runtime, data); c.step = 2; return Success(); }
        if (c.step == 2) {
            if (c.exportData.Batch(runtime, data)) c.step = 3;
            return Success();
        }
        const auto document = c.exportData.Finish(runtime, data).dump(2) + "\n";
        c.exportData.Clear();
        c.report.uid = FieldOf(document, "player_uid");
        c.report.pets = FieldOf(document, "total_pets");
        c.report.species = FieldOf(document, "unique_species");
        if (document == c.lastPets) { c.report.stage = "done"; c.report.error.clear(); c.step = 4; }
        else if (WriteExport(c, c.report.uid, "pets.json", document)) c.step = 5;
        else throw std::runtime_error("Pet export could not be queued");
    } catch (const std::exception& e) {
        c.report.stage = "failed";
        c.report.error = c.text.Text("export.error.unexpected", "unexpected failure");
        c.step = 4; c.exportData.Clear();
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
            StringView(std::string("KiboRelease: native export failed: ") + e.what()));
    } catch (...) {
        c.report.stage = "failed";
        c.report.error = c.text.Text("export.error.unexpected", "unexpected failure");
        c.step = 4; c.exportData.Clear();
    }
    return Success();
}

CabbirdStatusV1 CABBIRD_CALL CleanupRuntime(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        NativeRuntime runtime(*api, &c.runtimeMetadata);
        c.nativeRelease.Reset(runtime);
        c.lockBatch.Reset(runtime);
        c.exportData.Clear(); c.scanData.Clear(); c.scanActive = false;
        return Success();
    } catch (...) { return {CABBIRD_STATUS_V1_FAILED, 0, {}}; }
}

CabbirdStatusV1 CABBIRD_CALL Cleanup(void* raw) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        c.running.store(false, std::memory_order_release);
        return c.il2cpp->with_runtime_v2(c.il2cpp->user, CleanupRuntime, &c);
    } catch (...) { return {CABBIRD_STATUS_V1_FAILED, 0, {}}; }
}

CabbirdStatusV1 Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output) return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {nullptr, 0}};
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        c->core = Host(host).Query<CabbirdCoreServiceV1>(CABBIRD_CORE_SERVICE_V1_ID).get();
        c->il2cpp = Host(host).Query<CabbirdIl2CppServiceV2>(CABBIRD_IL2CPP_SERVICE_V1_ID, 2).get();
        c->windows = Host(host).Query<CabbirdWindowServiceV1>(CABBIRD_WINDOW_SERVICE_V1_ID).get();
        c->config = Host(host).Query<CabbirdConfigServiceV1>(CABBIRD_CONFIG_SERVICE_V1_ID).get();
        c->state = Host(host).Query<CabbirdPluginStateServiceV1>(CABBIRD_PLUGIN_STATE_SERVICE_V1_ID).get();
        c->scheduler = Host(host).Query<CabbirdSchedulerServiceV1>(
            CABBIRD_SCHEDULER_SERVICE_V1_ID, CABBIRD_SCHEDULER_SERVICE_V1_VERSION).get();
        c->lifecycle = Host(host).Query<CabbirdGameLifecycleServiceV1>(CABBIRD_GAME_LIFECYCLE_SERVICE_V1_ID).get();
        // The pictures are a help and not a need: without them the colour
        // is named only.
        const auto* textures = Host(host).Query<CabbirdTextureServiceV1>(CABBIRD_TEXTURE_SERVICE_V1_ID).get();
        if (textures && textures->request && textures->release && textures->draw) c->textures = textures;
        if (!c->core || !c->core->log || !c->il2cpp || !c->il2cpp->with_runtime_v2 ||
            !c->windows || !c->windows->register_window ||
            !c->windows->release_window || !c->windows->begin || !c->windows->end || !c->config ||
            !c->config->register_schema || !c->config->read || !c->config->write_atomic ||
            !c->scheduler || !c->scheduler->schedule || !c->lifecycle ||
            !c->lifecycle->register_stop_cleanup || !c->lifecycle->unregister_stop_cleanup) {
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
                size <= 65536 && version == 1) {
                std::vector<std::uint8_t> bytes(size);
                const auto reading = c->config->read(c->config->user, StringView(kConfig), &version,
                                                     {bytes.data(), bytes.size()}, &size);
                if (Succeeded(reading) && version == 1 && size <= bytes.size())
                    c->settings.from_json(std::string(reinterpret_cast<const char*>(bytes.data()), size));
                // The rules of the release assistant are a part of the
                // settings, and they are given back to the rules.
                if (!c->settings.release.empty())
                    c->releaseConfig.from_json(c->settings.release);
                // The window shows the rules and tells the game domain what
                // the player left, so it starts with the same ones.
                c->releaseRules = c->releaseConfig;
            }
        }
        // The values that the window shows are the ones that were left.
        c->uiAutoRefresh = c->settings.autoRefresh;
        c->uiRefreshSeconds = c->settings.refreshSeconds;
        c->uiLockDelayMs = c->settings.lockDelayMs;
        c->uiNameLanguage = c->settings.nameLanguage;
        c->releaseNameLanguage = c->settings.nameLanguage;
        // The names of the tables of the game in Chinese, beside the plugin.
        {
            std::size_t size{};
            auto found = c->core->plugin_directory ? c->core->plugin_directory(c->core->user, nullptr, &size)
                                                   : CabbirdStatusV1{CABBIRD_STATUS_V1_UNAVAILABLE, 0, {}};
            std::string directory(size, '\0');
            if (Succeeded(found) || found.code == CABBIRD_STATUS_V1_BUFFER_TOO_SMALL)
                found = c->core->plugin_directory(c->core->user, directory.data(), &size);
            while (!directory.empty() && directory.back() == '\0') directory.pop_back();
            const auto path = std::filesystem::path(std::u8string_view(
                reinterpret_cast<const char8_t*>(directory.data()), directory.size())) / "assets" / "names.json";
            if (!Succeeded(found) || directory.empty() || !c->names.Load(path))
                c->core->log(c->core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                    StringView("KiboRelease: the name table could not be read; the names of the game are shown"));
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
        const auto cleanup = c->lifecycle->register_stop_cleanup(c->lifecycle->user, Cleanup, c.get(), &c->cleanup);
        if (!Succeeded(cleanup)) return cleanup;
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
        // The words of the window that do not change are made here, for the
        // making of a word is an allocation and the window must not
        // allocate.
        c.labelScanPets = c.text.Text("action.scan_pets", "Read the pets of the warehouse");
        c.labelExport = c.text.Text("action.export", "Export the data");
        c.labelSearch = c.text.Text("release.search", "Search the name or house");
        c.labelCancel = c.text.Text("action.release_cancel", "Take it back");
        c.labelWarning = c.text.Text("release.warning",
            "Releasing a pet cannot be undone, please be careful");
        c.labelAutoRefresh = c.text.Text("settings.auto_refresh",
            "Write the data down again and again");
        c.labelRefreshSeconds = c.text.Text("settings.refresh_seconds",
            "Seconds between two exports");
        c.labelLockDelay = c.text.Text("lock.delay", "Milliseconds between two locks");
        c.labelUnlockWarning = c.text.Text("lock.warning",
            "Unlocked pets are no longer kept because of the lock");
        // The cancel of the unlock is a button of its own beside the one of
        // the release, and the window tells the two apart by the name.
        c.labelUnlockCancel = c.labelCancel + "##unlock";
        c.labelLockStop = c.text.Text("lock.action.stop", "Stop");
        c.labelProtectMinGrade = c.text.Text("release.protect_min_grade",
            "Keep pets at or above the configured overall grade");
        c.labelMinGrade = c.text.Text("release.min_grade", "The grade that is kept");
        c.labelNameLanguage = c.text.Text("names.language", "Names of pets");
        c.nameLanguageLabels[0] = c.text.Text("names.language.auto", "As the window") + "##name-language";
        c.nameLanguageLabels[1] = c.text.Text("names.language.game", "As the game") + "##name-language";
        c.nameLanguageLabels[2] = c.text.Text("names.language.zh_cn", "Simplified Chinese") + "##name-language";
        c.nameLanguageLabels[3] = c.text.Text("names.language.zh_tw", "Traditional Chinese") + "##name-language";
        {
            static constexpr std::array<const char*, 9> kLetters{"F", "E", "D", "C", "B", "A", "S", "SS", "SSS"};
            for (std::size_t index = 0; index < kLetters.size(); ++index)
                c.gradeLabels[index] = std::string(kLetters[index]) + "##min-grade";
        }
        c.columnLabels[0] = c.text.Text("release.column.name", "Name");
        c.columnLabels[1] = c.text.Text("release.column.grade", "Grade");
        c.columnLabels[2] = c.text.Text("release.column.lock", "Lock");
        c.columnLabels[3] = c.text.Text("release.column.tier", "Worth");
        c.columnLabels[4] = c.text.Text("release.column.labor", "Work scores");
        c.columnLabels[5] = c.text.Text("release.column.reasons", "Why");
        c.columnLabels[6] = c.text.Text("release.locate", "Locate");
        c.labelLaborTop = c.text.Text("release.labor_top",
            "The best of the warehouse that are kept for their work");
        c.labelProtectLaborScore = c.text.Text("release.protect_labor_score",
            "Keep pets at or above the configured work score");
        c.labelProtectGoldGenes = c.text.Text("release.protect_gold_genes",
            "Keep pets with enough gold words");
        c.labelMountSpeed = c.text.Text("release.mount_speed",
            "Minimum speed of kept mounts");
        c.labelProtectStarters = c.text.Text("release.protect_starters",
            "Keep the first pets of the game and their lines");
        c.labelProtectEggExclusive = c.text.Text("release.protect_egg_exclusive",
            "Keep Kibo egg-exclusive pets");
        c.labelKeepOne = c.text.Text("release.keep_one", "Keep one pet of every species");
        c.labelKeepFastest = c.text.Text("release.keep_fastest",
            "Keep the fastest mount of every species");
        c.labelProtectSOrAbove = c.text.Text("release.protect_s_above",
            "Keep pets with an aptitude of S or better");
        c.labelProtectMatchedTalent = c.text.Text("release.protect_matched_talent",
            "Keep the pets that have a talent of the third level that fits their work");
        c.labelSafetyOnly = c.text.Text("release.safety_only",
            "Pure safety mode: only protect, never recommend releasing");
        c.labelSafetyOnlyActive = c.text.Text("release.safety_only.active",
            "Safety mode is on: every pet is protected and nothing can be released");
        c.labelCustomRules = c.text.Text("release.custom_rules", "Custom keep rules");
        c.labelCustomRulesTitle = c.text.Text("release.custom_rules.title", "Custom keep rules");
        c.labelAddRule = c.text.Text("release.add_rule", "Add a rule");
        c.labelCopyRule = c.text.Text("release.copy_rule", "Copy");
        c.labelMoveUpRule = c.text.Text("release.move_up_rule", "Up");
        c.labelMoveDownRule = c.text.Text("release.move_down_rule", "Down");
        c.labelRuleEmptyHint = c.text.Text("release.rule.empty_hint",
            "No condition set yet: this rule matches nothing until you choose a species, talent, trait or minimum value");
        c.labelDeleteRule = c.text.Text("release.delete_rule", "Remove");
        c.labelRuleEnabled = c.text.Text("release.rule.enabled", "Enabled");
        c.labelRuleLabel = c.text.Text("release.rule.label", "Name");
        c.labelRuleSpecies = c.text.Text("release.rule.species", "Species");
        c.labelRuleAptitude = c.text.Text("release.rule.aptitude", "Minimum overall grade");
        c.labelRuleTalents = c.text.Text("release.rule.talents", "Talents");
        c.labelRuleGenes = c.text.Text("release.rule.genes", "Traits");
        c.labelRuleGenesAll = c.text.Text("release.rule.genes_all", "All of them");
        c.labelRuleGenesAny = c.text.Text("release.rule.genes_any", "Any of them");
        c.labelRuleMinLabor = c.text.Text("release.rule.min_labor", "Minimum work score (0 = any)");
        c.labelRuleEmpty = c.text.Text("release.rule.empty", "No custom rules");
        c.labelRuleAny = c.text.Text("release.rule.any", "Any");
        c.labelRuleSelected = c.text.Text("release.rule.selected", "Selected: {0}");
        c.labelRuleClear = c.text.Text("release.rule.clear", "Clear");
        c.labelRuleDone = c.text.Text("release.rule.done", "Done");
        c.labelRuleNoOptions = c.text.Text("release.rule.no_options",
            "No choices available from the last scan");
        c.labelRulePickerSpecies = c.text.Text("release.rule.picker_species", "Choose species");
        c.labelRulePickerTalents = c.text.Text("release.rule.picker_talents", "Choose talents");
        c.labelRulePickerGenes = c.text.Text("release.rule.picker_genes", "Choose traits");
        c.labelRuleLimit = c.text.Text("release.rule.limit", "Up to 32 custom rules");
        c.labelRuleApply = c.text.Text("release.rule.apply", "Apply rules");
        c.labelPreviewTitle = c.text.Text("release.preview.title", "Before releasing");
        c.labelPreviewClose = c.text.Text("release.preview.close", "Cancel");
        c.labelPreviewDryRun = c.text.Text("release.preview.dry_run", "Dry run: show only");
        c.labelPreviewConfirm = c.text.Text("release.preview.confirm", "Release");
        c.labelPreviewStale = c.text.Text("release.preview.stale",
            "The list or the rules changed. Close this preview and open it again");
        c.labelPreviewSpeciesHeader = c.text.Text("release.preview.species_header", "By species");
        c.labelPreviewPetsHeader = c.text.Text("release.preview.pets_header", "Pets to release");
        c.labelPreviewEmpty = c.text.Text("release.preview.empty", "No pet will be released with this choice");
        c.ruleAptitudeLabels[0] = c.labelRuleAny;
        {
            static constexpr std::array<const char*, 9> kLetters{"F", "E", "D", "C", "B", "A", "S", "SS", "SSS"};
            for (std::size_t index = 0; index < kLetters.size(); ++index)
                c.ruleAptitudeLabels[index + 1] = kLetters[index];
        }
        {
            static constexpr std::array<std::pair<const char*, const char*>,
                static_cast<std::size_t>(HelpSlot::count)> kHelpTexts{{
                {"settings.help.auto_refresh",
                    "Read and export fresh data automatically at the interval below"},
                {"release.help.min_grade",
                    "Keep pets whose overall grade reaches the chosen letter, including the chosen grade"},
                {"release.help.labor_top",
                    "For each work type, keep pets whose score is among the top N in the warehouse, including ties"},
                {"release.help.protect_labor_score",
                    "Keep pets when any work score reaches the value below, including equal scores"},
                {"release.help.protect_gold_genes",
                    "Keep pets when their non-innate gold words reach the number below"},
                {"release.help.mount_speed",
                    "Keep mounts whose speed reaches the value below, including equal speeds"},
                {"release.help.protect_starters",
                    "Keep the 12 forms of the four starter lines plus both Ur forms"},
                {"release.help.protect_egg_exclusive",
                    "Keep the 39 Kibo egg forms in the built-in list, including the starter and evolved forms; when off, this list alone no longer keeps them"},
                {"release.help.keep_one",
                    "Keep at least one pet of each species when no other rule keeps one; the most capable one is preferred"},
                {"release.help.keep_fastest",
                    "Keep the fastest mount of each species; at equal speed, keep the one with the higher grade"},
                {"release.help.protect_s_above",
                    "Keep pets with any aptitude at S or above, including SS and SSS"},
                {"release.help.protect_matched_talent",
                    "Keep pets with a level 3 talent that matches their work type; general function talents do not count"},
                {"release.help.safety_only",
                    "Turn on pure safety mode: every pet is protected and none is recommended for release"},
                {"release.help.custom_rules",
                    "Keep specific pets by species, minimum overall grade, talents, traits (all or any) and minimum work score; conditions in the same rule must all match, different rules protect independently, a name is only for display, and locked pets are never released"},
                {"release.help.filter_all",
                    "Show every pet in the warehouse without filtering by value tier"},
                {"release.help.filter_hard_protect",
                    "Show pets protected from release, including every locked pet and pets protected by rules"},
                {"release.help.filter_value_protect",
                    "Show unlocked pets that the current rules recommend keeping"},
                {"release.help.filter_fodder_optional",
                    "Show pets that no keeping rule recommends and that have an aptitude of S or better as fodder candidates"},
                {"release.help.filter_safe_release",
                    "Show unlocked pets that trigger no protection rule and may be given away; locked pets never appear here"},
                {"release.help.filter_starlit",
                    "Show starlit and flashing starlit pets; they still belong to their value tier as well"},
            }};
            for (std::size_t index = 0; index < kHelpTexts.size(); ++index) {
                auto& help = c.helps[index];
                help.text = c.text.Text(kHelpTexts[index].first, kHelpTexts[index].second);
            }
        }
        // The strips of the colours of the starlit pets: the first colour of
        // the table on the left, fading into the second on the right.
        ReleaseSwatches(c);
        if (c.textures) {
            constexpr std::uint32_t width = kSwatchWidth, height = kSwatchHeight;
            std::vector<std::uint8_t> pixels(width * height * 4);
            for (std::size_t index = 0; index < kStarColors.size(); ++index) {
                const auto& colors = kStarColors[index];
                for (std::uint32_t x = 0; x < width; ++x) {
                    for (int channel = 0; channel < 3; ++channel) {
                        const auto value = static_cast<std::uint8_t>(
                            (colors[channel] * (width - 1 - x) + colors[channel + 3] * x) / (width - 1));
                        for (std::uint32_t y = 0; y < height; ++y) pixels[(y * width + x) * 4 + channel] = value;
                    }
                    for (std::uint32_t y = 0; y < height; ++y) pixels[(y * width + x) * 4 + 3] = 255;
                }
                CabbirdTextureRequestV1 request{sizeof(request)};
                request.format = CABBIRD_TEXTURE_FORMAT_V1_RGBA8;
                request.width = width;
                request.height = height;
                request.encoded_bytes = {pixels.data(), pixels.size()};
                if (!Succeeded(c.textures->request(c.textures->user, &request, &c.starSwatches[index])))
                    c.starSwatches[index] = {};
            }
        }
        // The game domain is told what the window wants, for the window is
        // another thread and it cannot touch the things of the game.
        PublishAsk(c);
        // The picture of the warehouse is published at once, for the window
        // has to show the panel before the warehouse is read.
        PublishReleaseView(c);
        if (!c.cleanup.id) {
            const auto cleanup = c.lifecycle->register_stop_cleanup(c.lifecycle->user, Cleanup, &c, &c.cleanup);
            if (!Succeeded(cleanup)) {
                ReleaseSwatches(c);
                return cleanup;
            }
        }
        const auto status = c.windows->register_window(c.windows->user, &spec, &c.window);
        if (!Succeeded(status)) {
            ReleaseSwatches(c);
            return status;
        }
        c.running.store(true, std::memory_order_release);
        // The data is written down when the player asks for it, and not
        // when the plugin is loaded, for the game is not ready then and the
        // write would fail.
        return Success();
    } catch (...) {
        ReleaseSwatches(*static_cast<Context*>(raw));
        return {CABBIRD_STATUS_V1_FAILED, 0, {nullptr, 0}};
    }
}

CabbirdStatusV1 Stop(void* raw, std::uint32_t) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        c.running.store(false, std::memory_order_release);
        // Exports are optional snapshots. Cancel an unfinished snapshot instead of
        // doing unbounded file I/O on Lifecycle after Worker callbacks drain.
        bool unfinished{};
        {
            std::scoped_lock lock(c.exportLock_);
            unfinished = c.exportActive_ && !c.exportActive_->completed;
            c.exportPending_.clear();
            c.exportActive_.reset();
        }
        if (unfinished && c.core && c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                StringView("KiboRelease: unfinished export cancelled during stop"));
        bool unfinishedRecord{};
        {
            std::scoped_lock lock(c.releaseRecordLock_);
            unfinishedRecord = c.releaseRecordUnfinished_ != 0;
            c.releaseRecordPending_.clear();
            c.releaseRecordUnfinished_ = 0;
        }
        if (unfinishedRecord && c.core && c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                StringView("KiboRelease: unfinished release record cancelled during stop"));
        // The state of the export and of the release is put back to the
        // beginning, for the plugin may be started again and the steps of
        // the export must not go on from where they were.
        c.step = 4;
        c.requested.store(false, std::memory_order_release);
        c.releaseStage = "idle";
        c.releaseStatus.clear();
        c.releasePending.clear();
        c.releaseDryRun = false;
        c.releasePreview.open = false;
        c.customRulesOpen = false;
        c.rulePickerKind = 0;
        c.rulePickerRule = -1;
        c.rulePickerItems.clear();
        c.customRuleDrafts.clear();
        c.releaseArmed = false;
        c.releaseDeadline = 0;
        c.releaseCheckAt = 0;
        c.releaseScanRetry = 0;
        c.releaseScanDeadline = 0;
        c.releaseScanRequested.store(false, std::memory_order_release);
        c.releaseRequest.store(nullptr, std::memory_order_release);
        c.releaseLocateRequest.store(0, std::memory_order_release);
        c.locatePhase = LocatePhase::none;
        c.locateGuid = 0;
        c.locateBox = 0;
        c.locateDeadline = 0;
        c.lockRequest.store(nullptr, std::memory_order_release);
        c.lockPending.clear();
        c.lockCheckAt = 0;
        c.lockReported = ~0ull;
        c.lockStopRequested.store(false, std::memory_order_release);
        c.releaseOwner = 0;
        c.exportData.Clear(); c.scanData.Clear(); c.scanActive = false;
        c.runtimeMetadata = {};
        if (const auto ask = c.windowAsk.load(std::memory_order_acquire)) {
            c.settings.autoRefresh = ask->autoRefresh;
            c.settings.refreshSeconds = ask->refreshSeconds;
            c.settings.lockDelayMs = ask->lockDelayMs;
            c.settings.nameLanguage = ask->nameLanguage;
            c.settings.release = ask->rules.to_json();
            c.saves.Queue(c.settings.to_json());
        }
        // The warehouse that was read is forgotten: a start shows nothing
        // until the warehouse is read again, and not the pets of before.
        c.releasePets.clear();
        c.releaseVerdicts.clear();
        c.releaseRows.clear();
        std::fill(std::begin(c.releaseTierCounts), std::end(c.releaseTierCounts), 0u);
        c.releaseTables = {};
        c.gameLaborNames.clear();
        c.gameTalentNames.clear();
        c.releaseNamesKept = 0;
        c.releaseNameLanguage = c.settings.nameLanguage;
        if (!c.saves.Flush() && c.core && c.core->log) {
            const std::string detail = "KiboRelease: the settings could not be saved";
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(detail));
        }
        if (c.window.id) {
            const auto released = c.windows->release_window(c.windows->user, c.window);
            if (Succeeded(released) || released.code == CABBIRD_STATUS_V1_NOT_FOUND) c.window = {};
        }
        if (c.cleanup.id) {
            const auto status = c.lifecycle->unregister_stop_cleanup(c.lifecycle->user, c.cleanup);
            if (Succeeded(status) || status.code == CABBIRD_STATUS_V1_NOT_FOUND) c.cleanup = {};
        }
        ReleaseSwatches(c);
        const auto released = c.nativeRelease.ReleaseHandles(c.il2cpp);
        const auto unlocked = c.lockBatch.ReleaseHandles(c.il2cpp);
        return released && unlocked ? Success()
            : CabbirdStatusV1{CABBIRD_STATUS_V1_FAILED, 0, {}};
    } catch (...) {
        return {CABBIRD_STATUS_V1_FAILED, 0, {nullptr, 0}};
    }
}

void Unload(void* raw) noexcept {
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
        CollectExportResult(c);
        // What the export has to say is published for the window, for the
        // window is a thread of its own.  It is published when it changes
        // and not on every frame, for the window reads it and the making of
        // a report every frame is an allocation for nothing.
        if (!(c.report == c.publishedReport)) {
            c.publishedReport = c.report;
            c.exportReport.store(std::make_shared<const Report>(c.report));
        }
        if (!c.running.load(std::memory_order_acquire)) return;
        if (!c.il2cpp || !c.il2cpp->with_runtime_v2 || c.step == 5) return;
        // The export runs one step per frame, for the pets are read in
        // batches and the game must not be held still while they are read.
        if (c.step == 4) {
            // The export is done.  It starts again when it is asked for, or
            // when the refresh is on and its time has come.
            const auto ask = c.windowAsk.load(std::memory_order_acquire);
            const auto autoRefresh = ask != nullptr && ask->autoRefresh;
            const auto refreshSeconds = ask != nullptr ? ask->refreshSeconds : 0u;
            if (c.requested.exchange(false)) {
                c.step = 0;
            } else if (autoRefresh && refreshSeconds != 0 &&
                       GetTickCount64() - c.lastAttempt >= refreshSeconds * 1000) {
                c.step = 0;
                c.lastGoods.clear();
                c.lastPets.clear();
            } else {
                return;
            }
        } else {
            c.requested.store(false, std::memory_order_release);
        }
        c.il2cpp->with_runtime_v2(c.il2cpp->user, ExportStep, &c);
    } catch (...) {}
}

// The release assistant runs in the game domain, for the pets of the
// warehouse are read there.
void UpdateRelease(void* raw) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        if (!c.running.load(std::memory_order_acquire)) return;
        // The settings the player left are made into a document here and are
        // written down here, for the window must not make a document and
        // must not take the lock of the queue.
        //
        // The rules the player left are worked out with the pets of the
        // warehouse again, and the picture of the warehouse is published
        // anew.
        if (const auto ask = c.windowAsk.load(std::memory_order_acquire)) {
            bool changed = false;
            if (ask->autoRefresh != c.settings.autoRefresh) {
                c.settings.autoRefresh = ask->autoRefresh;
                changed = true;
            }
            if (ask->refreshSeconds != c.settings.refreshSeconds) {
                c.settings.refreshSeconds = ask->refreshSeconds;
                changed = true;
            }
            if (ask->lockDelayMs != c.settings.lockDelayMs) {
                c.settings.lockDelayMs = ask->lockDelayMs;
                changed = true;
            }
            // The names are shown in another language: the names of the
            // works and the talents go into the reasons as well.
            if (ask->nameLanguage != c.releaseNameLanguage) {
                if (ask->nameLanguage != c.settings.nameLanguage) {
                    c.settings.nameLanguage = ask->nameLanguage;
                    changed = true;
                }
                ApplyNames(c);
                c.releaseVerdicts = ::cabbird::plugins::kibo_release::JudgeAll(
                    c.releaseConfig, c.releaseTables, c.releasePets);
                BuildReleaseRows(c);
                PublishReleaseView(c);
                if (!c.releasePets.empty()) LogNamesKept(c);
            }
            if (ask->rulesVersion != c.releaseRulesVersion) {
                c.releaseRulesVersion = ask->rulesVersion;
                c.releaseConfig = ask->rules;
                c.settings.release = c.releaseConfig.to_json();
                changed = true;
                c.releaseVerdicts = ::cabbird::plugins::kibo_release::JudgeAll(
                    c.releaseConfig, c.releaseTables, c.releasePets);
                BuildReleaseRows(c);
                PublishReleaseView(c);
            }
            if (changed && !c.saves.Queue(c.settings.to_json()) && c.core && c.core->log) {
                const std::string detail = "KiboRelease: the settings could not be saved";
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(detail));
            }
        }
        if (!c.il2cpp || !c.il2cpp->with_runtime_v2) return;
        if (c.releaseStage == "sending" || c.releaseStage == "locking") {
            // Locating opens the pet house and would hold up the answer of the
            // release or of the lock that is on its way.
            c.releaseLocateRequest.store(0, std::memory_order_release);
        } else if (const auto guid = c.releaseLocateRequest.exchange(0, std::memory_order_acq_rel)) {
            c.locateGuid = guid;
            c.locateBox = 0;
            c.locateDeadline = GetTickCount64() + 5000;
            c.locatePhase = LocatePhase::opening;
        }
        if (c.locatePhase != LocatePhase::none) {
            c.il2cpp->with_runtime_v2(c.il2cpp->user, LocateStep, &c);
            return;
        }
        // The scan waits for the metadata of the game when the game is
        // still loading, and it gives up when the game has not come in
        // half a minute.
        if (c.releaseScanRetry != 0 && GetTickCount64() >= c.releaseScanRetry) {
            c.releaseScanRetry = 0;
            if (GetTickCount64() < c.releaseScanDeadline) {
                c.il2cpp->with_runtime_v2(c.il2cpp->user, ReleaseScanStep, &c);
                return;
            } else {
                SayRelease(c, "failed", c.text.Text("release.status.scan_failed", "the warehouse could not be read"));
            }
        }
        if (c.scanActive) {
            c.il2cpp->with_runtime_v2(c.il2cpp->user, ReleaseScanStep, &c);
            return;
        }
        if (c.releaseScanRequested.exchange(false)) {
            if (c.releaseStage == "sending" || c.releaseStage == "locking") return;
            c.releaseScanRetry = 0;
            c.releaseScanDeadline = 0;
            SayRelease(c, "scanning", c.text.Text("release.status.scanning",
                "the warehouse is being read"));
            c.il2cpp->with_runtime_v2(c.il2cpp->user, ReleaseScanStep, &c);
            return;
        }
        // The player asked for the pets to be given away.
        if (auto request = c.releaseRequest.exchange(nullptr)) {
            if (c.releaseStage == "sending" || c.releaseStage == "locking") return;
            const auto ask = c.windowAsk.load(std::memory_order_acquire);
            if (c.releaseStage != "ready" || request->viewGeneration != c.releaseGeneration ||
                request->rulesVersion != c.releaseRulesVersion || !ask ||
                request->rulesVersion != ask->rulesVersion) {
                SayRelease(c, c.releaseStage.c_str(), c.text.Text("release.status.selection_changed",
                    "The warehouse or rules changed; select and confirm again"));
                return;
            }
            if (c.releaseConfig.safetyOnly) {
                c.releaseDryRun = false;
                SayRelease(c, c.releaseStage.c_str(), c.text.Text("release.status.safety_only",
                    "Safety mode is on: no pet may be given away"));
                return;
            }
            std::vector<std::uint64_t> eligible;
            for (const auto guid : request->guids) {
                for (std::size_t i = 0; i < c.releasePets.size(); ++i) {
                    if (c.releasePets[i].guid == guid && !c.releaseVerdicts[i].locked &&
                        c.releaseVerdicts[i].tier != ::cabbird::plugins::kibo_release::Tier::HardProtect) {
                        eligible.push_back(guid);
                        break;
                    }
                }
            }
            if (eligible.empty()) return;
            // The log is written here and not in the window, for the log of
            // the host takes a lock and the window must not take one.
            if (c.core && c.core->log) {
                std::string detail = request->dryRun
                    ? "KiboRelease: dry run, the pets that would be given away: "
                    : "KiboRelease: the pets that are to be given away: ";
                for (const auto& name : request->names) {
                    detail += name;
                    detail += ", ";
                }
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(detail));
                const std::string count = std::string(request->dryRun ? "KiboRelease: dry run, " : "KiboRelease: ") +
                    std::to_string(request->guids.size()) +
                    (request->dryRun ? " pets would be given away" : " pets are asked to be given away");
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(count));
            }
            c.releaseDryRun = request->dryRun;
            c.releasePending = std::move(eligible);
            // The rules the player confirmed are the ones that guard this
            // release and that its record names.
            c.releaseSentConfig = c.releaseConfig;
            c.releaseSentRulesVersion = c.releaseRulesVersion;
            c.il2cpp->with_runtime_v2(c.il2cpp->user, ReleaseDoStep, &c);
            return;
        }
        // The player asked for the pets to be locked or unlocked.  It is not
        // done while pets are given away, nor the other way round, for the
        // two would race over the same pets.
        if (auto request = c.lockRequest.exchange(nullptr)) {
            if (c.releaseStage == "sending" || c.releaseStage == "locking") return;
            const auto ask = c.windowAsk.load(std::memory_order_acquire);
            if (c.releaseStage != "ready" || request->viewGeneration != c.releaseGeneration ||
                request->rulesVersion != c.releaseRulesVersion || !ask ||
                request->rulesVersion != ask->rulesVersion) {
                SayRelease(c, c.releaseStage.c_str(), c.text.Text("release.status.selection_changed",
                    "The warehouse or rules changed; select and confirm again"));
                return;
            }
            const std::unordered_set<std::uint64_t> asked(request->guids.begin(), request->guids.end());
            std::vector<std::uint64_t> targets;
            for (const auto& pet : c.releasePets)
                if (asked.count(pet.guid) != 0 && pet.isLock != request->lock) targets.push_back(pet.guid);
            if (targets.empty()) {
                SayRelease(c, "ready", c.text.Text("lock.status.nothing",
                    "the chosen pets are in that state already"));
                return;
            }
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView("KiboRelease: " +
                std::to_string(targets.size()) + " pets are asked to be " +
                (request->lock ? "locked" : "unlocked")));
            c.lockPending = std::move(targets);
            c.lockTarget = request->lock;
            c.il2cpp->with_runtime_v2(c.il2cpp->user, LockBeginStep, &c);
            return;
        }
        if (c.releaseStage == "locking") {
            const auto now = GetTickCount64();
            if (c.lockStopRequested.load(std::memory_order_acquire) || now >= c.lockCheckAt) {
                c.lockCheckAt = now + 200;
                c.il2cpp->with_runtime_v2(c.il2cpp->user, LockCheckStep, &c);
            }
            return;
        }
        // Poll the managed reply inbox without retaining a borrowed runtime.
        if (c.releaseStage == "sending") {
            const auto now = GetTickCount64();
            if (now >= c.releaseDeadline) {
                SayRelease(c, "failed", c.text.Text("release.status.no_answer", "the server did not answer"));
                return;
            }
            if (now >= c.releaseCheckAt) {
                c.releaseCheckAt = now + 200;
                c.il2cpp->with_runtime_v2(c.il2cpp->user, ReleaseCheckStep, &c);
            }
        }
    } catch (...) {}
}

void Draw(void* raw, const CabbirdUiServiceV1* ui) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        if (!c.running.load(std::memory_order_acquire) || !ui || ui->struct_size < sizeof(*ui) ||
            !ui->button || !ui->text || !c.window.id) return;
        const WindowFrame window(c.windows, c.window);
        if (!window) return;
        // The word of the export is made when the report changes, for the
        // making of a word is an allocation and the window must not
        // allocate.  The report it was made from is kept, for a report that
        // is let go may be made again at the same place.
        const auto report = c.exportReport.load(std::memory_order_acquire);
        if (report) {
            if (c.summaryReport.get() != report.get()) {
                c.summaryReport = report;
                c.summaryText = report->summary(c.text);
            }
            if (!c.summaryText.empty()) ui->text(ui->user, StringView(c.summaryText));
        }
        if (ui->button(ui->user, StringView(c.labelExport), 0.0f, 0.0f)) {
            c.requested.store(true, std::memory_order_release);
        }
        if (ui->checkbox) {
            auto autoRefresh = c.uiAutoRefresh ? 1 : 0;
            if (ui->checkbox(ui->user, StringView(c.labelAutoRefresh), &autoRefresh)) {
                c.uiAutoRefresh = autoRefresh != 0;
                PublishAsk(c);
            }
            DrawHelp(c, ui, HelpSlot::autoRefresh);
        }
        if (ui->input_uint32) {
            auto seconds = c.uiRefreshSeconds;
            if (ui->input_uint32(ui->user, StringView(c.labelRefreshSeconds), &seconds, 1, 5)) {
                if (seconds >= 5 && seconds <= 300) {
                    c.uiRefreshSeconds = seconds;
                    PublishAsk(c);
                }
            }
        }
        DrawRelease(c, ui);
        // The settings are written down by the game domain, for the window
        // must not make a document and must not take the lock of the queue.
    } catch (...) {}
}

}  // namespace

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1* descriptor) {
    if (!descriptor || descriptor->struct_size < sizeof(*descriptor))
        return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {nullptr, 0}};
    *descriptor = {sizeof(*descriptor), CABBIRD_PLUGIN_API_V1_MAJOR, CABBIRD_PLUGIN_API_V1_MINOR,
                   StringView(kId), StringView(kName), StringView("Cabbird / Sakuya"), StringView("1.2.0"),
                   Load, Start, Stop, Unload, Update, Draw};
    return Success();
}
