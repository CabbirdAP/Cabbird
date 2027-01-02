#include "cabbird/plugin_support/page_controls.hpp"
#include <cabbird/plugin_support/native_runtime.hpp>
#include <cabbird/sdk/config_save_queue.hpp>
#include "calendar_data.hpp"
#include "activity_modules.hpp"
#include "community_query.hpp"
#include "history.hpp"
#include "observations.hpp"
#include "draw_tracker.hpp"
#include "cabbird/kibo_markers/marker_module.hpp"
#include "../shared/suite_packages.hpp"
#include "draw_summary.hpp"
#include "reward_upload.hpp"
#include "rank_profile.hpp"
#include "cabbird/panel_request.hpp"

#include <cabbird/sdk/cpp.hpp>
#include <cabbird/sdk/localization.hpp>
#include <cabbird/sdk/services/platform.h>
#include <cabbird/sdk/profile.hpp>
#include <cabbird/sdk/services/unity_method_hook.h>
#include <nlohmann/json.hpp>

#include <windows.h>
#include <cabbird/sdk/services/plugin_state.h>
#include <filesystem>
#include "journal_card.hpp"
#include "cabbird/clipboard.hpp"
#include "journal_backup.hpp"
#include "../shared/daily_activity.hpp"
#include "../shared/activity_provider.hpp"
#include "notice.hpp"
#include "push.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The built-in and standalone distributions share the host storage identity.
#define CABBIRD_DAILY_ID "cabbird.special-kibo-daily"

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

std::string ReportDate(const SYSTEMTIME& local) {
    using namespace std::chrono;
    const year_month_day day{year{local.wYear}, month{local.wMonth}, std::chrono::day{local.wDay}};
    if (!day.ok()) return {};
    // Subtract a calendar day before 04:00, even across a DST change.
    const year_month_day date{sys_days{day} - days{local.wHour < 4 ? 1 : 0}};
    char text[32]{};
    std::snprintf(text, sizeof(text), "%04d-%02u-%02u", int(date.year()), unsigned(date.month()), unsigned(date.day()));
    return text;
}

struct GameClock {
    using Mono = std::chrono::steady_clock;
    Mono::time_point anchor{};
    double unixSeconds{};
    int zone{99};

    bool Synced() const { return zone >= -12 && zone <= 14; }
    std::int64_t Now() const {
        if (!Synced()) return skd_share::Now();
        return static_cast<std::int64_t>(unixSeconds +
            std::chrono::duration<double>(Mono::now() - anchor).count());
    }

    SYSTEMTIME Wall() const {
        SYSTEMTIME now{};
        if (!Synced()) {
            // Preserve the personal-only clock on older, unsupported clients.
            GetLocalTime(&now);
            return now;
        }
        const std::time_t shifted = Now() + zone * 3600;
        std::tm fields{};
        if (gmtime_s(&fields, &shifted) != 0) return {};
        return {WORD(1900 + fields.tm_year), WORD(1 + fields.tm_mon), WORD(fields.tm_wday),
                WORD(fields.tm_mday), WORD(fields.tm_hour), WORD(fields.tm_min), WORD(fields.tm_sec), 0};
    }

    std::string Day() const { return ReportDate(Wall()); }
    std::string CivilDay() const {
        auto wall=Wall();
        wall.wHour=12;
        return ReportDate(wall);
    }
};

GameClock ReadGameClock(rt::Runtime& r) noexcept {
    try {
        constexpr auto type = "Azur.Gameplay.Core.Misc.TimeUtility";
        // get_NowServer falls back to get_NowClient before the first sync.
        // TimeZoneId is the server's hours east of UTC, distinct from
        // ClientTimeZoneId. JP DAILY_REFRESH_TIME and BusinessHour are 4.
        if (!(r.Static<double>(r.Field(type, "s_serverTimeAtSync", "System.Double", true)) > 0) ||
            r.Static<int>(r.Field(type, "BusinessHour", "System.Int32", true)) != 4) return {};
        const auto zone = r.Value<int>(r.Invoke(r.Method(type, "get_TimeZoneId", "System.Int32", {}, true), nullptr));
        const auto now = r.Value<double>(r.Invoke(r.Method(type, "get_NowServer", "System.Double", {}, true), nullptr));
        if (zone < -12 || zone > 14 || !std::isfinite(now) || now <= 0 || now >= 253402214400.) return {};
        return {GameClock::Mono::now(), now, zone};
    } catch (...) { return {}; }
}

std::string CalendarDayText(const cabbird::sdk::Localizer& text, const SYSTEMTIME& now) {
    std::string out;
    const auto add = [&](const char* key, const char* fallback) {
        if (!out.empty()) out += " · ";
        out += text.Text(key, fallback);
    };
    struct FixedHoliday { unsigned month, day; const char* key; const char* fallback; };
    static constexpr FixedHoliday holidays[] = {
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
    for (const auto& holiday : holidays)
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

// Capture details are snapshots so records can still be opened after a pet leaves the store.
using skd_share::AcquisitionSource;
using Receipts = std::map<std::uint64_t, AcquisitionSource>;

struct CaptureEntry {
    std::uint64_t guid{};
    std::int32_t configId{};
    std::uint32_t special{};
    bool bossCaptured{}; // Caught from a live boss; never inferred from species.
    std::int32_t lv{};
    std::uint32_t exp{}, rank{}, favorLv{}, favorVal{}, grade{};
    std::string gradeLetter;
    std::string initialGrade;
    skd_share::Aptitudes initialAptitude;
    int currentCrown{};
    std::string caughtAt, name, desc;
    // Local-only UTC seconds. A production timer can include accelerations
    // and is a schedule, not proof of a hatch or a collection timestamp.
    std::uint32_t hatchStart{}, hatchFinish{}, hatchObserved{};
    struct SixStat {
        float base{}, extra{};
        bool operator==(const SixStat&) const = default;
    };
    std::array<SixStat, 6> six{};
    bool hasSix{};
    std::uint32_t speed{};
    std::uint32_t catchItem{};
    bool verifiedCard{};
    bool suppressMissing{};
    AcquisitionSource receipt{};
    // Empty means the gene list could not be classified. A present zero
    // means a complete list with no rainbow factor.
    std::optional<int> initialFactor, currentFactor;
    std::optional<std::uint32_t> latestVariant;
    std::string speciesName, initialFactorName, currentFactorName;
    std::optional<std::uint32_t> catchLevel;
    float baseSpeed{};
    std::int32_t height{};
    std::int32_t bodyType{};
    std::int32_t petStage{};
    std::vector<std::int32_t> races;
    std::vector<std::int32_t> elements;
    std::vector<std::string> raceNames;
    std::vector<std::string> elementNames;
    std::vector<std::string> factorNames;
    std::vector<int> initialGenes;
    std::vector<char> factorInnate;
    std::vector<int> talentIds;
    std::vector<std::string> talentNames;
    std::vector<std::string> talentDescriptions;
    std::array<std::int32_t, 6> gradeLevels{};
    std::vector<int> talentLevels;
    // Older home data may reflect inventory updates. Retain those records
    // locally without reclassifying them as acquisition measurements.
    bool initialSnapshot{};
    skd_share::LaborGrades laborGrades;
    bool operator==(const CaptureEntry&) const = default;
};

// The original daily journal inferred hatching from zero suppressLv. A
// verified capture card takes precedence. An unresolved item is ambiguous.
bool Hatch(AcquisitionSource source) {
    return source == AcquisitionSource::Hatch || source == AcquisitionSource::ConfirmedHatch;
}

AcquisitionSource CaptureSource(const CaptureEntry& entry) {
    if (entry.receipt != AcquisitionSource::Unknown) return entry.receipt;
    if (entry.verifiedCard || entry.catchLevel.value_or(0)) return AcquisitionSource::Unknown;
    if (!entry.catchLevel || entry.catchItem || entry.suppressMissing) return AcquisitionSource::Unknown;
    return AcquisitionSource::Hatch;
}

std::string CaptureSourceText(const cabbird::sdk::Localizer& text, const CaptureEntry& entry) {
    const auto source = CaptureSource(entry);
    if (source == AcquisitionSource::ConfirmedCapture) return text.Text("source.caught", "Confirmed capture");
    if (source == AcquisitionSource::ConfirmedHatch) return text.Text("source.hatched", "Confirmed hatch");
    if (source == AcquisitionSource::Other) return text.Text("source.initial", "Initial partner");
    if (source == AcquisitionSource::Unknown) return text.Text("source.unknown", "Unknown");
    return source == AcquisitionSource::Hatch ? text.Text("source.egg", "Likely hatched")
        : text.Text("source.wild", "Likely captured");
}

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

// Scoped to the current, verified login. Requests are never serialized.
#include "memory_receipts.hpp"

using HatchTimes = std::array<std::uint32_t, 3>; // start, scheduled finish, receipt
struct HatchSession {
    using Clock = std::chrono::steady_clock;
    using RequestKey = std::pair<std::uint16_t, std::uint32_t>;
    struct Request {
        std::uint32_t egg{};
        skd_share::Egg sample;
        bool pool{};
        Clock::time_point until;
        std::uint32_t building{};
        bool batch{};
        HatchTimes times{};
        std::string owner;
        MemoryOpen memory;
    };
    std::map<RequestKey, Request> pending;
    std::map<std::uint32_t, std::uint32_t> poolFinish;
    std::map<std::uint32_t, std::uint32_t> pools;
    std::map<std::uint32_t, std::pair<skd_share::Egg, Clock::time_point>> removed;
    bool scanned{};
};

#include "home_talents.hpp"

struct DailyRecords {
    skd_share::Memories memories;
    skd_share::OpeningProof batches;
    skd_share::RewardQueue pulls, openings;
    skd_share::RewardQueue& Queue(skd_share::RewardSource source) {
        return source == skd_share::RewardSource::Pulls ? pulls : openings;
    }
    struct Segments {
        std::size_t bytes{};
        unsigned slot{};
    } segments;
    std::map<int, std::string> speciesNames, eggNames, factorNames, soulNames, talentLabels;
    skd_share::Book community;
    Ledger ledger;
    std::uint64_t baselineCount{};
    int dayZone{99};
    std::vector<CaptureEntry> normalCaptures, eggCaptures, unknownCaptures;
    Receipts pendingSources;
    std::map<std::uint64_t, skd_share::Egg> pendingEggs;
    std::map<std::uint64_t, HatchTimes> pendingHatchTimes;
    std::map<std::uint64_t, skd_share::Place> pendingPlaces;
    std::map<std::uint32_t, skd_share::Egg> incubating;
    std::set<std::uint64_t> carried;
    std::string normalDate, eggDate;
    std::set<std::uint64_t> normalSeen;
    bool normalBaseline{};
    bool importedBaseline{};
    unsigned clearSerial{};
    // Retain only the archive directory and receipts, never a second copy
    // of the daily reports or their individual records.
    std::shared_ptr<const std::string> archiveIndex;
    std::string lostThrough;
    bool LocalOnly(std::string_view date) const { return !lostThrough.empty() && date <= lostThrough; }
};

struct AccountRecords : DailyRecords {
    skd_share::History history;
    Segments indexParts{};
    bool missingJournal{};
    std::int64_t resumedAt{}; // short drain window, scoped to this character
    int deleteStatus{};
    std::map<std::string, std::shared_ptr<const DailyRecords>> closing;
};

using PlayerRecords = std::map<std::string, AccountRecords>;

#include "history_view.hpp"

struct MapPage {
    struct Row { int species{}, special{}; std::string name; unsigned count{}; };
    bool settings{};
    std::uint32_t world{};
    std::uint64_t revision{};
    std::size_t page{}, capacity{}, total{};
    std::vector<Row> rows;
};

// Render-only snapshot. One rebuild per character/day or history revision.
struct Highlights {
    std::string owner, day;
    std::uint64_t revision{}, historyVersion{};
    std::array<std::size_t,8> times{};
    std::vector<std::string> first;
    std::size_t entries{};
    bool ready{};
};

struct Context : AccountRecords {
    explicit Context(const CabbirdHostApiV1* host) : text(host) {}

    cabbird::sdk::Localizer text;
    skd_push::Service push;
    std::unique_ptr<skd_draw::Context> draws;
    special_kibo::markers::Module markers;
    bool legacyMarkers{}, markersBound{};
    MapPage mapPage; // Render only. The journal revision covers day and account changes.
    std::set<std::string> drawGrants;
    std::weak_ptr<const gachatracker::Infos> drawInfos;
    std::string drawDay, drawAccount;
    std::uint64_t drawVersion{};
    const CabbirdCoreServiceV1* core{};
    const CabbirdUiServiceV1* ui{};
    const CabbirdWindowServiceV1* windows{};
    const CabbirdInputServiceV1* advisoryInput{};
    const CabbirdIl2CppServiceV2* il2cpp{};
    const CabbirdUnityMethodHookServiceV1* hooks{};
    const CabbirdStorageServiceV1* storage{};
    const CabbirdSchedulerServiceV1* scheduler{};
    CabbirdUnityMethodHookInfoV1 deathHookInfo{sizeof(CabbirdUnityMethodHookInfoV1)};
    std::array<CabbirdUnityMethodHookInfoV1, 9> receiptHooks{};
    std::uint64_t nextReceiptTry{};
    std::uint64_t nextDeathHookTry{};
    inline static std::atomic<Context*> active{};
    CabbirdGenerationHandleV1 window{};
    std::atomic<bool> running{};
    // Workers acquire transportMutex before mutex. Game and Draw never take it.
    // A request, its completion status and Close retries form a single operation.
    std::mutex transportMutex, noticeTransportMutex;
    skd_rank::Panel ranks;
    CabbirdGenerationHandleV1 panelEndpoint{};
    cabbird::plugins::panel_link::Selection openPanel{};
    std::atomic_bool panelWaiting{};
    std::uint64_t panelEpoch{},lastPanelTime{};
    std::mutex mutex;
    struct Export {
        int kind{};
        std::string owner, day, title, message;
        ::skd_export::Card card;
        skd_backup::Plan snapshot;
        std::vector<std::string> missing;
    };
    std::optional<Export> exportJob;
    std::string stateDirectory, exportNotice;
    std::vector<std::string> restoreCandidates;
    skd_backup::Plan restorePlan;
    skd_backup::Status restoreState{};
    bool exporting{}, exportSuccess{};
    int exportKind{};
    std::string client;
    GameClock clock;
    std::set<std::string> grants, declined;
    std::atomic<std::uint64_t> shareEpoch{1};
    std::chrono::steady_clock::time_point readyUntil{};
    // Duplicate additions get a brief chance to fill missing fields. Never
    // persist these deadlines or extend them on repeated packets.
    std::map<std::uint64_t, std::chrono::steady_clock::time_point> acquisitionUntil;
    HomeCatalog homeCatalog;
    bool manual{}, sending{}, storageError{}, settingsError{};
    bool earlyRequested{};
    int earlyRevision{};
    std::optional<skd_share::RewardSource> rewardRequest;
    std::optional<skd_share::RewardBatch> rewardPost;
    std::string rewardOwner, reportOwner, displayedAccount;
    std::vector<std::string> postedDates;
    std::string earlyPrompt;
    std::uint64_t earlyPromptEpoch{};
    std::atomic<bool> wildReadFailed{};
    skd_wild::Cursor wildCursor{};
    // Short-lived, account-local values only. No Unity references survive
    // callbacks. Never infer continuity from a previous process or login.
    std::vector<std::pair<std::uint64_t, std::uint32_t>> lastInventory;
    std::size_t refreshCursor{};
    struct Visible {
        int species{};
        unsigned special{};
        std::uint64_t spawn{};
        bool continuing{};
        std::chrono::steady_clock::time_point expires{};
    };
    std::map<std::pair<std::uint64_t, std::uint64_t>, Visible> visible;
    CabbirdGenerationHandleV1 networkTask{};
    std::unique_ptr<skd_share::Exchange> post;
    skd_share::SummaryQuery query;
    skd_notice::Service notices;
    DailyRecords::Segments noticeParts;
    int queryDays{7}, querySource{3};
    bool queryOpen{}, chooseSource{};
    struct PeerPanel {
        int period{30};
        std::optional<skd_share::PeerKey> selected;
        std::uint64_t guid{}, epoch{};
        std::size_t page{};
        bool all{}, requested{};
    } peerPane;
    std::optional<unsigned> completed;
    bool waiting{true};
    std::string account;
    PlayerRecords inactive;
    int skdPage{}, kiboPage{}, recordTab{1}, analysisTab{8};
    bool showSources{};
    std::size_t sightingsPage{};
    std::array<std::size_t, 4> recordPage{};
    std::uint64_t selectedCapture{}, selectedNormal{}, selectedEgg{};
    std::int32_t selectedLabor{};
    std::size_t atlasChoice{};
    int factorFilter{}, factorSpecies{};
    std::array<char, 128> factorQuery{};
    std::size_t factorPage{};
    std::uint64_t todayRevision{};
    int historyDays{7}, historySection{}, historyKind{-1}, historySource{}, historySort{};
    HistoryView historyView, memoryView;
    int memoryDays{-1};
    std::string detailDate;
    std::shared_ptr<const DailyRecords> detailRows;
    bool detailError{};
    int detailTab{};
    bool detailTrades{};
    std::optional<std::pair<std::string, std::string>> detailRequest;
    HatchSession hatching;
    // A result may be delivered during character login, before the worker
    // has opened that player's journal. These copies are never serialized.
    struct LoginHatch {
        HatchTimes times{};
        std::uint32_t egg{};
        skd_share::Egg sample;
    };
    std::map<std::uint64_t, LoginHatch> loginHatches;
    std::string loginOwner, loginDay;
    int hatchEgg{}, hatchMask{-2}, hatchSpecial{-1};
    std::array<char, 128> hatchQuery{}, eggQuery{};
    std::size_t hatchMaskPage{}, talentPage{};
    bool talentOpen{};
    int hatchSpecies{};
    bool chooseMask{}, oldKills{};
    std::size_t hatchPage{}, hatchSpeciesPage{};
    int aptitudeFilter{-1}, focusedSpecies{};
    std::size_t aptitudePage{}, summaryPage{}, summaryCapacity{}, fieldPage{};
    std::array<char, 128> aptitudeQuery{};
    std::array<char, 128> summaryQuery{};
    std::array<char, 512> wishlistText{};
    std::size_t summaryMode{}, wishPage{};
    bool summarySort{};
    Highlights highlights;
    cabbird::sdk::ConfigSaveQueue settings;
    std::mutex persistMutex;
    std::set<std::string> loadPlayers, savePlayers;
    std::deque<std::pair<std::string, std::string>> readSummaries;
    CabbirdGenerationHandleV1 persistTask{};
    bool persistStopping{};
    std::chrono::steady_clock::time_point nextPoll{}, nextWorldProbe{},nextPicker{};
    cabbird::plugins::native::Cache loginMetadata;
    bool worldCreated{};
};

void CABBIRD_CALL PersistTask(void* raw, CabbirdGenerationHandleV1 task) noexcept;
std::string SerializeLedger(const Ledger& ledger);
std::string SerializeCaptures(const std::vector<CaptureEntry>& captures, bool eggs, std::string_view date,
                              const std::set<std::uint64_t>* normalSeen = nullptr,
                              bool normalBaseline = false);

std::string PlayerPath(const std::string& id) { return "daily-" + id + ".json"; }
std::string PlayerKey(const Context& c, const std::string& id) {
    return (c.client.empty() ? "local" : c.client) + "-" + id;
}

enum class StateRead { Missing, Present, Failed };

StateRead ReadState(const CabbirdStorageServiceV1* storage, std::string_view path, std::string& output) {
    std::size_t size{};
    auto status = storage->read(storage->user, StringView(path), {nullptr, 0}, &size);
    if (status.code == CABBIRD_STATUS_V1_NOT_FOUND) return StateRead::Missing;
    if ((!Succeeded(status) && status.code != CABBIRD_STATUS_V1_BUFFER_TOO_SMALL) || size == 0)
        return StateRead::Failed;
    output.resize(size);
    status = storage->read(storage->user, StringView(path),
        {reinterpret_cast<std::uint8_t*>(output.data()), output.size()}, &size);
    if (!Succeeded(status) || size == 0 || size > output.size()) {
        output.clear();
        return StateRead::Failed;
    }
    output.resize(size);
    return StateRead::Present;
}

// The host accepts at most 4 MiB per storage item. A busy day of sightings
// plus detailed captures may exceed that, even when its wire summary is tiny.
// Keep small documents as-is. For a large one publish the directory last, so
// interruption cannot leave a mixture of old and new pages visible.
constexpr std::size_t kHistoryLimit = 32u * 1024u * 1024u;
constexpr std::size_t kStatePage = 4u * 1024u * 1024u;
std::string SegmentPath(const std::string& path, unsigned slot, std::size_t offset) {
    return path + "." + std::to_string(slot) + "." + std::to_string(offset / kStatePage);
}

nlohmann::json ArchiveDocument(std::string_view bytes);

bool ReadSegments(Context& c, const std::string& path, DailyRecords& day, nlohmann::json& doc) {
    if (doc.at("version") != 2) return true;
    const auto bytes = doc.at("bytes").get<std::uint64_t>();
    const auto slot = doc.at("slot").get<unsigned>();
    if ((path.starts_with("history-") && bytes > kHistoryLimit) ||
        bytes <= kStatePage || slot > 1 || !doc.at("bytes").is_number_unsigned()) return false;
    std::string whole, part;
    while (whole.size() < bytes) {
        if (ReadState(c.storage, SegmentPath(path, slot, whole.size()), part) != StateRead::Present ||
            part.size() != (std::min)(kStatePage, bytes - whole.size())) return false;
        whole.append(part);
    }
    day.segments = {whole.size(), slot};
    doc = ArchiveDocument(whole);
    return true;
}

CabbirdStatusV1 WritePlayer(Context& c, const std::string& path,
                            DailyRecords::Segments& previous, std::string_view bytes) {
    const auto write = [&](const std::string& name, std::string_view data) {
        return c.storage->write_atomic(c.storage->user, StringView(name),
            {reinterpret_cast<const std::uint8_t*>(data.data()), data.size()});
    };
    const auto discard = [&](DailyRecords::Segments set) {
        if (!c.storage->remove) return;
        for (std::size_t i = 0; i < set.bytes; i += kStatePage)
            c.storage->remove(c.storage->user, StringView(SegmentPath(path, set.slot, i)));
    };
    DailyRecords::Segments next{};
    std::string directory;
    if (bytes.size() > kStatePage) {
        next.slot = 1u - previous.slot;
        while (next.bytes < bytes.size()) {
            const auto part = bytes.substr(next.bytes, kStatePage);
            const auto result = write(SegmentPath(path, next.slot, next.bytes), part);
            if (!Succeeded(result)) {
                discard(next);
                return result;
            }
            next.bytes += part.size();
        }
        directory = nlohmann::json{{"version", 2}, {"slot", next.slot}, {"bytes", next.bytes}}.dump();
        bytes = directory;
    }
    const auto result = write(path, bytes);
    if (Succeeded(result)) std::swap(previous, next);
    discard(next);
    return result;
}

void LogPersistFailure(Context& c, std::string_view path, std::uint32_t code,
                       std::string_view operation = "write") noexcept {
    try {
        if (!c.core || !c.core->log) return;
        const std::string message = "SpecialKiboDaily storage " + std::string(operation) + " failed for " + std::string(path) +
            " (status " + std::to_string(code) + ")";
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView(message));
    } catch (...) {}
}

bool HasPendingWrites(const Context& c) noexcept {
    return c.exportJob || c.detailRequest || !c.readSummaries.empty() || !c.loadPlayers.empty() || !c.savePlayers.empty();
}

// Called with persistMutex held, including when replacing a completed task.
void SchedulePersistLocked(Context& c, std::uint32_t delay) noexcept {
    if (c.persistStopping || c.persistTask.id || !HasPendingWrites(c)) return;
    CabbirdGenerationHandleV1 task{};
    const auto status = c.scheduler->schedule(c.scheduler->user, delay, PersistTask, &c, &task);
    if (Succeeded(status) && task.id) c.persistTask = task;
    else LogPersistFailure(c, "pending state", status.code, "schedule");
}

auto EggState(const auto& entries) {
    auto rows = nlohmann::json::array();
    for (const auto& [id, egg] : entries) rows.push_back({id, egg.id, egg.mask});
    return rows;
}

void ReadEggState(auto& entries, const nlohmann::json& rows) {
    using Key = typename std::remove_reference_t<decltype(entries)>::key_type;
    for (const auto& row : rows) {
        if (!row.is_array() || row.size() != 3 || !row[0].is_number_unsigned()) continue;
        const auto id = row[0].get<std::uint64_t>();
        const skd_share::Egg egg{row[1].get<int>(), row[2].get<int>()};
        if (id && std::in_range<Key>(id) && egg.Valid()) entries.emplace(static_cast<Key>(id), egg);
    }
}

// All three categories for a player share a single atomic document. This
// keeps the hatch list and the seen GUIDs in sync across a failed write.
std::string SerializePlayer(const DailyRecords& day, std::string_view client = {}) {
    return nlohmann::json{
        {"version", 1}, {"baseline", day.ledger.baseline}, {"baselineCount", day.baselineCount},
        {"needsBaseline", day.importedBaseline}, {"dayZone", day.dayZone}, {"clearSerial", day.clearSerial},
        {"lostThrough", day.lostThrough},
        {"archiveIndex", day.archiveIndex ? *day.archiveIndex : std::string{}},
        {"pullQueue", day.pulls.State()}, {"openingQueue", day.openings.State()},
        {"memories", day.memories}, {"batches", day.batches.Save()}, {"souls", day.soulNames}, {"client", client}, {"community", skd_share::LocalState(day.community)},
        {"species", day.speciesNames}, {"eggNames", day.eggNames}, {"factors", day.factorNames},
        {"talentLabels", day.talentLabels},
        {"pendingSources", day.pendingSources}, {"pendingPlaces", day.pendingPlaces}, {"carried", day.carried},
        {"pendingHatchTimes", day.pendingHatchTimes},
        {"pendingEggs", EggState(day.pendingEggs)}, {"incubating", EggState(day.incubating)},
        {"ledger", SerializeLedger(day.ledger)},
        {"normal", SerializeCaptures(day.normalCaptures, false, day.normalDate, &day.normalSeen, day.normalBaseline)},
        {"unknown", SerializeCaptures(day.unknownCaptures, false, day.normalDate)},
        {"eggs", SerializeCaptures(day.eggCaptures, true, day.eggDate)}
    }.dump();
}

void SavePlayer(Context&, std::uint32_t);
bool LoadLedger(DailyRecords&, std::string_view) noexcept;
bool LoadNormalCaptures(DailyRecords&, std::string_view) noexcept;
bool LoadEggCaptures(DailyRecords&, std::string_view) noexcept;
#include "history_store.hpp"

bool ReadPlayer(Context& c, const std::string& key);
void WakeCommunity(Context& c);

#include "export_data.hpp"
#include "journal_files.hpp"

bool FlushPersist(Context& c) {
    std::optional<Context::Export> job;
    std::set<std::string> loadPlayers, savePlayers;
    std::optional<std::pair<std::string, std::string>> requested;
    std::vector<std::pair<std::string, std::string>> summaries;
    {
        std::scoped_lock lock(c.persistMutex);
        if (!c.persistStopping) {
            requested.swap(c.detailRequest);
            while (summaries.size() < 8 && !c.readSummaries.empty()) {
                summaries.push_back(std::move(c.readSummaries.front()));
                c.readSummaries.pop_front();
            }
        }
        job.swap(c.exportJob);
        loadPlayers.swap(c.loadPlayers);
        savePlayers.swap(c.savePlayers);
    }
    if (job && job->kind!=9) RunExport(c, *job);
    for (const auto& id : loadPlayers) {
        bool loaded{};
        try { loaded = ReadPlayer(c, id); } catch (...) {}
        // Never overwrite an unreadable file with an empty day. A later
        // scan may request another read once the storage error is fixed.
        if (!loaded) LogPersistFailure(c, "player history", CABBIRD_STATUS_V1_FAILED, "read");
    }
    if (requested) ReadHistoryDetail(c, requested->first, requested->second);
    for (const auto& [id, date] : summaries) ReadHistorySummary(c, id, date);
    if (!summaries.empty()) {
        std::scoped_lock lock(c.mutex);
        WakeCommunity(c);
    }
    for (auto it = savePlayers.begin(); it != savePlayers.end();) {
        auto status = MakeStatus(CABBIRD_STATUS_V1_FAILED);
        try {
            DailyRecords day;
            HistoryWrite history;
            const auto records = [&]() -> AccountRecords& {
                return *it == c.account ? static_cast<AccountRecords&>(c) : c.inactive.at(*it);
            };
            const auto key = PlayerKey(c, *it);
            bool prepared = true;
            {
                std::scoped_lock lock(c.mutex);
                auto& current = records();
                for (auto& [date, report] : current.community.reports)
                    prepared &= report.Prepare(key, date, skd_share::Channel::Kibo);
                prepared &= current.pulls.Prepare(key, skd_share::Channel::Pulls) &&
                    current.openings.Prepare(key, skd_share::Channel::Memories);
                prepared &= history.Take(current, key);
                day = current;
            }
            // Publish the closed day and its receipt first. A failed close
            // leaves the old active file intact for recovery on next launch.
            status = prepared ? history.Save(c, key, day) : MakeStatus(CABBIRD_STATUS_V1_FAILED);
            if (Succeeded(status)) {
                auto bytes = SerializePlayer(day, c.client);
                // Frequent updates use fast compression. Keep the existing
                // segmented plain format for files above the decode limit.
                if (bytes.size() >= 16 * 1024 && bytes.size() <= kHistoryLimit)
                    bytes = ArchiveBytes(std::move(bytes), 1);
                status = WritePlayer(c, PlayerPath(key), day.segments, bytes);
            }
            const bool dayWritten = Succeeded(status);
            if (dayWritten) status = history.Purge(c, key, day.community);
            std::scoped_lock lock(c.mutex);
            history.Done(records(), Succeeded(status));
            if (dayWritten) {
                records().segments = day.segments;
                records().archiveIndex = day.archiveIndex;
            }
            if (*it == c.account) c.storageError = !Succeeded(status);
            if (Succeeded(status)) {
                records().pulls.Saved(day.pulls);
                records().openings.Saved(day.openings);
                auto& reports = records().community.reports;
                for (const auto& [date, saved] : day.community.reports) {
                    auto live = reports.find(date);
                    if (live != reports.end() && live->second.id == saved.id &&
                        live->second.revision == saved.revision && live->second.next == saved.next &&
                        live->second.earlyOrigin == saved.earlyOrigin && live->second.earlyAt == saved.earlyAt &&
                        live->second.earlyCleared == saved.earlyCleared && live->second.sent == saved.sent)
                        live->second.durable = true;
                }
                // New sightings can arrive at every scan. Wake on the
                // completed write, before the next revision becomes dirty.
                if (*it == c.account) WakeCommunity(c);
            }
        } catch (...) {
            status = MakeStatus(CABBIRD_STATUS_V1_FAILED);
            std::scoped_lock lock(c.mutex);
            if (*it == c.account) {
                c.storageError = true;
                if (c.deleteStatus == 1) c.deleteStatus = -1;
            }
        }
        if (Succeeded(status)) it = savePlayers.erase(it);
        else {
            LogPersistFailure(c, "player history", status.code);
            ++it;
        }
    }
    if (job && job->kind==9) {
        if (savePlayers.empty()) RunExport(c,*job);
        else {
            std::scoped_lock lock(c.mutex);
            c.exporting=false;
            if (c.account==job->owner) { c.exportSuccess=false; c.exportNotice="-"; }
        }
    }
    if (savePlayers.empty()) return true;
    std::scoped_lock lock(c.persistMutex);
    c.savePlayers.merge(savePlayers);
    return false;
}

void CABBIRD_CALL PersistTask(void* raw, CabbirdGenerationHandleV1 task) noexcept {
    auto& c = *static_cast<Context*>(raw);
    bool saved{};
    try {
        saved = FlushPersist(c);
    } catch (...) { LogPersistFailure(c, "pending state", CABBIRD_STATUS_V1_FAILED); }
    try {
        std::scoped_lock lock(c.persistMutex);
        if (c.persistTask.id != task.id || c.persistTask.generation != task.generation) return;
        c.persistTask = {};
        SchedulePersistLocked(c, saved ? 0u : 1000u);
    } catch (...) { LogPersistFailure(c, "pending state", CABBIRD_STATUS_V1_FAILED, "schedule"); }
}

void SavePlayer(Context& c, std::uint32_t delay = 0) {
    std::scoped_lock lock(c.persistMutex);
    c.savePlayers.insert(c.account);
    SchedulePersistLocked(c, delay);
}

#include "community_worker.hpp"
#include "rank_worker.hpp"
#include "notice_worker.hpp"
#include "panel_receive.hpp"
#include "notice_delivery.hpp"

// A confirmed opening is independent of the banner history and never
// contributes to the 50-pull threshold.
void RefreshRewards(Context& c) {
    ++c.todayRevision;
    if (c.memories.empty() || c.clearSerial || c.LocalOnly(c.ledger.date) ||
        c.history.drawExcluded.contains(c.ledger.date)) return;
    skd_share::DrawRows rows;
    skd_share::AppendMemories(rows, c.memories);
    if (c.openings.Put(c.ledger.date, rows, c.dayZone)) RecordDailyUse(c, 6);
}

std::string EncodeCaptureDetails(const CaptureEntry& entry) {
    nlohmann::json details{
        {"gradeLetter", entry.gradeLetter}, {"gradeLevels", entry.gradeLevels},
        {"speed", entry.speed}, {"baseSpeed", entry.baseSpeed}, {"catchItem", entry.catchItem},
        {"height", entry.height}, {"bodyType", entry.bodyType}, {"petStage", entry.petStage},
        {"races", entry.races}, {"elements", entry.elements},
        {"raceNames", entry.raceNames}, {"elementNames", entry.elementNames},
        {"factorNames", entry.factorNames}, {"factorInnate", entry.factorInnate},
        {"talentNames", entry.talentNames}, {"talentDescriptions", entry.talentDescriptions},
        {"laborGrades", entry.laborGrades},
    };
    if (!entry.talentIds.empty()) details["talentIds"]=entry.talentIds;
    if (entry.initialSnapshot) details["initialSnapshot"] = true;
    if (entry.initialSnapshot && !entry.initialGenes.empty()) details["initialGenes"]=entry.initialGenes;
    if (!entry.talentLevels.empty()) details["talentLevels"] = entry.talentLevels;
    if (entry.catchLevel) details["catchLevel"] = *entry.catchLevel;
    if (entry.verifiedCard) details["verifiedCard"] = true;
    if (entry.suppressMissing) details["suppressMissing"] = true;
    if (!entry.initialGrade.empty()) details["initialGrade"] = entry.initialGrade;
    if (!entry.initialAptitude.Empty())
        details["initialAptitude"] = {entry.initialAptitude.crown, entry.initialAptitude.levels};
    if (entry.currentCrown) details["currentCrown"] = entry.currentCrown;
    if (entry.bossCaptured) details["bossCaptured"] = true;
    if (entry.receipt != AcquisitionSource::Unknown) details["receipt"] = entry.receipt;
    if (entry.hatchObserved || entry.hatchFinish)
        details["hatchTimes"] = {entry.hatchStart, entry.hatchFinish, entry.hatchObserved};
    if (!entry.speciesName.empty()) details["species"] = entry.speciesName;
    if (entry.initialFactor) details["firstFactor"] = {*entry.initialFactor, entry.initialFactorName};
    if (entry.currentFactor) details["latestFactor"] = {*entry.currentFactor, entry.currentFactorName};
    if (entry.latestVariant) details["latestVariant"] = *entry.latestVariant;
    if (entry.hasSix) {
        auto& six = details["six"] = nlohmann::json::array();
        for (const auto& stat : entry.six) six.push_back({stat.base, stat.extra});
    }
    return details.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

void DecodeCaptureDetails(CaptureEntry& entry, std::string_view encoded) {
    const auto details = nlohmann::json::parse(encoded);
    details.at("gradeLetter").get_to(entry.gradeLetter);
    details.at("gradeLevels").get_to(entry.gradeLevels);
    details.at("speed").get_to(entry.speed);
    details.at("baseSpeed").get_to(entry.baseSpeed);
    details.at("catchItem").get_to(entry.catchItem);
    entry.verifiedCard = details.value("verifiedCard", false);
    entry.suppressMissing = details.value("suppressMissing", false);
    entry.bossCaptured = details.value("bossCaptured", false);
    entry.initialGrade = details.value("initialGrade", "");
    entry.currentCrown = details.value("currentCrown", 0);
    if (const auto it = details.find("initialAptitude"); it != details.end()) {
        it->at(0).get_to(entry.initialAptitude.crown);
        it->at(1).get_to(entry.initialAptitude.levels);
        if (!entry.initialAptitude.Valid()) throw std::runtime_error("Invalid initial aptitude");
    }
    entry.receipt = details.value("receipt", AcquisitionSource::Unknown);
    if (const auto times = details.find("hatchTimes"); times != details.end()) {
        times->at(0).get_to(entry.hatchStart);
        times->at(1).get_to(entry.hatchFinish);
        times->at(2).get_to(entry.hatchObserved);
    }
    entry.speciesName = details.value("species", "");
    if (const auto it = details.find("firstFactor"); it != details.end()) {
        entry.initialFactor = it->at(0).get<int>();
        it->at(1).get_to(entry.initialFactorName);
    }
    if (const auto it = details.find("latestFactor"); it != details.end()) {
        entry.currentFactor = it->at(0).get<int>();
        it->at(1).get_to(entry.currentFactorName);
    }
    if (const auto it = details.find("latestVariant"); it != details.end()) entry.latestVariant = it->get<std::uint32_t>();
    details.at("height").get_to(entry.height);
    details.at("bodyType").get_to(entry.bodyType);
    details.at("petStage").get_to(entry.petStage);
    details.at("races").get_to(entry.races);
    details.at("elements").get_to(entry.elements);
    details.at("raceNames").get_to(entry.raceNames);
    details.at("elementNames").get_to(entry.elementNames);
    details.at("factorNames").get_to(entry.factorNames);
    details.at("factorInnate").get_to(entry.factorInnate);
    details.at("talentNames").get_to(entry.talentNames);
    entry.talentIds = details.value("talentIds", std::vector<int>{});
    details.at("talentDescriptions").get_to(entry.talentDescriptions);
    entry.laborGrades = details.value("laborGrades", skd_share::LaborGrades{});
    entry.initialSnapshot = details.value("initialSnapshot", false);
    if (entry.initialSnapshot && details.contains("initialGenes")) {
        auto ids=details.at("initialGenes").get<std::vector<int>>();
        if (ids.size()<=8 && std::ranges::is_sorted(ids) && std::adjacent_find(ids.begin(),ids.end())==ids.end() &&
            std::ranges::all_of(ids,[](int n){return n>0;})) entry.initialGenes=std::move(ids);
    }
    entry.talentLevels = details.value("talentLevels", std::vector<int>{});
    if (entry.initialSnapshot) {
        const auto integer = [](const nlohmann::json& n) { return n.is_number_unsigned() && n <= INT32_MAX; };
        for (const auto* field : {"talentIds", "talentLevels"})
            if (details.contains(field) && !std::ranges::all_of(details.at(field), integer))
                throw std::runtime_error("Invalid talent number");
        if (details.contains("laborGrades")) for (const auto& pair : details.at("laborGrades"))
            if (!pair.is_array() || pair.size() != 2 || !integer(pair.at(0)) || !integer(pair.at(1)))
                throw std::runtime_error("Invalid job score");
        if (entry.talentIds.size() > 16 || !std::ranges::all_of(entry.talentIds, skd_share::TalentId) ||
            entry.talentIds.size() != entry.talentNames.size() ||
            entry.talentIds.size() != entry.talentDescriptions.size())
            throw std::runtime_error("Invalid talent metadata");
    }
    if ((!entry.talentLevels.empty() && (entry.talentLevels.size() != entry.talentNames.size() ||
         std::ranges::any_of(entry.talentLevels, [](int level) { return level < 0; }))) ||
        (entry.initialSnapshot && entry.laborGrades != skd_share::LaborSet(entry.laborGrades)))
        throw std::runtime_error("Invalid acquisition details");
    if (const auto level = details.find("catchLevel"); level != details.end())
        entry.catchLevel = level->get<std::uint32_t>();
    if (const auto six = details.find("six"); six != details.end()) {
        if (!six->is_array() || six->size() != entry.six.size())
            throw std::runtime_error("Invalid six-stat capture snapshot");
        for (std::size_t i{}; i < entry.six.size(); ++i) {
            const auto pair = six->at(i).get<std::array<float, 2>>();
            entry.six[i] = {pair[0], pair[1]};
        }
        entry.hasSix = true;
    }
}

std::string SerializeLedger(const Ledger& ledger) {
    std::ostringstream out;
    out << "SKD5 " << ledger.date << " " << ledger.total;
    for (const auto count : ledger.exact) out << " " << count;
    out << " " << ledger.normalKills << " " << ledger.eliteKills << " " << ledger.bossKills
        << " " << ledger.seen.size() << "\n";
    for (const auto guid : ledger.seen) out << guid << "\n";
    for (const auto& entry : ledger.captures) {
        out << "CAPTURE\t" << entry.guid << "\t" << entry.configId << "\t" << entry.special << "\t"
            << entry.caughtAt << "\t" << entry.lv << "\t" << entry.exp << "\t" << entry.rank << "\t"
            << entry.favorLv << "\t" << entry.favorVal << "\t" << entry.grade << "\t"
            << entry.name << "\t" << entry.desc << "\t" << EncodeCaptureDetails(entry) << "\n";
    }
    return out.str();
}

bool LoadLedger(DailyRecords& c, std::string_view bytes) noexcept {
    try {
        std::istringstream in{std::string(bytes)};
        std::string magic, date;
        std::uint64_t total{};
        std::array<std::uint64_t, 5> exact{};
        std::uint64_t normalKills{}, eliteKills{}, bossKills{};
        std::size_t count{};
        if (!(in >> magic >> date >> total)) return false;
        if (magic == "SKD5" || magic == "SKD4") {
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
                const bool hasSource = magic == "SKD4" && fields.size() == 13u;
                if (!hasSource && fields.size() != (magic == "SKD5" ? 13u : 12u)) return false;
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
                    if (magic == "SKD5") DecodeCaptureDetails(entry, fields[12]);
                    else if (hasSource) {
                        if (fields[12] == "egg") entry.catchLevel = 0u;
                        else if (fields[12] == "wild") entry.catchLevel = 1u;
                        else if (fields[12] != "unknown") return false;
                    }
                    captures.push_back(std::move(entry));
                } catch (...) { return false; }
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

std::string SerializeCaptures(const std::vector<CaptureEntry>& captures, bool eggs, std::string_view date,
                              const std::set<std::uint64_t>* normalSeen, bool normalBaseline) {
    std::ostringstream out;
    if (eggs) out << "SKE2 " << date << '\n';
    else {
        const auto& seen = normalSeen ? *normalSeen : std::set<std::uint64_t>{};
        out << "SKN3 " << date << ' ' << (normalBaseline ? 1 : 0) << ' ' << seen.size() << '\n';
        for (const auto guid : seen) out << "SEEN\t" << guid << '\n';
    }
    for (const auto& entry : captures)
        out << (eggs ? "ECAP\t" : "NCAP\t") << entry.guid << '\t' << entry.configId << '\t' << entry.lv << '\t'
            << entry.exp << '\t' << entry.rank << '\t' << entry.favorLv << '\t'
            << entry.favorVal << '\t' << entry.grade << '\t' << entry.caughtAt << '\t'
            << entry.name << '\t' << entry.desc << '\t' << EncodeCaptureDetails(entry) << '\n';
    return out.str();
}

bool LoadNormalCaptures(DailyRecords& c, std::string_view bytes) noexcept {
    try {
        std::istringstream in{std::string(bytes)};
        std::string magic;
        if (!std::getline(in, magic)) return false;
        const bool persistedSeen = magic.starts_with("SKN3 ");
        const bool dated = magic.starts_with("SKN2 ") && magic.size() == 15u;
        const bool detailed = dated || persistedSeen;
        if (!detailed && magic != "SKN1") return false;
        std::string date = dated ? magic.substr(5) : std::string{};
        bool hasBaseline{};
        std::set<std::uint64_t> seen;
        std::vector<CaptureEntry> captures;
        if (persistedSeen) {
            std::istringstream header(magic);
            std::string version;
            unsigned baseline{};
            std::size_t count{};
            if (!(header >> version >> date >> baseline >> count) || version != "SKN3" ||
                (baseline != 0u && baseline != 1u) || date.size() != 10u || count > 1000000u)
                return false;
            std::string extra;
            if (header >> extra) return false;
            hasBaseline = baseline != 0u;
            for (std::size_t i{}; i < count; ++i) {
                std::string seenLine;
                std::uint64_t guid{};
                if (!std::getline(in, seenLine) || seenLine.rfind("SEEN\t", 0) != 0) return false;
                const auto digits = std::string_view(seenLine).substr(5);
                const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), guid);
                if (error != std::errc{} || end != digits.data() + digits.size() || guid == 0u) return false;
                seen.insert(guid);
            }
        }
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
            if (fields.size() != (detailed ? 12u : 11u)) return false;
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
                if (detailed) DecodeCaptureDetails(entry, fields[11]);
                captures.push_back(std::move(entry));
            } catch (...) { return false; }
        }
        c.normalDate = std::move(date);
        c.normalBaseline = hasBaseline;
        c.normalSeen = std::move(seen);
        c.normalCaptures = std::move(captures);
        return true;
    } catch (...) { return false; }
}

bool LoadEggCaptures(DailyRecords& c, std::string_view bytes) noexcept {
    try {
        std::istringstream in{std::string(bytes)};
        std::string magic;
        if (!std::getline(in, magic)) return false;
        const bool detailed = magic.starts_with("SKE2 ") && magic.size() == 15u;
        if (!detailed && magic != "SKE1") return false;
        std::string date = detailed ? magic.substr(5) : std::string{};
        std::vector<CaptureEntry> captures;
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
            if (fields.size() != (detailed ? 12u : 11u)) return false;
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
                if (detailed) DecodeCaptureDetails(entry, fields[11]);
                captures.push_back(std::move(entry));
            } catch (...) { return false; }
        }
        c.eggDate = std::move(date);
        c.eggCaptures = std::move(captures);
        return true;
    } catch (...) { return false; }
}

bool ReadJournal(Context& c, const std::string& key, DailyRecords& data) {
    const auto path = PlayerPath(key);
    std::string bytes;
    const auto state = ReadState(c.storage, path, bytes);
    if (state == StateRead::Failed) return false;
    if (state == StateRead::Present) {
        auto player = ArchiveDocument(bytes);
        if (!ReadSegments(c, path, data, player)) return false;
        if (player.at("version") != 1 ||
            !LoadLedger(data, player.at("ledger").get_ref<const std::string&>()) ||
            !LoadNormalCaptures(data, player.at("normal").get_ref<const std::string&>()) ||
            !LoadEggCaptures(data, player.at("eggs").get_ref<const std::string&>()) ||
            data.normalDate != data.ledger.date || data.eggDate != data.ledger.date) return false;
        data.ledger.baseline = player.at("baseline").get<bool>();
        data.baselineCount = player.at("baselineCount").get<std::uint64_t>();
        if (player.contains("unknown")) {
            DailyRecords pending;
            if (!LoadNormalCaptures(pending, player.at("unknown").get_ref<const std::string&>()) ||
                pending.normalDate != data.ledger.date) return false;
            data.unknownCaptures = std::move(pending.normalCaptures);
        }
        if (player.contains("community") && player.at("community").value("version", 0) == 2) {
            if (player.value("client", "") != c.client) return false;
            data.community = skd_share::Restore(player.at("community"), data.ledger.date);
            data.lostThrough = player.value("lostThrough", "");
            if (!data.lostThrough.empty() && !skd_share::Date(data.lostThrough)) return false;
            if (auto index = player.value("archiveIndex", ""); !index.empty())
                data.archiveIndex = std::make_shared<const std::string>(std::move(index));
            if (player.contains("pullQueue") && !data.pulls.Read(player.at("pullQueue"), skd_share::RewardSource::Pulls)) return false;
            if (player.contains("openingQueue") && !data.openings.Read(player.at("openingQueue"), skd_share::RewardSource::Memories)) return false;
            if (player.contains("souls")) player.at("souls").get_to(data.soulNames);
            if (player.contains("memories")) player.at("memories").get_to(data.memories);
            if (player.contains("batches")) data.batches.Load(player.at("batches"));
            if (player.contains("species")) player.at("species").get_to(data.speciesNames);
            if (player.contains("eggNames")) player.at("eggNames").get_to(data.eggNames);
            if (player.contains("factors")) player.at("factors").get_to(data.factorNames);
            if (player.contains("talentLabels")) player.at("talentLabels").get_to(data.talentLabels);
            data.importedBaseline = player.value("needsBaseline", false);
            data.dayZone = player.value("dayZone", 99);
            data.clearSerial = player.value("clearSerial", 0u);
            if (player.contains("pendingSources")) player.at("pendingSources").get_to(data.pendingSources);
            if (player.contains("pendingPlaces")) player.at("pendingPlaces").get_to(data.pendingPlaces);
            if (player.contains("pendingHatchTimes")) player.at("pendingHatchTimes").get_to(data.pendingHatchTimes);
            if (player.contains("pendingEggs")) ReadEggState(data.pendingEggs, player.at("pendingEggs"));
            if (player.contains("incubating")) ReadEggState(data.incubating, player.at("incubating"));
            if (player.contains("carried")) player.at("carried").get_to(data.carried);
        } else data.importedBaseline = true;
    }
    return true;
}

bool ReadPlayer(Context& c, const std::string& key) {
    AccountRecords data;
    const auto clientKey = PlayerKey(c, key);
    if (!ReadJournal(c, clientKey, data) || !ReadHistory(c, clientKey, data)) return false;
    std::scoped_lock lock(c.mutex);
    if (c.account != key) {
        // An empty storage slot is normal on first login. A surviving index
        // or a decision scoped to this same character proves prior use.
        data.missingJournal = data.ledger.date.empty() && (data.history.saved ||
            c.grants.contains(clientKey) || c.declined.contains(clientKey) || c.drawGrants.contains(clientKey));
        const auto [loaded, inserted] = c.inactive.try_emplace(key, std::move(data));
        const auto& history = loaded->second.history;
        if (inserted && (history.remaining || history.revision != history.saved)) {
            std::scoped_lock persist(c.persistMutex);
            if (history.revision != history.saved) c.savePlayers.insert(key);
            for (const auto& [date, summary] : history.days)
                if (!summary) c.readSummaries.emplace_back(key, date);
            SchedulePersistLocked(c, 0u);
        }
    }
    return true;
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

bool ReadStoredSixStats(rt::Runtime& r, rt::Object* pet, CaptureEntry& entry) noexcept {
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
    return false;
}
bool ReadSixStats(rt::Runtime& r, rt::Object* pet, CaptureEntry& entry) noexcept {
    if(!pet)return false;
    if(ReadStoredSixStats(r,pet,entry)&&!MeasuredSix(entry).empty())return true;
    entry.hasSix=false;
    if(CalculateSixStats(r,pet,entry)&&!MeasuredSix(entry).empty())return true;
    entry.hasSix=false;
    return false;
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
        auto* method = r.TryMethod(r.ClassOf(store), "GetPetGradeNew",
            "System.ValueTuple<System.Int32,System.Int32>", {"System.UInt64"});
        if (!method) return {};
        std::uint64_t id = guid;
        auto* result = r.Invoke(method, store, {&id});
        if (!result) return {};
        const int rank = r.Read<std::int32_t>(result, "Item2", "System.Int32");
        if (rank < 1 || rank > 9) return {};
        return std::string(skd_share::Letters[rank - 1]);
    } catch (...) { return {}; }
}

std::string GradePrefix(const CaptureEntry& entry) {
    return entry.gradeLetter.empty() ? std::string{} : entry.gradeLetter + " ";
}

std::string TableName(rt::Runtime& r, rt::Object* row) noexcept {
    try {
        auto* name = r.GetProperty(row, "name", "Lens.Gameplay.Modules.BigWorld.Config.LangString");
        return r.ReadString(r.GetProperty(name, "value", "System.String")).value_or("");
    } catch (...) { return {}; }
}

// A missing table row can be returned as a default TDPet value. Only
// attach its name and other catalog details after matching the id.
rt::Object* SpeciesData(rt::Runtime& r, std::int32_t id, const CabbirdMethodInfoV1* get = nullptr) noexcept {
    try {
        if (id <= 0) return nullptr;
        if (!get) get = r.Method("Azur.Gameplay.Table.TDPetTable", "GetData",
            "Azur.Gameplay.Table.TDPet", {"System.Int32", "System.Boolean"}, true);
        bool show{};
        auto* row = r.Invoke(get, nullptr, {&id, &show});
        if (row && r.PropertyValue<std::int32_t>(row, "id") == id) return row;
    } catch (...) {}
    return nullptr;
}

// Use native species names even when the individual has a custom nickname
// or is no longer in the inventory. Never ask Render to access a game table.
void ResolveSpecies(Context& c, rt::Runtime& r, const std::vector<skd_wild::Seen>& sightings,
                    const std::map<std::uint64_t, CaptureEntry>& captures) {
    std::set<int> pending;
    {
        std::scoped_lock lock(c.mutex);
        const auto add = [&](int species) {
            if (species > 0 && pending.size() < 16 && !c.speciesNames.contains(species)) pending.insert(species);
        };
        for (const auto& [group, count] : c.community.totals) add(group.species);
        for (const auto& seen : sightings) add(seen.configId);
        for (const auto& [guid, entry] : captures) add(entry.configId);
    }
    if (pending.empty()) return;
    const auto* get = r.Method("Azur.Gameplay.Table.TDPetTable", "GetData",
        "Azur.Gameplay.Table.TDPet", {"System.Int32", "System.Boolean"}, true);
    std::map<int, std::string> names;
    for (int id : pending)
        if (auto* row = SpeciesData(r, id, get)) {
            auto label = TableName(r, row);
            if (!label.empty()) names.emplace(id, std::move(label));
        }
    std::scoped_lock lock(c.mutex);
    const auto previous = c.speciesNames.size();
    c.speciesNames.merge(names);
    if (c.speciesNames.size() != previous) ++c.todayRevision;
}

// "level" can reflect training. Only use it for an absent initLevel when
// the same PetBagInfo explicitly adds this pet and reports no mutation.
struct AxisReadings {
    std::array<bool, 6> seen{};
    skd_share::Aptitudes initial, current;
    void Add(std::uint32_t attr, std::uint32_t level, std::uint32_t original) {
        const auto pos = std::ranges::find(skd_share::Axes, attr);
        if (pos == skd_share::Axes.end()) return;
        const auto i = static_cast<std::size_t>(pos - skd_share::Axes.begin());
        current.levels[i] = !seen[i] && level <= 9 ? static_cast<int>(level) : 0;
        initial.levels[i] = !seen[i] && original <= 9 ? static_cast<int>(original) : 0;
        seen[i] = true;
    }
    void Apply(CaptureEntry& entry, int crown) const {
        entry.gradeLevels = current.levels;
        if (current.Complete() && crown >= 1 && crown <= 6) entry.currentCrown = crown;
        if (!initial.Complete()) return;
        entry.initialAptitude.levels = initial.levels;
        if (current.levels == initial.levels) {
            entry.initialGrade = entry.gradeLetter;
            entry.initialAptitude.crown = entry.currentCrown;
        } else {
            entry.initialGrade.clear();
            if (current.Complete()) {
                entry.initialFactor.reset();
                entry.initialFactorName.clear();
            }
        }
    }
};

void ReadAptitudes(rt::Runtime& r, rt::Object* pet, CaptureEntry& entry, bool atAddition) {
    AxisReadings axes;
    auto* list = r.Ref(pet, "comprehension", "System.Collections.Generic.List<Protocal.Cs.Comprehension>");
    for (auto* item : r.Items(list, 16u)) {
        if (!item) continue;
        const auto attr = r.PropertyValue<std::uint32_t>(item, "attrId");
        const auto level = r.PropertyValue<std::uint32_t>(item, "level");
        const bool provided = r.Value<bool>(r.Invoke(
            r.Method("Protocal.Cs.Comprehension", "ShouldSerializeInitLevel", "System.Boolean"), item));
        const auto original = provided ? r.PropertyValue<std::uint32_t>(item, "initLevel") : atAddition ? level : 0u;
        axes.Add(attr, level, original);
    }
    int crown{};
    if (axes.current.Complete()) {
        try {
            // Same method used by FlymsgPetCatalog.SetCrownIcon. Its weighting
            // depends on the species. Do not substitute an average of six axes.
            const auto* resolver = r.Method("Lens.Gameplay.UI.FlymsgPetCatalog", "GetPetTalentByGrade",
                "Azur.Gameplay.Table.TDPetTalent", {"Lens.Gameplay.UI.PetData"}, true);
            if (auto* row = r.Invoke(resolver, nullptr, {pet})) crown = r.PropertyValue<int>(row, "id");
        } catch (...) {}
    }
    axes.Apply(entry, crown);
}

#include "home_lookup.hpp"

void ReadPetExtras(rt::Runtime& r, rt::Object* pet, rt::Object* species, CaptureEntry& entry,
                   bool atAddition,std::vector<int>* selectedGenes=nullptr) noexcept {
    try {
        entry.races.clear();
        entry.elements.clear();
        entry.raceNames.clear();
        entry.elementNames.clear();
        entry.factorNames.clear();
        entry.factorInnate.clear();
        entry.talentNames.clear();
        entry.talentIds.clear();
        entry.talentLevels.clear();
        entry.talentDescriptions.clear();
        entry.gradeLetter.clear();
        entry.gradeLevels.fill(0);
        std::vector<int> innateFactorIds;
        try {
            if (species && skd_share::Flash(entry.special)) entry.speciesName = TableName(r, species);
            auto* getter = species ? r.Api().v1.il2cpp_class_get_method_from_name(
                r.ClassOf(species), "get_petTalentDna", 0) : nullptr;
            auto* values = getter ? r.Invoke(getter, species) : nullptr;
            for (auto* item : r.Items(values, 16u))
                if (item) innateFactorIds.push_back(r.Value<std::int32_t>(item));
        } catch (...) {}
        try { entry.catchItem = r.Read<std::uint32_t>(pet, "catchItem", "System.UInt32"); } catch (...) {}
        try { entry.catchLevel = r.Read<std::uint32_t>(pet, "catchLevel", "System.UInt32"); } catch (...) {}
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
            auto* list = r.Ref(pet, "geneInfos", "System.Collections.Generic.List<Lens.Gameplay.UI.CNewGeneInfo>");
            auto* getData = r.Method("Azur.Gameplay.Table.TDPetDnaTable", "GetData", "Azur.Gameplay.Table.TDPetDna",
                                     {"System.Int32", "System.Boolean"}, true);
            std::map<int, int> rarities;
            bool complete = list != nullptr;
            for (auto* item : r.Items(list, 16u)) {
                if (!item) { complete = false; continue; }
                const auto geneId = r.Read<std::uint32_t>(item, "geneId", "System.UInt32");
                if (!geneId || geneId > INT32_MAX) { complete = false; continue; }
                int key = static_cast<int>(geneId);
                if (rarities.contains(key)) {complete=false;continue;}
                bool show = false;
                auto* row = r.Invoke(getData, nullptr, {&key, &show});
                if (!row || r.PropertyValue<int>(row, "id") != key) { complete = false; continue; }
                const int rarity = r.PropertyValue<int>(row, "rarity");
                rarities.emplace(key, rarity);
                auto name = TableName(r, row);
                if (rarity == 6 && skd_share::Flash(entry.special)) entry.currentFactorName = name;
                if (!name.empty()) {
                    entry.factorInnate.push_back(
                        std::find(innateFactorIds.begin(), innateFactorIds.end(),
                            static_cast<int>(geneId)) != innateFactorIds.end());
                    entry.factorNames.push_back(std::move(name));
                }
            }
            // Multiple rainbow genes cannot identify a *single* factor,
            // but a complete gene set is still usable for a private review.
            if (complete && (entry.initialSnapshot || selectedGenes) &&
                !rarities.empty() && rarities.size()<=8 && std::ranges::all_of(rarities,
                    [](const auto& row){return row.second>=1 && row.second<=6;})) {
                auto& dest=selectedGenes?*selectedGenes:entry.initialGenes;
                dest.clear();
                for(const auto& [id,_]:rarities)dest.push_back(id);
            }
            if (complete && skd_share::Flash(entry.special)) {
                entry.initialFactor = entry.currentFactor = skd_share::Classify(rarities);
                if (entry.currentFactor) entry.initialFactorName = entry.currentFactorName;
                else entry.currentFactorName.clear();
            }
        } catch (...) {}
        try {
            if (species) {
                auto readInt = [&](const char* method, int& value) {
                    auto* call = r.TryMethod(r.ClassOf(species), method, "System.Int32");
                    if (!call) return;
                    auto* boxed = r.Invoke(call, species);
                    if (boxed) value = r.Value<std::int32_t>(boxed);
                };
                readInt("get_size", entry.height);
                readInt("get_bodyType", entry.bodyType);
                readInt("get_petStage", entry.petStage);
                auto readIntList = [&](const char* method, std::vector<std::int32_t>& list) {
                    auto* call = r.TryMethod(r.ClassOf(species), method, "@ref");
                    auto* values = call ? r.Invoke(call, species) : nullptr;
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
        // Inventory refreshes may still correct identity or factor evidence.
        // The explicit picker uses a temporary object, never a journal row.
        if (!entry.initialSnapshot && !selectedGenes) return;
        try {
            auto* getter = r.Method(r.ClassOf(pet), "GetLaborInfoList",
                "System.Collections.Generic.List<Protocal.Cs.laborInfo>");
            skd_share::LaborGrades grades;
            for (auto* item : r.Items(r.Invoke(getter, pet), 16u)) {
                if (!item) { grades.clear(); break; }
                const auto id = r.PropertyValue<std::uint32_t>(item, "laborId");
                const auto grade = r.PropertyValue<std::uint32_t>(item, "laborGrade");
                grades.emplace_back(static_cast<int>(id), static_cast<int>(grade));
            }
            entry.laborGrades = skd_share::LaborSet(std::move(grades));
        } catch (...) {}
        try {
            if(selectedGenes){
                entry.talentIds=ReadTalentIds(r,pet);
                for(int id:entry.talentIds)entry.talentNames.push_back(LookupHomeTalent(r,id).name);
            }else ReadHomeTalents(r,pet,entry);
        } catch (...) {}
        entry.gradeLetter = ReadPetGradeLetter(r, entry.guid);
        if (atAddition) entry.initialGrade = entry.gradeLetter;
        try { ReadAptitudes(r, pet, entry, atAddition); } catch (...) {}
    } catch (...) {}
}

// The manager and the current player data can change at different times.
std::string CurrentPlayer(rt::Runtime& r, rt::Object*& mine) {
    auto* manager = r.Invoke(r.Method("Lens.Gameplay.Modules.Azur.AzurWorld", "get_playerMgr",
        "Azur.Gameplay.PlayerModule.PlayerManager", {}, true));
    if (!manager) return {};
    mine = r.GetProperty(manager, "myPlayerData", "Azur.Gameplay.PlayerModule.MyPlayerData");
    if (!mine) return {};
    const auto player = r.PropertyValue<std::uint32_t>(manager, "myPlayerId");
    const auto display = r.PropertyValue<std::uint64_t>(manager, "myDisplayPlayerId");
    if (!player || !display || r.PropertyValue<std::uint32_t>(mine, "playerId") != player ||
        r.PropertyValue<std::uint64_t>(mine, "displayPlayerId") != display) return {};
    return std::to_string(player) + "-" + std::to_string(display);
}

// A request can span the initial Worker read or an empty inventory poll.
// Keep only pending callbacks tied to the currently verified character.
void ResetHatchSession(Context& c, const std::string& owner) {
    auto requests = std::move(c.hatching.pending);
    c.hatching = {};
    const auto now = HatchSession::Clock::now();
    std::erase_if(requests, [&](const auto& item) {
        return owner.empty() || owner != item.second.owner || item.second.until <= now;
    });
    c.hatching.pending = std::move(requests);
}

// Called with c.mutex held. A new player's file is read on Worker before
// any inventory is accepted. Unidentified history is never adopted.
bool SelectPlayer(Context& c, const std::string& key) {
    if (!key.empty() && c.account == key) return true;
    c.acquisitionUntil.clear();
    if (!key.empty() && key!=c.account) c.notices.overlay.reset();
    DismissBrowser(c);
    PauseSharing(c);
    c.lastInventory.clear();
    c.visible.clear();
    if (key.empty() || c.loginOwner != key) c.loginHatches.clear();
    ResetHatchSession(c, key);
    c.waiting = true;
    if (key.empty()) return false;
    auto pending = c.inactive.find(key);
    if (pending == c.inactive.end()) {
        std::scoped_lock lock(c.persistMutex);
        c.loadPlayers.insert(key);
        SchedulePersistLocked(c, 0u);
        return false;
    }
    auto& active = static_cast<AccountRecords&>(c);
    if (!c.account.empty()) c.inactive.emplace(c.account, std::move(active));
    active = std::move(pending->second);
    c.inactive.erase(pending);
    c.account = key;
    c.homeCatalog.retries.clear();
    c.homeCatalog.finished.clear();
    for (const auto* entries : {&c.ledger.captures, &c.normalCaptures, &c.eggCaptures, &c.unknownCaptures})
        for (const auto& entry : *entries) c.homeCatalog.Queue(entry);
    c.exportNotice.clear();
    c.exportSuccess=false;
    c.restoreCandidates.clear();
    c.restorePlan={};
    c.detailError=false;
    c.drawAccount.clear();
    c.readyUntil={};
    c.detailDate.clear();
    c.detailRows.reset();
    ++c.todayRevision;
    c.wildCursor = {};
    c.refreshCursor = 0;
    c.storageError = false;
    return true;
}

struct InventoryItem {
    std::uint64_t guid{};
    std::uint32_t special{};
    rt::Object* pet{};
};

std::optional<std::vector<InventoryItem>> ReadInventory(rt::Runtime& r, rt::Object* mine) {
    auto* store = r.GetProperty(mine, "petData", "Lens.Gameplay.UI.PetStore");
    if (!store) return {};
    const auto* initialized = r.TryMethod("Lens.Gameplay.UI.BaseStore", "get_IsInitialized", "System.Boolean");
    if (initialized && !r.Value<bool>(r.Invoke(initialized, store))) return {};
    auto* getOwn = r.Method(r.ClassOf(store), "GetOwnPetDic",
        "System.Collections.Generic.Dictionary<System.UInt64,Lens.Gameplay.UI.PetData>");
    auto* own = r.Invoke(getOwn, store);
    if (!own) return {};
    const auto pets = r.Items(own, 4096u);
    if (pets.empty() && (!initialized || !skd_wild::WorldId(r))) return {};
    auto* petType = r.Class("Lens.Gameplay.UI.PetData");
    auto* specialField = r.Field(petType, "special", "Protocal.Cs.PetSpecialType");
    std::vector<InventoryItem> out;
    out.reserve(pets.size());
    for (auto* pet : pets) {
        if (!pet || !r.Is(pet, petType)) return {};
        const auto guid = r.Read<std::uint64_t>(pet, "guid", "System.UInt64");
        const auto special = r.Read<std::int32_t>(pet, specialField);
        // JP PetSpecialType 6 is undefined, not another variant.
        if (!guid) return {};
        if (special >= 0 && special <= 5) out.push_back({guid, static_cast<std::uint32_t>(special), pet});
    }
    if (out.empty() && !pets.empty()) return {};
    return out;
}

std::string PetDescription(rt::Runtime& r, rt::Object* row) noexcept {
    try {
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

// Inventory reads can be partial. Keep the recorded values needed when the
// pet is released or transferred out of the store.
bool RefreshCapture(CaptureEntry& saved, CaptureEntry fresh, bool isAddition = false) {
    fresh.caughtAt = saved.caughtAt;
    fresh.hatchStart = saved.hatchStart;
    fresh.hatchFinish = saved.hatchFinish;
    fresh.hatchObserved = saved.hatchObserved;
    fresh.name = fresh.name.empty() ? saved.name : OneLine(std::move(fresh.name));
    if (fresh.desc.empty()) fresh.desc = saved.desc;
    const bool supplement = isAddition && fresh.initialSnapshot && saved.configId == fresh.configId &&
        saved.guid == fresh.guid && saved.special == fresh.special;
    // Regular inventory scans cannot fill or change acquisition measurements.
    fresh.initialSnapshot = saved.initialSnapshot || supplement;
    if (!supplement || saved.initialSnapshot) {
        fresh.lv = saved.lv;
        fresh.exp = saved.exp;
        fresh.rank = saved.rank;
        fresh.favorLv = saved.favorLv;
        fresh.favorVal = saved.favorVal;
        fresh.grade = saved.grade;
        fresh.speed = saved.speed;
        fresh.baseSpeed = saved.baseSpeed;
        fresh.initialGenes = saved.initialGenes;
    }
    if (!supplement || saved.hasSix || !fresh.hasSix) {
        fresh.six = saved.six;
        fresh.hasSix = saved.hasSix;
    }
    if (!fresh.catchLevel) fresh.catchLevel = saved.catchLevel;
    if (!fresh.catchItem) fresh.catchItem = saved.catchItem;
    if (saved.verifiedCard && fresh.catchItem == saved.catchItem) fresh.verifiedCard = true;
    fresh.receipt = saved.receipt;
    fresh.bossCaptured = saved.bossCaptured;
    fresh.suppressMissing = saved.suppressMissing;
    const bool matchingAxes = !saved.initialAptitude.Complete() ||
        saved.initialAptitude.levels == fresh.initialAptitude.levels;
    if (!supplement || !matchingAxes || !saved.initialGrade.empty()) fresh.initialGrade = saved.initialGrade;
    if (!supplement || saved.initialAptitude.Complete())
        fresh.initialAptitude.levels = saved.initialAptitude.levels;
    if (!supplement || !matchingAxes || saved.initialAptitude.crown)
        fresh.initialAptitude.crown = saved.initialAptitude.crown;
    if (!supplement || !matchingAxes || saved.currentCrown) fresh.currentCrown = saved.currentCrown;
    if (saved.initialFactor || !supplement) {
        fresh.initialFactor = saved.initialFactor;
        fresh.initialFactorName = saved.initialFactorName;
    }
    if (!saved.speciesName.empty()) fresh.speciesName = saved.speciesName;
    if (!supplement || !matchingAxes || !saved.gradeLetter.empty()) fresh.gradeLetter = saved.gradeLetter;
    if (fresh.races.empty()) fresh.races = saved.races;
    if (fresh.elements.empty()) fresh.elements = saved.elements;
    if (fresh.raceNames.empty()) fresh.raceNames = saved.raceNames;
    if (fresh.elementNames.empty()) fresh.elementNames = saved.elementNames;
    if (fresh.factorNames.empty()) {
        fresh.factorNames = saved.factorNames;
        fresh.factorInnate = saved.factorInnate;
    }
    if (!supplement || !saved.talentIds.empty() || !saved.talentNames.empty()) {
        fresh.talentNames = saved.talentNames;
        fresh.talentIds = saved.talentIds;
        fresh.talentLevels = saved.talentLevels;
        fresh.talentDescriptions = saved.talentDescriptions;
    }
    if (!supplement || !saved.laborGrades.empty()) fresh.laborGrades = saved.laborGrades;
    if (!supplement || !matchingAxes || std::ranges::any_of(saved.gradeLevels, [](int n) { return n > 0; }))
        fresh.gradeLevels = saved.gradeLevels;
    if (fresh == saved) return false;
    saved = std::move(fresh);
    return true;
}

std::string CaptureTime(const GameClock& clock) {
    const auto now = clock.Wall();
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%02u:%02u:%02u", now.wHour, now.wMinute, now.wSecond);
    return buf;
}

std::string SpecialTypeText(const cabbird::sdk::Localizer& text, std::uint32_t special) {
    switch (special) {
        case 1u: return text.Text("type.color", "Color");
        case 2u: return text.Text("type.flash", "Flash");
        case 3u: return text.Text("type.flash_color", "Color Flash");
        case 4u: return text.Text("type.star", "Star");
        case 5u: return text.Text("type.flash_star", "Star Flash");
        default: return text.Text("type.other", "Special");
    }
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
    if (entry.talentNames.empty() && entry.talentIds.empty()) return {};
    std::string out = text.Text("detail.talent_suffix", " · Talent: ");
    for (std::size_t i = 0; i < (std::max)(entry.talentNames.size(), entry.talentIds.size()); ++i) {
        if (i) out += " / ";
        if (i < entry.talentNames.size() && !entry.talentNames[i].empty()) out += entry.talentNames[i];
        else if (i < entry.talentIds.size()) out += "#" + std::to_string(entry.talentIds[i]);
    }
    return out;
}

// Called under c.mutex by both the regular scan and the death callbacks.
bool RollDailyRecords(Context& c, const std::string& today) {
    if (today.empty() || c.ledger.date == today) return false;
    c.acquisitionUntil.clear();
    c.homeCatalog.retries.clear();
    c.homeCatalog.finished.clear();
    const auto before = skd_share::Date(c.ledger.date), after = skd_share::Date(today);
    const auto until = c.readyUntil;
    const auto now = std::chrono::steady_clock::now();
    const bool online = !c.waiting && until > now &&
        before && after && *after - *before == std::chrono::days(1);
    const bool keepInventory = online && InventoryKnown(c);
    PauseSharing(c);
    if (c.missingJournal) {
        // The original upload keys cannot be inferred from inventory.
        // Keep this day local and never backfill old pulls with fresh keys.
        c.lostThrough = today;
        c.missingJournal = false;
        c.loginHatches.clear();
    }
    if (!c.history.revision) ++c.history.revision;
    SealDay(c, today, online);
    ++c.todayRevision;
    c.dayZone = c.clock.zone;
    c.clearSerial = 0;
    skd_wild::BeginDay(c.wildCursor, c.visible, online, now);
    if (online) c.readyUntil = until;
    c.importedBaseline = false;
    c.ledger.date = today;
    c.ledger.baseline = false;
    c.ledger.total = 0;
    c.ledger.exact.fill(0);
    c.ledger.normalKills = c.ledger.eliteKills = c.ledger.bossKills = 0;
    c.ledger.seen.clear();
    c.refreshCursor = 0;
    c.ledger.captures.clear();
    c.baselineCount = 0;
    c.selectedCapture = c.selectedNormal = c.selectedEgg = 0;
    c.normalDate = today;
    c.normalBaseline = false;
    c.normalSeen.clear();
    c.normalCaptures.clear();
    c.unknownCaptures.clear();
    // The item may enter the inventory across 04:00, including after a
    // restart. Carry only unconsumed, proven receipts for one boundary.
    std::erase_if(c.pendingSources, [&](const auto& item) {
        return !before || !after || *after - *before != std::chrono::days(1) ||
            c.carried.contains(item.first) || (item.second != AcquisitionSource::ConfirmedHatch &&
            item.second != AcquisitionSource::ConfirmedCapture);
    });
    c.carried.clear();
    for (const auto& item : c.pendingSources) c.carried.insert(item.first);
    std::erase_if(c.pendingHatchTimes, [&](const auto& item) { return !c.carried.contains(item.first); });
    std::erase_if(c.pendingEggs, [&](const auto& item) { return !c.carried.contains(item.first); });
    std::erase_if(c.pendingPlaces, [&](const auto& item) { return !c.carried.contains(item.first); });
    c.eggDate = today;
    c.eggCaptures.clear();
    if (keepInventory) {
        // The first scan AFTER 04:00 may already contain the first catch.
        // Use only the last verified pre-boundary inventory as the baseline.
        for (const auto& [guid, special] : c.lastInventory)
            (special ? c.ledger.seen : c.normalSeen).insert(guid);
        c.baselineCount = c.ledger.seen.size();
        c.ledger.baseline = c.normalBaseline = true;
    } else c.lastInventory.clear();
    return true;
}

constexpr auto scanFreshness = std::chrono::seconds(8);

bool RecentAcquisition(const Context& c, std::uint64_t guid) {
    auto it = c.acquisitionUntil.find(guid);
    return it != c.acquisitionUntil.end() && it->second > std::chrono::steady_clock::now();
}

bool RecordSighting(Context& c, skd_wild::Seen& seen, bool polling) {
    if (!seen.world || !seen.uuid || seen.configId < 0 || !seen.special || seen.special > 5) return false;
    const auto now = std::chrono::steady_clock::now();
    const auto location = skd_wild::IsMapPoint(seen.world, seen.uuid, seen.special)
        ? skd_wild::MapObject(seen.uuid) : seen.uuid;
    const auto key = std::pair{seen.world, location};
    auto found = c.visible.find(key);
    const bool same = found != c.visible.end() && found->second.expires > now &&
        (!found->second.species || !seen.configId || found->second.species == seen.configId) &&
        found->second.special == seen.special &&
        (!seen.spawn || !found->second.spawn || seen.spawn == found->second.spawn);
    const bool continuing = same && found->second.continuing;
    if (!seen.spawn && same) seen.spawn = found->second.spawn;
    if (polling) c.visible[key] = {seen.configId, seen.special, seen.spawn, continuing, now + scanFreshness};
    if (continuing) return false;
    const auto map = static_cast<std::uint32_t>(seen.world);
    if (seen.source != 9)
        seen.source = c.community.surveyedMaps.contains(map) ? 9 : 8;
    const auto before = c.community.wild.size();
    const bool changed = c.community.Encountered(seen.world, seen.uuid, seen.configId, seen.special, false, seen.spawn, seen.source);
    if (changed && before < c.community.wild.size() && c.clock.Synced() &&
        c.clock.zone == c.dayZone && c.clock.Day() == c.ledger.date) {
        // The server does not expose spawn time. This is the first confirmed
        // observation, retained when an unidentified marker later gets a name.
        const auto wall = c.clock.Wall();
        c.community.wild.back().minute = wall.wHour * 60 + wall.wMinute;
    }
    return changed;
}

using skd_share::KillKind;

// Called under c.mutex while a newly recorded special sighting or hatch is applied.
std::string PushName(const Context& c, int configId, const std::string& preferred = {}) {
    if (!preferred.empty()) return preferred;
    if (auto it = c.speciesNames.find(configId); it != c.speciesNames.end() && !it->second.empty())
        return it->second;
    return "#" + std::to_string(configId);
}

void PushDiscovery(Context& c, const skd_wild::Seen& seen) {
    if (!c.push.ready || seen.configId <= 0 || seen.special < 1u || seen.special > 5u) return;
    c.push.NotifyDiscovery(seen.configId, PushName(c, seen.configId), SpecialTypeText(c.text, seen.special), seen.boss);
}

void PushAcquisition(Context& c, const CaptureEntry& entry, AcquisitionSource source) {
    if (c.push.ready && source == AcquisitionSource::ConfirmedCapture)
        c.push.ResetStallWatchdog(skd_push::Clock::now());
    if (!c.push.ready || (source != AcquisitionSource::ConfirmedHatch && source != AcquisitionSource::ConfirmedCapture) ||
        entry.special < 1u || entry.special > 5u) return;
    const auto name = PushName(c, entry.configId, entry.speciesName.empty() ? entry.name : entry.speciesName);
    if (source == AcquisitionSource::ConfirmedHatch)
        c.push.NotifyHatch(name, SpecialTypeText(c.text, entry.special));
    else c.push.NotifyCapture(entry.configId, name, SpecialTypeText(c.text, entry.special));
}

bool RecordDailyKill(Context& c, std::uint64_t uuid, KillKind kind, const std::string& today,
                     std::string_view account, skd_wild::Seen sighting, bool defeated) {
    if (!uuid || !defeated || !sighting.world || !sighting.uuid || sighting.configId <= 0 || today.empty()) return false;
    std::scoped_lock lock(c.mutex);
    if (account.empty() || account != c.account || c.waiting ||
        c.readyUntil <= std::chrono::steady_clock::now()) return false;
    const bool rolled = RollDailyRecords(c, today);
    if (c.community.Cleared(today)) return false;
    const auto actor = sighting.actor ? sighting.actor : uuid;
    if (c.community.captureTargets.contains(actor)) return false;
    // A death can be the first callback of the day. Its map identity was
    // resolved before the roll, using the previous day's serial.
    if (rolled && sighting.spawn && skd_wild::IsMapPoint(sighting.world, sighting.uuid, sighting.special))
        sighting.spawn = 1;
    const auto tick = GetTickCount64();
    const auto oldCount = c.community.wild.size();
    if (sighting.special && sighting.spawn > 1 && c.community.initialScanDone && c.clock.Synced())
        sighting.source = 9;
    bool newWild = RecordSighting(c, sighting, false);
    if (c.community.wild.size() > oldCount) PushDiscovery(c, sighting);
    if (c.clock.Synced() && sighting.source == 9 && c.community.wild.size() > oldCount)
        c.community.survey.Record(9, tick, sighting.configId);
    const auto before = c.community.defeats.size();
    newWild |= c.community.Encountered(sighting.world, sighting.uuid, sighting.configId,
                                       sighting.special, true, sighting.spawn, 7);
    if (c.community.defeats.size() > before) {
        RecordDailyUse(c, 1);
        c.community.activeMaps.insert(static_cast<std::uint32_t>(sighting.world));
        c.community.defeats.back().proof = kind;
        if (actor != sighting.uuid) c.community.defeats.back().actor = actor;
        if (c.clock.Synced()) c.community.survey.Record(7, tick, sighting.configId);
    }
    // The live UI reads the totals directly. ApplyScan and SealDay rebuild
    // the report once per batch, not once per enemy in the same frame.
    if (newWild) ++c.todayRevision;
    // A group can die in one burst. The first event sets the deadline;
    // later ones share that write. Stop drains pending work immediately.
    if (newWild || rolled) SavePlayer(c, rolled ? 0u : 2000u);
    if (before == c.community.defeats.size()) return false;
    switch (kind) {
        case KillKind::Boss: ++c.ledger.bossKills; break;
        case KillKind::Elite: ++c.ledger.eliteKills; break;
        case KillKind::Normal: ++c.ledger.normalKills; break;
        case KillKind::Legacy:
        case KillKind::Poll:
        case KillKind::Unknown: break;
    }
    return true;
}

CaptureEntry ReadCapture(rt::Runtime& r, const InventoryItem& item, bool needsDescription,
                         bool atAddition = false, bool recentReceipt = false, bool recorded = false) {
    CaptureEntry entry{};
    entry.initialSnapshot = atAddition || recentReceipt;
    auto* pet = item.pet;
    entry.guid = item.guid;
    entry.special = item.special;
    entry.configId = r.Read<std::int32_t>(pet, "configId", "System.Int32");
    if (auto name = r.ReadString(r.Ref(pet, "petName", "System.String"))) entry.name = OneLine(*name);
    if (!recorded || entry.initialSnapshot) {
        entry.lv = r.Read<std::int32_t>(pet, "lv", "System.Int32");
        entry.exp = r.Read<std::uint32_t>(pet, "exp", "System.UInt32");
        entry.rank = r.Read<std::uint32_t>(pet, "rank", "System.UInt32");
        entry.favorLv = r.Read<std::uint32_t>(pet, "favorLv", "System.UInt32");
        entry.favorVal = r.Read<std::uint32_t>(pet, "favorVal", "System.UInt32");
        entry.grade = r.Read<std::uint32_t>(pet, "grade", "System.UInt32");
    }
    auto* row = SpeciesData(r, entry.configId);
    ReadPetExtras(r, pet, row, entry, atAddition);
    if (entry.catchItem && !entry.catchLevel.value_or(0u)) {
        try {
            const auto* ball = r.Method("Lens.Gameplay.Modules.BigWorld.PetCatchManager",
                "GetBallTypeByItemId", "System.Int32", {"System.UInt32"}, true);
            entry.verifiedCard = r.Value<std::int32_t>(r.Invoke(ball, nullptr, {&entry.catchItem})) > 0;
        } catch (...) {}
    }
    if (entry.initialSnapshot) ReadSixStats(r, pet, entry);
    if (needsDescription) entry.desc = OneLine(PetDescription(r, row));
    return entry;
}

// Bootstrap receipts use the same verified character identity as the
// inventory. A bare first-login inventory, however large, proves nothing.
void QueueLoginHatch(Context& c, const std::string& owner, const std::string& day,
                     std::uint64_t guid, Context::LoginHatch value) {
    if (owner.empty() || day.empty() || !guid) return;
    if (owner != c.loginOwner || day != c.loginDay) {
        c.loginHatches.clear();
        c.loginOwner = owner;
        c.loginDay = day;
    }
    auto [it, inserted] = c.loginHatches.try_emplace(guid, value);
    if (inserted) return;
    auto& saved = it->second;
    if (saved.egg && value.egg && saved.egg != value.egg) return;
    if (value.egg) saved.egg = value.egg;
    if (!saved.sample.id || (saved.sample.id == value.sample.id && saved.sample.mask < 0))
        saved.sample = value.sample;
    if (!saved.times[1] && value.times[1]) {
        saved.times[0] = value.times[0];
        saved.times[1] = value.times[1];
    }
}

bool AdoptLoginHatches(Context& c, const std::string& today) {
    auto arrivals = std::exchange(c.loginHatches, {});
    if (arrivals.empty() || c.account != c.loginOwner || today != c.loginDay ||
        !c.clock.Synced() || c.community.Cleared(today)) return false;
    bool changed{};
    for (const auto& [guid, receipt] : arrivals) {
        if (c.ledger.seen.contains(guid) || c.normalSeen.contains(guid) ||
            c.community.observations.contains(guid) || c.pendingSources.contains(guid)) continue;
        c.pendingSources[guid] = AcquisitionSource::ConfirmedHatch;
        c.pendingHatchTimes[guid] = receipt.times;
        const auto age = c.clock.Now() - receipt.times[2];
        if (age >= 0 && age < scanFreshness.count())
            c.acquisitionUntil.try_emplace(guid, std::chrono::steady_clock::now() +
                scanFreshness - std::chrono::seconds(age));
        if (receipt.egg) {
            auto egg = receipt.sample;
            auto at = c.incubating.extract(receipt.egg);
            if (!at.empty() && (!egg.Valid() || (egg.id == at.mapped().id && egg.mask < 0)))
                egg = at.mapped();
            if (egg.Valid()) c.pendingEggs[guid] = egg;
        }
        changed = true;
    }
    return changed;
}

struct CaptureRead {
    InventoryItem item;
    bool needsDescription{};
    bool recentReceipt{}, recorded{};
};

// Only new or recorded pets need detail reads. The initial inventory and
// pets remaining from an earlier day must never contribute to today's totals.
std::vector<CaptureRead> PlanScan(Context& c, const std::string& today,
                                  const std::vector<InventoryItem>& inventory) {
    std::scoped_lock lock(c.mutex);
    if (c.account.empty()) return {};
    const bool rolled = RollDailyRecords(c, today);
    c.lastInventory.clear();
    c.lastInventory.reserve(inventory.size());
    for (const auto& pet : inventory) c.lastInventory.emplace_back(pet.guid, pet.special);
    c.waiting = false;
    // The envelope still uses the stable 04:00 receipt. At midnight the
    // server can close yesterday’s hours independently of the live Kibo day.
    if (c.clock.Synced() && c.clock.Wall().wHour<4) {
        const auto it=c.openings.days.find(today);
        if (it!=c.openings.days.end() && it->second.Pending()) {
            const auto& pending=it->second;
            int closed{};
            for (const auto& row:pending.rows) if (row[7]>=4) closed+=row[8];
            if (closed>(std::max)(pending.acknowledged,pending.goal) &&
                c.openings.Plan(skd_share::RewardSource::Memories,c.clock.CivilDay())) SavePlayer(c);
        }
    }
    if (AdoptLoginHatches(c, today)) SavePlayer(c);
    if (c.community.Cleared(today)) {
        // Preserve a deletion tombstone across reloads.
        c.readyUntil = std::chrono::steady_clock::now() + scanFreshness;
        WakeCommunity(c);
        return {};
    }
    if (!InventoryKnown(c)) {
        // A legacy personal diary is not a shareable snapshot. Start the
        // new account-scoped day only when this first baseline is verified.
        if (c.importedBaseline && c.community.observations.empty() && c.community.wild.empty())
            c.dayZone = c.clock.zone;
        // An initialized empty dictionary in a live world is enough to
        // witness monsters but cannot prove that inventory sync has finished.
        if (inventory.empty()) {
            if (rolled) SavePlayer(c);
            return {};
        }
        const auto previouslyRecorded = c.ledger.seen.size();
        for (const auto& pet : inventory) {
            if (c.pendingSources.contains(pet.guid)) continue;
            if (pet.special && (!c.ledger.baseline || c.importedBaseline)) c.ledger.seen.insert(pet.guid);
            if (!pet.special && (!c.normalBaseline || c.importedBaseline)) c.normalSeen.insert(pet.guid);
        }
        if (!c.ledger.baseline) c.baselineCount = c.ledger.seen.size() - previouslyRecorded;
        c.ledger.baseline = c.normalBaseline = true;
        c.importedBaseline = false;
        c.normalDate = c.eggDate = today;
        SavePlayer(c);
    } else if (rolled) SavePlayer(c);
    std::map<std::uint64_t, bool> recorded;
    for (const auto* list : {&c.ledger.captures, &c.normalCaptures, &c.eggCaptures, &c.unknownCaptures})
        for (const auto& entry : *list) recorded.emplace(entry.guid, entry.desc.empty());
    std::vector<CaptureRead> todo, existing;
    for (const auto& pet : inventory) {
        if (const auto it = recorded.find(pet.guid); it != recorded.end()) existing.push_back({pet, it->second, false, true});
        else if (!c.ledger.seen.contains(pet.guid) && !c.normalSeen.contains(pet.guid))
            todo.push_back({pet, true, c.pendingSources.contains(pet.guid) && RecentAcquisition(c, pet.guid)});
    }
    // Revisit existing entries for source and factor evidence only, without
    // retaining managed handles or re-reading their training and home data.
    const auto limit = (std::min)(existing.size(), std::size_t{16});
    for (std::size_t i{}; i < limit; ++i) {
        if (c.refreshCursor >= existing.size()) c.refreshCursor = 0;
        todo.push_back(existing[c.refreshCursor++]);
    }
    return todo;
}

auto CaptureOrder(const CaptureEntry& entry) {
    const std::string_view time = entry.caughtAt;
    return std::pair{!time.empty() && time < "04:00:00", time};
}

struct ReceiptBatch {
    Receipts sources;
    std::map<std::uint64_t, skd_share::Egg> eggs;
    std::map<std::uint64_t, HatchTimes> hatchTimes;
    std::map<std::uint64_t, skd_share::Place> places;
    std::set<std::uint64_t> added, missingSuppress, providedSuppress, mutated;
    skd_wild::Seen capturePoint{};
    std::uint64_t captureTarget{};
    std::uint64_t captureMap{}; // Scene at catch receipt or inventory addition.
};

// The catch and map streams can arrive in either order. Add a sighting
// only when an independent map observation exists, using its original key.
bool RecordCapturePoint(Context& c,const ReceiptBatch& batch) {
    auto seen=batch.capturePoint;
    if (!batch.captureTarget || c.community.captureTargets.contains(batch.captureTarget) ||
        !batch.captureMap || seen.configId<=0 ||
        !skd_wild::IsMapPoint(seen.world,seen.uuid,seen.special) ||
        static_cast<std::uint32_t>(seen.world)!=batch.captureMap ||
        batch.sources.size()!=1 || batch.sources.begin()->second!=AcquisitionSource::ConfirmedCapture ||
        !c.clock.Synced() || c.clock.zone!=c.dayZone || c.clock.Day()!=c.ledger.date) return false;
    const auto guid=batch.sources.begin()->first;
    const auto place=batch.places.find(guid);
    if (!guid || place==batch.places.end() || place->second!=skd_share::Place::World) return false;
    if (auto it=c.community.observations.find(guid);it!=c.community.observations.end() &&
        (it->second.group.species!=seen.configId || it->second.group.special!=static_cast<int>(seen.special))) return false;
    if (c.visible.contains({batch.captureMap,batch.captureTarget})) return false;
    if (c.community.wildIndex) {
        const auto& index=*c.community.wildIndex;
        auto it=index.lower_bound({batch.captureMap,batch.captureTarget,0});
        if (it!=index.end() && std::get<0>(it->first)==batch.captureMap &&
            std::get<1>(it->first)==batch.captureTarget) return false;
    }
    auto& round=c.wildCursor.points[skd_wild::Point(batch.captureMap,static_cast<std::uint32_t>(seen.uuid>>32))];
    round.Live(0,0,true);
    seen.spawn=round.serial;
    if (seen.spawn>1 && c.community.initialScanDone) seen.source=9;
    const auto before=c.community.wild.size();
    const auto changed=RecordSighting(c,seen,false);
    if (seen.source==9 && c.community.wild.size()>before)
        c.community.survey.Record(9,GetTickCount64(),seen.configId);
    return changed;
}

bool StampHatch(Context& c, const CaptureEntry& entry) {
    if (entry.receipt != AcquisitionSource::ConfirmedHatch || !entry.hatchObserved ||
        !c.clock.Synced() || c.dayZone != c.clock.zone) return false;
    const auto date = skd_share::Date(c.ledger.date);
    if (!date) return false;
    const auto localMidnight = std::chrono::duration_cast<std::chrono::seconds>(date->time_since_epoch()).count();
    const auto dayStart = localMidnight + (4 - c.dayZone) * 3600LL;
    const auto inDay = [&](std::int64_t t) { return t >= dayStart && t < dayStart + 86400; };
    // A queue may have completed the previous night or during a different
    // game day. Never backdate today's acquisition or reopen a sealed day.
    if (!inDay(entry.hatchObserved)) return false;
    const bool estimated = entry.hatchFinish && entry.hatchStart <= entry.hatchFinish &&
        entry.hatchFinish <= entry.hatchObserved && inDay(entry.hatchFinish);
    const auto t = estimated ? entry.hatchFinish : entry.hatchObserved;
    const int minute = static_cast<int>((t - dayStart + 4 * 3600) / 60 % 1440);
    return c.community.Stamp(entry.guid, 0, minute, estimated ? 2 : 1);
}

void ApplyScan(Context& c, const std::string& key, const std::string& today,
               std::map<std::uint64_t, CaptureEntry>& captures,
               const std::vector<skd_wild::Seen>& sightings = {}, const ReceiptBatch* batch = nullptr) {
    std::scoped_lock lock(c.mutex);
    if (c.waiting || key.empty() || c.account != key || c.ledger.date != today) return;
    if (c.community.Cleared(today)) return;
    const auto scanTime = std::chrono::steady_clock::now();
    const bool captureReceiptBoss = batch && batch->sources.size() == 1 && batch->captureTarget &&
        std::ranges::any_of(c.wildCursor.nextLiving, [&](const auto& item) {
            return item.second.uuid == batch->captureTarget && item.second.seen.boss;
        });
    std::erase_if(c.acquisitionUntil, [&](const auto& row) { return row.second <= scanTime; });
    bool changed{}, newSightings{};
    if (batch) {
        if (!SessionReady(c)) return;
        if (batch->captureTarget) {
            newSightings |= RecordCapturePoint(c,*batch);
            KillKind removed{KillKind::Legacy};
            changed |= c.community.CapturedTarget(batch->captureTarget, &removed);
            if (removed == KillKind::Normal && c.ledger.normalKills) --c.ledger.normalKills;
            if (removed == KillKind::Elite && c.ledger.eliteKills) --c.ledger.eliteKills;
            if (removed == KillKind::Boss && c.ledger.bossKills) --c.ledger.bossKills;
        }
        for (const auto& [guid, proof] : batch->sources) {
            if (!InventoryKnown(c) && proof != AcquisitionSource::ConfirmedCapture &&
                proof != AcquisitionSource::ConfirmedHatch) continue;
            if (!guid || (!c.community.observations.contains(guid) &&
                (c.ledger.seen.contains(guid) || c.normalSeen.contains(guid)))) continue;
            if (proof == AcquisitionSource::ConfirmedCapture && batch->captureMap &&
                batch->places.contains(guid) && batch->places.at(guid) == skd_share::Place::World)
                changed |= c.community.activeMaps.insert(static_cast<std::uint32_t>(batch->captureMap)).second;
            // Stamp the actual receipt, even if inventory details arrive
            // later. Never guess the capture map from a later scene.
            if (proof == AcquisitionSource::ConfirmedCapture && c.clock.Synced() &&
                c.dayZone == c.clock.zone && batch->places.contains(guid) &&
                batch->places.at(guid) == skd_share::Place::World) {
                const auto wall = c.clock.Wall();
                changed |= c.community.Stamp(guid, static_cast<std::uint32_t>(batch->captureMap),
                                              wall.wHour * 60 + wall.wMinute, 1);
            }
            bool enriched{};
            const auto found = c.community.observations.find(guid);
            if (proof == AcquisitionSource::ConfirmedHatch && batch->eggs.contains(guid)) {
                const auto& egg = batch->eggs.at(guid);
                const auto previous = found != c.community.observations.end() ? found->second.group.egg :
                    c.pendingEggs.contains(guid) ? c.pendingEggs.at(guid) : skd_share::Egg{};
                if (egg.Valid() && (!previous.id || (previous.id == egg.id && previous.mask < 0 && egg.mask >= 0))) {
                    c.pendingEggs[guid] = egg;
                    changed = enriched = true;
                }
            }
            if (proof == AcquisitionSource::ConfirmedHatch && c.clock.Synced()) {
                const auto schedule = batch->hatchTimes.find(guid);
                const bool timed = schedule != batch->hatchTimes.end() && schedule->second[1];
                if (found == c.community.observations.end() || found->second.group.source != static_cast<int>(proof) || timed) {
                    auto& times = c.pendingHatchTimes[guid];
                    if (!times[2]) times[2] = static_cast<std::uint32_t>(c.clock.Now());
                    if (timed && !times[1]) {
                        times[0] = schedule->second[0];
                        times[1] = schedule->second[1];
                        enriched = true;
                    }
                    changed = true;
                }
            }
            const auto location = batch->places.find(guid);
            const bool hasPlace = location != batch->places.end() && location->second != skd_share::Place::Unverified;
            if (!enriched && found != c.community.observations.end() &&
                found->second.group.source == static_cast<int>(proof) &&
                !(proof == AcquisitionSource::ConfirmedCapture && hasPlace &&
                  found->second.place == skd_share::Place::Unverified)) continue;
            if (c.pendingSources.try_emplace(guid, proof).second) {
                changed = true;
                if (found == c.community.observations.end() &&
                    (proof == AcquisitionSource::ConfirmedCapture || proof == AcquisitionSource::ConfirmedHatch))
                    c.acquisitionUntil.try_emplace(guid, scanTime + scanFreshness);
            }
            if (proof == AcquisitionSource::ConfirmedCapture && hasPlace && !c.pendingPlaces.contains(guid)) {
                c.pendingPlaces[guid] = location->second;
                changed = true;
            }
        }
        for (auto& [guid, entry] : captures) {
            if (batch->mutated.contains(guid)) {
                entry.initialGenes.clear();
                c.acquisitionUntil.erase(guid);
                entry.initialFactor.reset();
                entry.initialFactorName.clear();
            }
            if (batch->missingSuppress.contains(guid)) entry.suppressMissing = true;
        }
    }
    const auto applyReceipt = [&](CaptureEntry& entry) {
        if (auto it = c.pendingSources.find(entry.guid); it != c.pendingSources.end()) {
            if (entry.receipt == AcquisitionSource::Unknown) entry.receipt = it->second;
            c.pendingSources.erase(it);
            c.carried.erase(entry.guid);
            changed = true;
        }
        const auto times = c.pendingHatchTimes.extract(entry.guid);
        if (!times.empty() && entry.receipt == AcquisitionSource::ConfirmedHatch) {
            const auto& t = times.mapped();
            if (!entry.hatchObserved) entry.hatchObserved = t[2];
            if (!entry.hatchFinish && t[1] && t[0] <= t[1] && t[1] <= entry.hatchObserved) {
                entry.hatchStart = t[0];
                entry.hatchFinish = t[1];
            }
        }
        const auto matched = c.pendingEggs.extract(entry.guid);
        const auto where = c.pendingPlaces.extract(entry.guid);
        std::optional<skd_share::Place> place;
        if (!where.empty() && where.mapped() != skd_share::Place::Unverified) place = where.mapped();
        else if (batch && !Hatch(entry.receipt) && batch->added.contains(entry.guid) &&
                 batch->places.contains(entry.guid)) {
            place = batch->places.at(entry.guid);
            if (entry.receipt == AcquisitionSource::ConfirmedCapture && batch->captureMap &&
                *place == skd_share::Place::World)
                changed |= c.community.activeMaps.insert(static_cast<std::uint32_t>(batch->captureMap)).second;
        }
        return std::pair{matched.empty() ? skd_share::Egg{} : matched.mapped(), place};
    };
    if (!batch) {
        const auto now = std::chrono::steady_clock::now();
        // A single poll can include several map keys and variant namespaces.
        std::erase_if(c.visible, [&](const auto& item) { return item.second.expires <= now; });
        const auto tick = GetTickCount64();
        const bool observing = c.wildCursor.initialScanDone && c.wildCursor.observing && c.clock.Synced();
        changed |= c.community.survey.Tick(tick, observing);
        c.community.Watch(tick, c.clock.Now() + c.clock.zone * 3600LL,
                          static_cast<std::uint32_t>(c.wildCursor.world), observing && c.dayZone == c.clock.zone);
        const bool synced = c.clock.Synced() && c.wildCursor.initialScanDone;
        if (c.clock.Synced() && c.dayZone == c.clock.zone && c.community.ReconcileWaves(today)) {
            // Old ordinary rows inferred from inventory may still receive a real receipt.
            for (auto& entry : c.normalCaptures) {
                if (entry.receipt == AcquisitionSource::ConfirmedCapture) continue;
                c.normalSeen.erase(entry.guid);
                c.unknownCaptures.push_back(std::move(entry));
            }
            std::erase_if(c.normalCaptures, [](const CaptureEntry& entry) {
                return entry.receipt != AcquisitionSource::ConfirmedCapture;
            });
            changed = true;
        }
        if (c.clock.Synced() && c.dayZone == c.clock.zone) changed |= c.community.ReconcileDefeats(today);
        // Resolve the entire poll first so list order cannot affect another
        // point arriving in the same scan as a confirmed renewal.
        if (synced) {
            for (const auto& seen : sightings)
                if (seen.source == 9)
                    changed |= c.community.activeMaps.insert(static_cast<std::uint32_t>(seen.world)).second;
        }
        for (auto seen : sightings) {
            const auto oldCount = c.community.wild.size();
            if (seen.source == 9 && !synced) seen.source = 3;
            newSightings |= RecordSighting(c, seen, true);
            if (c.community.wild.size() > oldCount) PushDiscovery(c, seen);
            if (seen.source == 9 && c.community.wild.size() > oldCount)
                c.community.survey.Record(9, tick, seen.configId);
        }
        // Commit the whole closing scan as baseline before classifying new
        // discoveries on that map. This flag follows the account and game day.
        const auto currentMap=c.wildCursor.onMap && c.clock.Synced() && c.clock.zone==c.dayZone
            ? static_cast<std::uint32_t>(c.wildCursor.world) : 0u;
        changed |= c.community.FinishMapPoll(currentMap,tick,observing);
        if (!c.community.initialScanDone && c.wildCursor.initialScanDone && c.clock.Synced()) {
            c.community.initialScanDone = true;
            changed = true;
        }
    }
    const auto ordinary = [&](AcquisitionSource source) -> std::vector<CaptureEntry>& {
        if (source == AcquisitionSource::Unknown || source == AcquisitionSource::Other) return c.unknownCaptures;
        return Hatch(source) ? c.eggCaptures : c.normalCaptures;
    };
    // Keep the original acquisition time when a later reading changes a
    // provisional classification. Never re-add a missing or released pet.
    std::vector<CaptureEntry> corrected;
    for (auto* list : {&c.ledger.captures, &c.normalCaptures, &c.eggCaptures, &c.unknownCaptures}) {
        for (auto it = list->begin(); it != list->end();) {
            auto fresh = captures.extract(it->guid);
            const bool matching = !fresh.empty() && fresh.mapped().special == it->special;
            if (!fresh.empty() && (!matching || it->latestVariant)) {
                const auto variant = matching ? std::nullopt : std::optional{fresh.mapped().special};
                if (it->latestVariant != variant || it->currentFactor != fresh.mapped().currentFactor) {
                    // A changed variant is a later observation, not a second
                    // acquisition. Keep the original species, source and type.
                    it->latestVariant = variant;
                    it->currentFactor = fresh.mapped().currentFactor;
                    it->currentFactorName = fresh.mapped().currentFactorName;
                    changed = true;
                }
            }
            if (matching || c.pendingSources.contains(it->guid)) {
                const bool supplement = matching && batch && batch->added.contains(it->guid) &&
                    !batch->mutated.contains(it->guid) && fresh.mapped().initialSnapshot &&
                    RecentAcquisition(c, it->guid);
                if (matching) changed |= RefreshCapture(*it, std::move(fresh.mapped()), supplement);
                if (supplement) c.homeCatalog.Queue(*it);
                if (batch && batch->providedSuppress.contains(it->guid) && it->suppressMissing) {
                    it->suppressMissing = false;
                    changed = true;
                }
                const auto previousReceipt = it->receipt;
                const auto [egg, place] = applyReceipt(*it);
                if (previousReceipt == AcquisitionSource::Unknown && it->receipt != previousReceipt)
                    PushAcquisition(c, *it, it->receipt);
                const auto source = CaptureSource(*it);
                if (captureReceiptBoss && batch->sources.contains(it->guid) &&
                    batch->sources.at(it->guid) == AcquisitionSource::ConfirmedCapture &&
                    !it->bossCaptured) {
                    it->bossCaptured = true;
                    changed = true;
                }
                RememberNames(c, *it);
                // A source or egg correction moves the original measurements
                // already held by the book. Never backfill it from old inventory.
                changed |= c.community.Observe(it->guid, it->configId, it->special, source,
                    supplement ? it->initialGrade : std::string_view{}, false, it->initialFactor,
                    supplement ? it->initialAptitude : skd_share::Aptitudes{}, egg, place,
                    supplement ? it->talentIds : std::vector<int>{},
                    supplement ? it->laborGrades : skd_share::LaborGrades{});
                changed |= StampHatch(c, *it);
                if (!it->special && &ordinary(source) != list) {
                    corrected.push_back(std::move(*it));
                    it = list->erase(it);
                    changed = true;
                    continue;
                }
            }
            ++it;
        }
    }
    for (auto& entry : corrected) {
        const auto source = CaptureSource(entry);
        if (source != AcquisitionSource::Unknown) c.normalSeen.insert(entry.guid);
        auto& list = ordinary(source);
        const auto dest = std::ranges::upper_bound(list, CaptureOrder(entry), {}, CaptureOrder);
        list.insert(dest, std::move(entry));
    }
    for (auto& [guid, entry] : captures) {
        if (entry.configId <= 0 || c.ledger.seen.contains(guid) || c.normalSeen.contains(guid)) continue;
        if (!InventoryKnown(c) && !c.pendingSources.contains(guid)) continue;
        // Guard the final write too. Time may have elapsed while the game
        // was populating a pending receipt. An old journal alone is no proof.
        const bool added = batch && batch->added.contains(guid) && !c.pendingSources.contains(guid);
        const bool trusted = entry.initialSnapshot && (added || RecentAcquisition(c, guid)) &&
            (!batch || !batch->mutated.contains(guid));
        if (!trusted) {
            entry.initialSnapshot = false;
            entry.initialGenes.clear();
            entry.initialGrade.clear();
            entry.initialAptitude = {};
            entry.gradeLetter.clear();
            entry.gradeLevels = {};
            entry.currentCrown = 0;
            entry.hasSix = false;
            entry.six = {};
            entry.talentIds.clear();
            entry.talentNames.clear();
            entry.talentLevels.clear();
            entry.talentDescriptions.clear();
            entry.laborGrades.clear();
        }
        if (c.readyUntil > scanTime && !c.pendingSources.contains(guid) &&
            (!batch || !batch->mutated.contains(guid)))
            c.acquisitionUntil.try_emplace(guid, scanTime + scanFreshness);
        const auto hatch = c.pendingHatchTimes.find(guid);
        const auto age = hatch == c.pendingHatchTimes.end() ? -1 : c.clock.Now() - hatch->second[2];
        if (!batch && c.readyUntil <= std::chrono::steady_clock::now() && (age < 0 || age > scanFreshness.count())) {
            // A saved same-day baseline can identify new pets after a gap,
            // but today's current genes may already have been changed.
            entry.initialFactor.reset();
            entry.initialFactorName.clear();
            entry.initialGenes.clear();
        }
        if (batch) c.lastInventory.emplace_back(guid, entry.special);
        const auto [egg, place] = applyReceipt(entry);
        const auto source = CaptureSource(entry);
        if (captureReceiptBoss && batch->sources.contains(guid) &&
            batch->sources.at(guid) == AcquisitionSource::ConfirmedCapture)
            entry.bossCaptured = true;
        RememberNames(c, entry);
        c.homeCatalog.Queue(entry);
        changed |= c.community.Observe(guid, entry.configId, entry.special, source, entry.initialGrade, true,
            entry.initialFactor, entry.initialAptitude, egg, place,
            entry.initialSnapshot ? entry.talentIds : std::vector<int>{},
            entry.initialSnapshot ? entry.laborGrades : skd_share::LaborGrades{});
        if (source == AcquisitionSource::ConfirmedCapture || source == AcquisitionSource::ConfirmedHatch)
            RecordDailyUse(c, source == AcquisitionSource::ConfirmedHatch ? 4 : 3);
        changed |= StampHatch(c, entry);
        entry.caughtAt = CaptureTime(c.clock);
        if (entry.special) {
            PushAcquisition(c, entry, source);
            c.ledger.seen.insert(guid);
            ++c.ledger.total;
            ++c.ledger.exact.at(entry.special - 1u);
            c.ledger.captures.push_back(std::move(entry));
        } else {
            if (source != AcquisitionSource::Unknown) c.normalSeen.insert(guid);
            ordinary(source).push_back(std::move(entry));
        }
        changed = true;
    }
    if (!batch) c.readyUntil = std::chrono::steady_clock::now() + scanFreshness;
    // A stored origin with an empty join date is an earlier opt-out.
    if constexpr (skd_share::Configured) {
        if (!batch && c.community.origin.empty() && c.community.joined.empty() &&
            !c.community.unreadable && !c.storageError && !c.history.remaining &&
            skd_share::KnownClient(c.client) && ShareReady(c) && c.dayZone == c.clock.zone) {
            const auto player = PlayerKey(c, c.account);
            if (!c.declined.contains(player)) {
                c.grants.insert(player);
                c.drawGrants.insert(player);
                if (QueueSettings(c)) {
                    c.community.Join(today);
                    changed = true;
                } else { c.grants.erase(player); c.drawGrants.erase(player); }
            }
        }
    }
    const bool reportChanged = (!c.clearSerial || !c.community.totals.empty()) &&
        InventoryKnown(c) && c.clock.Synced() && c.dayZone == c.clock.zone &&
        c.community.Refresh(today, c.clock.Now(), c.dayZone);
    if (changed || newSightings || reportChanged) {
        ++c.todayRevision;
        // Coalesce successive batches of wild-only sightings. Stop always
        // flushes the latest snapshot even if the delayed job has not run.
        SavePlayer(c, newSightings && !changed && !c.manual ? 4000u : 0u);
    }
    WakeCommunity(c);
}

void WildReadFailure(Context& c) noexcept {
    if (c.wildReadFailed.exchange(true) || !c.core || !c.core->log) return;
    try {
        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
            StringView("SpecialKiboDaily wild sighting unavailable, keeping recorded totals"));
    } catch (...) {}
}

void PauseScan(Context& c, const std::string& owner = {}) {
    std::scoped_lock lock(c.mutex);
    c.acquisitionUntil.clear();
    c.waiting = true;
    c.lastInventory.clear();
    c.visible.clear();
    ResetHatchSession(c, owner);
    c.community.lastWall = 0;
    PauseSharing(c);
}

#include "hatch_receipts.hpp"
#include "panel_reader.hpp"

void RunScan(Context& c, const CabbirdIl2CppApiV2* api) noexcept {
    try {
        if (!api || api->api_version != 2u) return PauseScan(c);
        rt::Runtime r(*api);
        rt::Object* mine{};
        std::string key;
        try { key=CurrentPlayer(r,mine); } catch (...) {}
        const auto clock=ReadGameClock(r);
        ObserveNotice(c,r,key,clock);
        {
            std::scoped_lock lock(c.mutex);
            if (!SelectPlayer(c, key)) return;
        }
        const auto inventory = ReadInventory(r, mine);
        const auto today = clock.Day();
        if (!inventory || today.empty()) return PauseScan(c, key);
        {
            std::scoped_lock lock(c.mutex);
            // Never move a known server day back to the computer's zone
            // during a reconnect or before the new login's first sync.
            if (!clock.Synced() && (c.missingJournal || c.dayZone != 99 || !c.loginHatches.empty())) {
                c.waiting = true;
                ResetHatchSession(c, key);
                PauseSharing(c);
                return;
            }
            c.clock = clock;
        }
        DeliverAdvisory(c,r,key);
        panel_reader::Poll(c,r,mine,key,*inventory);
        auto items = PlanScan(c, today, *inventory);
        {
            std::scoped_lock lock(c.mutex);
            if (c.community.Cleared(today)) return;
            skd_wild::Restore(c.wildCursor, c.community.wild, c.community.initialScanDone);
        }
        try { LoadEggQueue(c, r, mine, key); } catch (...) {}
        std::map<std::uint64_t, CaptureEntry> captures;
        for (const auto& read : items) {
            try {
                captures.try_emplace(read.item.guid, ReadCapture(r, read.item, read.needsDescription,
                    false, read.recentReceipt, read.recorded));
            } catch (...) {}
        }
        std::vector<skd_wild::Seen> sightings, deaths;
        try {
            sightings = skd_wild::Observe(r, c.wildCursor, deaths);
            if (c.wildCursor.partial) WildReadFailure(c);
        } catch (...) { WildReadFailure(c); }
        try { ResolveSpecies(c, r, sightings, captures); } catch (...) {}
        if (key != CurrentPlayer(r, mine) || today != clock.Day()) return PauseScan(c);
        ApplyScan(c, key, today, captures, sightings);
        try { ResolveHomeTalents(c, r, key, today); } catch (...) {}
        for (const auto& seen : deaths)
            RecordDailyKill(c, seen.uuid, KillKind::Poll, today, key, seen, true);
    } catch (...) {
        PauseScan(c);
    }
}

// Callback routing must outlive Context. The service publishes the original
// before enabling callbacks and drains them before release returns.
struct DailyCallback {
    std::uintptr_t original{};
    std::atomic<const CabbirdUnityMethodHookServiceV1*> service{};
    std::atomic<CabbirdGenerationHandleV1> handle{};
    std::atomic<bool> interpreted{};
};

DailyCallback deadCallback;

struct MethodHookLease {
    const CabbirdUnityMethodHookServiceV1* service{};
    CabbirdGenerationHandleV1 lease{};

    MethodHookLease(const CabbirdUnityMethodHookServiceV1* hooks, CabbirdGenerationHandleV1 handle) noexcept
        : service(hooks) {
        if (service && service->begin_callback && handle.id != 0u &&
            !Succeeded(service->begin_callback(service->user, handle, &lease))) lease = {};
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
    rt::Object* owner{};
    const CabbirdMethodInfoV1* method{};
    bool interpreted{};
};

CabbirdStatusV1 CABBIRD_CALL RecordKillRuntime(void* raw, const CabbirdIl2CppApiV2* api) {
    auto& payload = *static_cast<KillPayload*>(raw);
    auto& c = *payload.context;
    try {
        if (!api || api->api_version != 2u || !payload.unit || !payload.owner) return Ok();
        rt::Runtime r(*api);
        constexpr auto unit = "Lens.Gameplay.Modules.BigWorld.EntityHandle";
        if (payload.interpreted && payload.method != r.Method("Lens.Gameplay.Modules.Azur.EnemyUnit",
                "OnEntityDead", "System.Void", {unit})) return Ok();
        if (!r.Value<bool>(r.Invoke(r.Method(unit, "IsValid", "System.Boolean"), payload.unit))) return Ok();
        auto* entity = r.GetProperty(payload.unit, "entity", "Lens.Gameplay.Modules.BigWorld.Entity");
        auto* data = entity ? r.Ref(entity, "data", "Lens.Gameplay.Modules.BigWorld.BaseData") : nullptr;
        if (!data || !r.Is(data, r.Class(skd_wild::monsterType))) return Ok();
        const auto id = r.PropertyValue<std::int32_t>(data, "entityId");
        if (id <= 0 || id != r.PropertyValue<std::int32_t>(payload.owner, "EntityID")) return Ok();
        if (!skd_wild::ConfirmedDead(r, data)) return Ok();
        auto* dataClass = r.ClassOf(data);
        auto* cfg = r.Invoke(r.Method(skd_wild::monsterType, "get_config", skd_wild::enemyType), data);
        if (!cfg) return Ok();
        int monsterType = -1;
        try {
            if (auto* mt = r.TryMethod(dataClass, "get_monsterType", "Lens.Gameplay.Modules.BigWorld.EMonsterType"))
                monsterType = r.Value<std::int32_t>(r.Invoke(mt, data), "Lens.Gameplay.Modules.BigWorld.EMonsterType");
        } catch (...) {}
        if (monsterType < 0) {
            try { monsterType = r.PropertyValue<std::int32_t>(data, "monsterType"); } catch (...) {}
        }
        const bool bossData = r.TypeName(data).find("KiBoBoss") != std::string::npos;
        const bool boss = monsterType == 1 || bossData;
        const bool elite = !boss && monsterType == 2;
        const bool normal = !boss && !elite && monsterType == 3;
        rt::Object* mine{};
        const auto account = CurrentPlayer(r, mine);
        if (account.empty()) return Ok();
        skd_wild::Seen sighting;
        try {
            sighting = skd_wild::Defeat(r, data, cfg, &c.wildCursor);
        } catch (...) { WildReadFailure(c); }
        // The legacy three-way breakdown is optional. Species and world
        // evidence come from Defeat even when EMonsterType is NONE.
        const auto kind = boss ? KillKind::Boss : elite ? KillKind::Elite :
                          normal ? KillKind::Normal : KillKind::Unknown;
        static_cast<void>(RecordDailyKill(c, sighting.uuid, kind, c.clock.Day(), account, sighting, true));
    } catch (...) {}
    return Ok();
}

using DeathOriginal = void(CABBIRD_CALL*)(void*, void*, const CabbirdMethodInfoV1*);

void DailyEvent(const DailyCallback& callback, void* self, void* entityHandle,
                const CabbirdMethodInfoV1* method) noexcept {
    auto original = reinterpret_cast<DeathOriginal>(callback.original);
    if (!original) return;
    const MethodHookLease lease(callback.service.load(std::memory_order_acquire),
                                callback.handle.load(std::memory_order_acquire));
    if (lease) {
        auto* c = Context::active.load(std::memory_order_acquire);
        if (c && c->running.load(std::memory_order_acquire)) {
            KillPayload payload{c, reinterpret_cast<rt::Object*>(entityHandle), reinterpret_cast<rt::Object*>(self),
                method, callback.interpreted.load()};
            static_cast<void>(lease.service->with_runtime(lease.service->user, lease.lease, RecordKillRuntime, &payload));
        }
    }
    original(self, entityHandle, method);
}

void CABBIRD_CALL DeathDetour(void* self, void* entityHandle,
                              const CabbirdMethodInfoV1* method) noexcept {
    DailyEvent(deadCallback, self, entityHandle, method);
}

#include "receipts.hpp"

void EnsureDeathHook(Context& c) noexcept {
    const auto now = GetTickCount64();
    if (now < c.nextDeathHookTry) return;
    c.nextDeathHookTry = now + 2000;
    if (!c.hooks || !c.hooks->create || !c.hooks->begin_callback || !c.hooks->end_callback ||
        !c.hooks->with_runtime) return;
    const auto install = [&](const char* methodName, const char* label,
                             CabbirdUnityMethodHookInfoV1& info, DailyCallback& callback, void* detour,
                             const char* type, const char* result,
                             std::initializer_list<CabbirdStringViewV1> params) {
        if (info.handle.id != 0u) return;
        try {
            CabbirdUnityMethodHookRequestV1 request{sizeof(request)};
            request.method.struct_size = sizeof(request.method);
            request.method.method_kind = CABBIRD_UNITY_METHOD_V1_INSTANCE;
            request.method.module_name = StringView("GameAssembly.dll");
            request.method.type_name = StringView(type);
            request.method.method_name = StringView(methodName);
            request.method.return_type = StringView(result);
            request.method.parameter_types = params.begin();
            request.method.parameter_count = static_cast<std::uint32_t>(params.size());
            request.detour = detour;
            request.passthrough = &callback.original;
            request.label = StringView(label);
            CabbirdUnityMethodHookInfoV1 created{sizeof(created)};
            const auto status = c.hooks->create(c.hooks->user, &request, &created);
            if (Succeeded(status) && created.handle.id != 0u && callback.original != 0u) {
                info = created;
                callback.interpreted.store((info.flags & CABBIRD_UNITY_METHOD_HOOK_V1_INTERPRETED) != 0u);
                callback.handle.store(info.handle, std::memory_order_release);
                callback.service.store(c.hooks, std::memory_order_release);
                Context::active.store(&c, std::memory_order_release);
            }
        } catch (...) {}
    };
    constexpr auto enemy = "Lens.Gameplay.Modules.Azur.EnemyUnit";
    const auto unit = StringView("Lens.Gameplay.Modules.BigWorld.EntityHandle");
    install("OnEntityDead", CABBIRD_DAILY_ID ".kill", c.deathHookInfo, deadCallback,
            reinterpret_cast<void*>(&DeathDetour), enemy, "System.Void", {unit});
    if (now >= c.nextReceiptTry) {
        c.nextReceiptTry = now + 30000;
        InstallReceipts(c, install);
    }
}

bool ReleaseDeathHook(Context& c) noexcept {
    Context::active.store(nullptr, std::memory_order_release);
    bool released = true;
    const auto release = [&](CabbirdUnityMethodHookInfoV1& info, DailyCallback& callback) noexcept {
        if (info.handle.id == 0u) return;
        if (!c.hooks || !c.hooks->release) {
            released = false;
            return;
        }
        CabbirdStatusV1 status{CABBIRD_STATUS_V1_FAILED, 0u, {nullptr, 0u}};
        try { status = c.hooks->release(c.hooks->user, info.handle); } catch (...) {}
        if (!Succeeded(status) && status.code != CABBIRD_STATUS_V1_NOT_FOUND) {
            released = false;
            return;
        }
        info = {sizeof(info)};
        callback.service.store(nullptr, std::memory_order_release);
        callback.handle.store({}, std::memory_order_release);
        callback.original = 0;
    };

    release(c.deathHookInfo, deadCallback);
    for (std::size_t i{}; i < c.receiptHooks.size(); ++i) release(c.receiptHooks[i], receiptCallbacks[i]);
    return released;
}

// Pre-login can show an official notice without a world or player. Keep
// map, inventory and draw work dormant on both hosts until world creation.
CabbirdStatusV1 CABBIRD_CALL ProbeLogin(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(raw);
    c.worldCreated = false;
    if (!api || api->api_version != 2 || api->struct_size < sizeof(*api))
        return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);
    try {
        auto view = *api;
        view.il2cpp_image_get_class_count = nullptr;
        view.il2cpp_image_get_class = nullptr;
        rt::Runtime r(view, &c.loginMetadata);
        try {
            const auto* created = r.TryMethod("Lens.Gameplay.Modules.Azur.AzurWorld",
                "get_WorldCreated", "System.Boolean", {}, true);
            c.worldCreated = !created || r.Value<bool>(r.Invoke(created));
        } catch (...) {}
        if (!c.worldCreated) ObserveNotice(c, r, {}, {});
        else {
            std::scoped_lock lock(c.mutex);
            if (SessionReady(c)) {
                c.notices.loginUnbound=false;
                c.notices.loginPreview.reset();
                c.notices.loginOwner.clear();
            }
        }
        return Ok();
    } catch (...) { return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE); }
}

CabbirdStatusV1 CABBIRD_CALL ScanGame(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(raw);
    EnsureDeathHook(c);
    RunScan(c, api);
    return Ok();
}

constexpr auto kLaborOptions = skd_share::LaborJobs;

CabbirdStatusV1 LoadFilter(Context& c, const CabbirdHostApiV1* host) {
    const auto config = cabbird::sdk::Host(host).Query<CabbirdConfigServiceV1>(CABBIRD_CONFIG_SERVICE_V1_ID);
    if (!config || config->struct_size < sizeof(CabbirdConfigServiceV1) ||
        !config->register_schema || !config->read || !config->write_atomic)
        return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);
    constexpr std::string_view id = "filter";
    constexpr std::uint32_t version = 1;
    constexpr std::string_view schema =
        R"({"type":"object","properties":{"queryDays":{"type":"integer"},"querySource":{"type":"integer"},"historyKind":{"type":"integer","minimum":-1,"maximum":5},"historySource":{"type":"integer","minimum":0,"maximum":1},"historySort":{"type":"integer","minimum":0,"maximum":3},"memoryDays":{"type":"integer","minimum":-1,"maximum":36500},"historyDays":{"type":"integer","minimum":-1,"maximum":36500},"historySection":{"type":"integer","minimum":0,"maximum":63},"labor":{"type":"integer","minimum":0,"maximum":11},"hatchEgg":{"type":"integer","minimum":-2},"hatchMask":{"type":"integer","minimum":-2,"maximum":4095},"hatchSpecial":{"type":"integer","minimum":-1,"maximum":5},"hatchQuery":{"type":"string"},"eggQuery":{"type":"string"},"shareDraws":{"type":"array","items":{"type":"string"}},"sharingScope":{"type":"integer"},"declined":{"type":"array","items":{"type":"string"}},"destination":{"type":"string"},"sharing":{"type":"array","items":{"type":"string"}},"factorFilter":{"type":"integer"},"factorQuery":{"type":"string"},"factorSpecies":{"type":"integer","minimum":0},"aptitudeFilter":{"type":"integer","minimum":-1,"maximum":5},"aptitudeQuery":{"type":"string"},"wishlist":{"type":"string"},"summaryQuery":{"type":"string"},"summarySort":{"type":"boolean"}},"required":["labor"],"additionalProperties":false})";
    CabbirdGenerationHandleV1 handle{};
    auto status = config->register_schema(config->user, StringView(id), version,
        {reinterpret_cast<const std::uint8_t*>(schema.data()), schema.size()}, &handle);
    if (!Succeeded(status)) return status;
    c.settings.Bind(host, config.get(), id, version);
    std::uint32_t loaded{};
    std::size_t size{};
    status = config->read(config->user, StringView(id), &loaded, {}, &size);
    if (status.code == CABBIRD_STATUS_V1_NOT_FOUND) return Ok();
    if (!Succeeded(status) && status.code != CABBIRD_STATUS_V1_BUFFER_TOO_SMALL) return status;
    if (loaded != version || !size) return MakeStatus(CABBIRD_STATUS_V1_FAILED);
    std::string doc(size, '\0');
    status = config->read(config->user, StringView(id), &loaded,
        {reinterpret_cast<std::uint8_t*>(doc.data()), doc.size()}, &size);
    if (!Succeeded(status) || loaded != version || size > doc.size()) return MakeStatus(CABBIRD_STATUS_V1_FAILED);
    doc.resize(size);
    const auto saved = nlohmann::json::parse(doc);
    const auto labor = saved.at("labor").get<std::int32_t>();
    if (labor && std::ranges::find(kLaborOptions, labor) == kLaborOptions.end())
        return MakeStatus(CABBIRD_STATUS_V1_FAILED);
    c.selectedLabor = labor;
    const int period = saved.value("queryDays", 7), source = saved.value("querySource", 3);
    if (std::ranges::find(skd_share::Periods, period) != skd_share::Periods.end()) c.queryDays = period;
    if (std::ranges::find(skd_share::Sources, source) != skd_share::Sources.end()) c.querySource = source;
    c.historyKind = std::clamp(saved.value("historyKind", -1), -1, 5);
    c.historySource = std::clamp(saved.value("historySource", 0), 0, 1);
    c.historySort = std::clamp(saved.value("historySort", 0), 0, 3);
    c.historyDays = std::clamp(saved.value("historyDays", 7), -1, 36500);
    c.memoryDays = std::clamp(saved.value("memoryDays", -1), -1, 36500);
    const auto section = saved.value("historySection", 0);
    c.historySection = section >= 0 && section <= 7 ? section : 0;
    c.hatchEgg = saved.value("hatchEgg", 0);
    c.hatchMask = saved.value("hatchMask", -2);
    c.hatchSpecial = saved.value("hatchSpecial", -1);
    const auto eggQuery = saved.value("eggQuery", "");
    if (eggQuery.size() < c.eggQuery.size())
        std::memcpy(c.eggQuery.data(), eggQuery.data(), eggQuery.size());
    const auto hatchQuery = saved.value("hatchQuery", "");
    if (hatchQuery.size() < c.hatchQuery.size())
        std::memcpy(c.hatchQuery.data(), hatchQuery.data(), hatchQuery.size());
    const int filter = saved.value("factorFilter", 0);
    if (skd_share::Flash(filter)) c.factorFilter = filter;
    c.factorSpecies = saved.value("factorSpecies", 0);
    const auto query = saved.value("factorQuery", "");
    if (query.size() < c.factorQuery.size()) std::memcpy(c.factorQuery.data(), query.data(), query.size());
    c.aptitudeFilter = saved.value("aptitudeFilter", -1);
    const auto aptitudeQuery = saved.value("aptitudeQuery", "");
    if (aptitudeQuery.size() < c.aptitudeQuery.size())
        std::memcpy(c.aptitudeQuery.data(), aptitudeQuery.data(), aptitudeQuery.size());
    const auto wishes = saved.value("wishlist", "");
    if (wishes.size() < c.wishlistText.size()) std::memcpy(c.wishlistText.data(), wishes.data(), wishes.size());
    const auto summary = saved.value("summaryQuery", "");
    if (summary.size() < c.summaryQuery.size()) std::memcpy(c.summaryQuery.data(), summary.data(), summary.size());
    c.summarySort = saved.value("summarySort", false);

    if (saved.contains("declined")) saved.at("declined").get_to(c.declined);
    if constexpr (skd_share::Configured) {
        if (saved.value("sharingScope", 0) == 3 && skd_share::StoredOrigin(saved.value("destination", "")) == skd_share::Origin &&
            saved.contains("sharing") && saved.at("sharing").is_array()) {
            if (saved.contains("shareDraws")) saved.at("shareDraws").get_to(c.drawGrants);
            for (const auto& grant : saved.at("sharing"))
                if (grant.is_string()) c.grants.insert(grant.get<std::string>());
        }
    }
    return Ok();
}

// The published SDK only exposes the verified profile document. Use a
// host client selector when the compiling SDK and running host both expose it.
// A present selector that rejects the binding must never fall back to a guess.
template<class Profile>
std::string JournalClient(const Profile* profile, std::string_view bound) {
    if constexpr (requires { profile->client; }) {
        if (profile && profile->struct_size >= offsetof(Profile, client) + sizeof(profile->client) &&
            profile->service_version == CABBIRD_PROFILE_SERVICE_V1_VERSION && profile->client) {
            CabbirdStringViewV1 client{};
            if (Succeeded(profile->client(profile->user, &client)) && client.data &&
                skd_share::KnownClient(std::string_view(client.data, client.size)))
                return {client.data, client.size};
            return {};
        }
    }
    return std::string(bound);
}

CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output) return MakeStatus(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        const cabbird::sdk::Host services(host);
        // The active per-client document supplies both the stock host's region
        // and the scanner layout. Never select a different region on failure.
        const auto binding = cabbird::sdk::LoadProfile(services, "compatibility.profile.json",
            {"ap", "GameAssembly.dll", ".text", "kibo-daily-region-v1"});
        std::string_view boundClient;
        if (binding) {
            constexpr std::string_view clients[] = {"", "cn", "global", "jp"};
            const auto& layout = binding.value().layout;
            if (const auto it = layout.find("client"); it != layout.end() && it->second < std::size(clients))
                boundClient = clients[it->second];
        }
        const auto profile = services.Query<CabbirdProfileServiceV1>(CABBIRD_PROFILE_SERVICE_V1_ID);
        c->client = JournalClient(profile.get(), boundClient);
        c->core = services.Query<CabbirdCoreServiceV1>(CABBIRD_CORE_SERVICE_V1_ID).get();
        c->ui = services.Query<CabbirdUiServiceV1>(CABBIRD_UI_SERVICE_V1_ID).get();
        c->windows = services.Query<CabbirdWindowServiceV1>(CABBIRD_WINDOW_SERVICE_V1_ID).get();
        c->il2cpp = services.Query<CabbirdIl2CppServiceV2>(CABBIRD_IL2CPP_SERVICE_V2_ID, 2u).get();
        c->hooks = services.Query<CabbirdUnityMethodHookServiceV1>(CABBIRD_UNITY_METHOD_HOOK_SERVICE_V1_ID).get();
        if (const auto* paths = services.Query<CabbirdPluginStateServiceV1>(CABBIRD_PLUGIN_STATE_SERVICE_V1_ID).get();
            paths && paths->struct_size >= sizeof(CabbirdPluginStateServiceV1))
            c->stateDirectory = PluginStateDirectoryString(paths);
        c->storage = services.Query<CabbirdStorageServiceV1>(CABBIRD_STORAGE_SERVICE_V1_ID, CABBIRD_STORAGE_SERVICE_V1_VERSION).get();
        c->ranks.art.lifecycle=services.Query<CabbirdGameLifecycleServiceV1>(
            CABBIRD_GAME_LIFECYCLE_SERVICE_V1_ID,CABBIRD_GAME_LIFECYCLE_SERVICE_V1_VERSION).get();
        c->scheduler = services.Query<CabbirdSchedulerServiceV1>(CABBIRD_SCHEDULER_SERVICE_V1_ID, CABBIRD_SCHEDULER_SERVICE_V1_VERSION).get();
        if (!c->core || !c->core->log || !c->ui || !c->windows ||
            !c->windows->register_window || !c->windows->release_window || !c->windows->state ||
            !c->windows->begin || !c->windows->end || !c->il2cpp ||
            c->il2cpp->struct_size < sizeof(CabbirdIl2CppServiceV2) || !c->il2cpp->with_runtime_v2 ||
            !c->hooks || !c->hooks->create || !c->hooks->release || !c->hooks->begin_callback ||
            !c->hooks->end_callback || !c->hooks->with_runtime)
            return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);
        if (!c->storage || c->storage->struct_size < sizeof(CabbirdStorageServiceV1) ||
            !c->storage->read || !c->storage->write_atomic || !c->scheduler ||
            c->scheduler->struct_size < sizeof(CabbirdSchedulerServiceV1) ||
            !c->scheduler->schedule || !c->scheduler->cancel)
            return MakeStatus(CABBIRD_STATUS_V1_UNAVAILABLE);

        if (auto result = LoadFilter(*c, host); !Succeeded(result)) return result;
        const auto stateDir = skd_push::Utf8Path(c->stateDirectory);
        const auto cabbirdRoot = stateDir.empty() ? std::filesystem::path{} :
            stateDir.parent_path().parent_path().parent_path();
        // Optional external channels must never prevent the journal from loading.
        try {
            if (!Succeeded(c->push.Init(host, cabbirdRoot, stateDir, &c->text, c->core, c->ui)))
                c->push.ready = false;
        } catch (...) { c->push.ready = false; }
        c->restoreState=skd_backup::Apply(c->stateDirectory);
        c->advisoryInput=services.Query<CabbirdInputServiceV1>(CABBIRD_INPUT_SERVICE_V1_ID).get();
        ReadNoticeStore(*c);
        const auto ipc=services.Query<CabbirdIpcServiceV1>(CABBIRD_IPC_SERVICE_V1_ID);
        if (ipc && ipc->struct_size>=sizeof(CabbirdIpcServiceV1) && ipc->register_endpoint && ipc->unregister_endpoint && ipc->invoke)
            c->notices.ipc=ipc.get();
        if (auto result = skd_draw::Load(host, c->text, c->client, c->draws); !Succeeded(result)) return result;
        // Stock hosts expose no active-plugin list. A legacy entry owns the
        // same hotkey, HUD and hooks. Keep the journal usable beside it.
        std::filesystem::path package;
        const auto check = cabbird::plugins::CheckSuitePackages(c->core, {"SpecialKiboMarkers"}, package);
        const bool installed = check.code == CABBIRD_STATUS_V1_CONFLICT;
        c->legacyMarkers = installed && !cabbird::plugins::CooperatingPackage(
            package.parent_path() / "SpecialKiboMarkers", "cabbird.special-kibo-markers", "1.1.12");
        if ((Succeeded(check) || (installed && !c->legacyMarkers)) && binding && !boundClient.empty() && boundClient == c->client)
            c->markersBound = Succeeded(c->markers.Bind(host, c->text, binding.value()));
        *output = c.release();
        return Ok();
    } catch (...) { return MakeStatus(CABBIRD_STATUS_V1_FAILED); }
}

CabbirdStatusV1 CABBIRD_CALL Start(void* raw) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        c.nextPoll = c.nextWorldProbe = {};
        c.loginMetadata.Clear();
        c.worldCreated = false;
        const auto title = c.text.Text("window.title", "Azur Daily");
        CabbirdWindowSpecV1 spec{sizeof(spec)};
        spec.id = StringView(CABBIRD_DAILY_ID);
        spec.title = StringView(title);
        spec.initial_width = 540.0f;
        spec.initial_height = 460.0f;
        spec.minimum_width = 300.0f;
        spec.minimum_height = 230.0f;
        spec.default_open = 1;
        const auto status = c.windows->register_window(c.windows->user, &spec, &c.window);
        if (!Succeeded(status)) return status;
        if (auto result = skd_draw::Start(c.draws.get()); !Succeeded(result)) {
            c.windows->release_window(c.windows->user, c.window);
            c.window = {};
            return result;
        }
        if (c.markersBound) {
            const auto scan = c.markers.Start();
            c.legacyMarkers = scan.code == CABBIRD_STATUS_V1_CONFLICT;
            if (!Succeeded(scan) && !c.legacyMarkers)
                c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView("Azur Daily: marker startup failed"));
        }
        auto& art=c.ranks.art;
        if(const auto* service=art.lifecycle;service&&service->struct_size>=sizeof(CabbirdGameLifecycleServiceV1)&&
           service->register_stop_cleanup&&!art.cleanup.id){
            if(!Succeeded(service->register_stop_cleanup(service->user,CleanupCardArt,&c,&art.cleanup)))art.cleanup={};
        }
        if (const auto* ipc=c.notices.ipc) {
            const auto endpoint=cabbird::plugins::activity::Endpoint();
            if (!Succeeded(ipc->register_endpoint(ipc->user,&endpoint,ReadSkillActivity,&c,&c.notices.endpoint)))
                c.notices.endpoint={};
            const auto link=cabbird::plugins::panel_link::Endpoint();
            if (!Succeeded(ipc->register_endpoint(ipc->user,&link,QueuePanel,&c,&c.panelEndpoint)))
                c.panelEndpoint={};
        }
        c.running.store(true, std::memory_order_release);
        c.push.StartWorker();
        {
            std::scoped_lock lock(c.mutex);
            if (!c.notices.data.profiles.empty()) WakeNotices(c,0);
        }
        {
            std::scoped_lock lock(c.persistMutex);
            c.persistStopping = false;
            SchedulePersistLocked(c, 0u);
        }
        return Ok();
    } catch (...) { return MakeStatus(CABBIRD_STATUS_V1_FAILED); }
}

CabbirdStatusV1 CABBIRD_CALL Stop(void* raw, std::uint32_t) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        c.running.store(false, std::memory_order_release);
        c.community.survey.Tick(GetTickCount64(), false);
        c.community.lastWall = 0;
        const bool markersStopped = Succeeded(c.markers.Stop());
        const bool drawStopped = Succeeded(skd_draw::Stop(c.draws.get()));
        const bool pushStopped = c.push.Stop();
        const bool hooksReleased = ReleaseDeathHook(c);
        const bool noticesReleased=StopNotices(c);
        const bool ranksReleased = StopRanks(c);
        const bool networkReleased = StopCommunity(c) && noticesReleased && ranksReleased;
        // The host has drained Worker callbacks. Queued tasks cannot reacquire a
        // callback lease, so cancel the scheduled item and finish the state writes here.
        CabbirdGenerationHandleV1 task{};
        {
            std::scoped_lock lock(c.persistMutex);
            c.persistStopping = true;
            task = std::exchange(c.persistTask, {});
        }
        if (task.id) {
            const auto status = c.scheduler->cancel(c.scheduler->user, task);
            if (!Succeeded(status) && status.code != CABBIRD_STATUS_V1_CANCELLED &&
                status.code != CABBIRD_STATUS_V1_NOT_FOUND)
                LogPersistFailure(c, "pending state", status.code, "cancel");
        }
        const bool filterSaved = c.settings.Flush();
        const bool persisted = FlushPersist(c) && filterSaved;
        CabbirdStatusV1 result = markersStopped && drawStopped && pushStopped && hooksReleased && networkReleased && persisted ? Ok() : MakeStatus(CABBIRD_STATUS_V1_FAILED);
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

// Called after the two Game snapshots have returned. Keep the potentially
// long history walk outside both locks and verify the character again on use.
void RefreshDrawDays(Context& c) {
    std::shared_ptr<const skd_draw::View> view;
    std::string today;
    int zone{};
    std::int64_t now{};
    {
        std::scoped_lock lock(c.mutex);
        if (!ShareReady(c) || c.dayZone != c.clock.zone || c.history.remaining ||
            c.storageError || c.deleteStatus == 1) return;
        view = skd_draw::Snapshot(c.draws.get(), c.account);
        if (!view || !view->complete || view->sync.active || view->sync.code) return;
        today = c.ledger.date;
        zone = c.dayZone;
        now = c.clock.Now();
        if (c.drawDay == today && c.drawAccount == view->account && c.drawVersion == view->version &&
            c.drawInfos.lock() == view->infos) return;
    }
    const auto days = skd_share::DrawDays(view->verified, *view->infos, zone, now);
    std::scoped_lock lock(c.mutex);
    if (!ShareReady(c) || c.dayZone != zone || c.account != view->account ||
        c.ledger.date != today || c.history.remaining || c.deleteStatus == 1) return;
    bool changed = false;
    for (const auto& [date, rows] : days) {
        if (date > today || c.LocalOnly(date) || c.history.drawExcluded.contains(date)) continue;
        changed |= c.pulls.Put(date, rows, zone);
    }
    if (changed) RecordDailyUse(c, 5);
    changed |= c.pulls.AfterSync(today, Sharing(c) && ShareDraws(c));
    c.drawAccount = view->account;
    c.drawVersion = view->version;
    c.drawInfos = view->infos;
    c.drawDay = today;
    if (changed) SavePlayer(c);
}

void CABBIRD_CALL Update(void* raw, double) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        if (!c.running.load(std::memory_order_acquire)) return;
        const auto now = std::chrono::steady_clock::now();
        if (now >= c.nextWorldProbe) {
            const bool wasLive = c.worldCreated;
            c.nextWorldProbe = now + std::chrono::milliseconds(250);
            if (!Succeeded(c.il2cpp->with_runtime_v2(c.il2cpp->user, ProbeLogin, &c))) c.worldCreated = false;
            if (!c.worldCreated && wasLive) {
                PauseScan(c);
                std::scoped_lock lock(c.mutex);
                EndActivity(c);
                c.loginHatches.clear();
            }
            if (c.worldCreated && !wasLive) c.nextPoll = {};
        }
        if(c.ranks.art.work.load()&&c.ranks.art.cleanup.id&&
           !Succeeded(c.il2cpp->with_runtime_v2(c.il2cpp->user,ReadCardArt,&c))){
            std::scoped_lock lock(c.mutex);
            if(GetTickCount64()>=c.ranks.art.deadline)c.ranks.art.work.store(false);
        }
        if (!c.worldCreated) return;
        skd_draw::Update(c.draws.get());
        // Keep scan progress independent of the journal's two-second cadence.
        // A completed sweep advances the next normal poll, never adds a second one.
        const bool swept = c.markers.Update();
        if (!swept && now < c.nextPoll) {
            if(now>=c.nextPicker){
                bool pending{};
                {
                    std::scoped_lock lock(c.mutex);
                    const auto& b=c.ranks.builds;
                    pending=b.open&&b.request&&(b.request!=-2||b.scan)&&!c.ranks.task;
                }
                c.nextPicker=now+std::chrono::milliseconds(pending?50:125);
                if(pending)c.il2cpp->with_runtime_v2(c.il2cpp->user,panel_reader::ReadSelection,&c);
            }
            return;
        }
        c.nextPicker=now+std::chrono::milliseconds(50);
        c.nextPoll = now + std::chrono::seconds(2);
        if (!Succeeded(c.il2cpp->with_runtime_v2(c.il2cpp->user, ScanGame, &c))) PauseScan(c);
        else { RefreshDrawDays(c); NoticeSession(c,swept); }
    } catch (...) {}
}

void DailyLine(const CabbirdUiServiceV1* ui, CabbirdStringViewV1 text) {
    if (HAS_UI_FIELD(ui, text_wrapped)) ui->text_wrapped(ui->user, text);
    else ui->text(ui->user, text);
}

void DrawMissingJournal(const CabbirdUiServiceV1* ui, Context& c) {
    DailyLine(ui, StringView(c.text.Text("history.missing_today",
        "Journal missing. New records stay local until 04:00 server time to prevent duplicate uploads.")));
}

void DrawExcludedDeaths(const CabbirdUiServiceV1* ui, Context& c, const std::array<std::uint64_t, 2>& counts) {
    if (!counts[0] && !counts[1]) return;
    const auto common = std::to_string(counts[0]), rare = std::to_string(counts[1]);
    const std::string_view values[]{rare, common};
    DailyLine(ui, StringView(c.text.Format("history.excluded",
        "Unverified old deaths excluded from counts and uploads: {0} special, {1} ordinary", values)));
}

// Keep a complete chip or statistic on one line where possible. The host
// reports the outer window size, including margins and the scroll bar.
struct JournalRow {
    const CabbirdUiServiceV1* ui;
    float width{}, height{}, used{};
    explicit JournalRow(const CabbirdUiServiceV1* service) : ui(service) {
        if (HAS_UI_FIELD(ui, get_window_size)) ui->get_window_size(ui->user, &width, &height);
    }
    bool Fits(std::string_view caption, bool button) {
        if (!width || !HAS_UI_FIELD(ui, overlay_measure_text)) return true;
        float size{}, line{};
        ui->overlay_measure_text(ui->user, StringView(caption), 0, &size, &line);
        const auto extent = size + (button ? 2.2f : 1.6f) * line;
        const bool fits = !used || used + extent < width - 4 * line;
        used = (fits ? used : 0) + extent;
        return fits;
    }
    void Next(std::string_view caption, bool first) {
        if (first) used = 0;
        if (Fits(caption, true) && !first && HAS_UI_FIELD(ui, same_line)) ui->same_line(ui->user, 0, -1);
    }
};

bool DailyButton(const CabbirdUiServiceV1* ui, const std::string& label, bool active) {
    if (HAS_UI_FIELD(ui, button_selected))
        return ui->button_selected(ui->user, StringView(label), 0, 0, active, true) != 0;
    return ui->button(ui->user, StringView(active ? "[x] " + label : label), 0, 0) != 0;
}

// Use the same native picker for long or localized filter lists. SDKs
// without a combo can still reach every option with wrapping buttons.
template<std::size_t N>
bool JournalChoice(const CabbirdUiServiceV1* ui, const std::string& caption,
                   const std::array<std::string, N>& options, std::size_t& current) {
    if (HAS_UI_FIELD(ui, combo)) {
        std::array<CabbirdStringViewV1, N> items{};
        for (std::size_t i = 0; i < N; ++i) items[i] = StringView(options[i]);
        if (HAS_UI_FIELD(ui, set_next_item_width) && HAS_UI_FIELD(ui, overlay_measure_text)) {
            float glyph{}, em{};
            ui->overlay_measure_text(ui->user, StringView("Ag"), 0, &glyph, &em);
            if (em > 0) ui->set_next_item_width(ui->user, 18 * em);
        }
        return ui->combo(ui->user, StringView(caption), items.data(), N, &current) != 0;
    }
    JournalRow row(ui);
    for (std::size_t i = 0; i < N; ++i) {
        row.Next(options[i], i == 0);
        if (DailyButton(ui, options[i] + "##" + caption + "-" + std::to_string(i), i == current)) {
            current = i;
            return true;
        }
    }
    return false;
}

bool JournalVariant(const CabbirdUiServiceV1* ui, Context& c, int& type, const std::string& all) {
    std::array<std::string, 7> options{all, c.text.Text("apt.ordinary", "Ordinary")};
    for (int i = 1; i <= 5; ++i) options[i + 1] = SpecialTypeText(c.text, i);
    auto selected = static_cast<std::size_t>(type + 1);
    if (!JournalChoice(ui, c.text.Text("nav.variant", "Variant") + "###skd-variant", options, selected)) return false;
    type = static_cast<int>(selected) - 1;
    return true;
}

#include "rainbow_ui.hpp"
#include "home_ui.hpp"
#include "community_ui.hpp"
#include "aptitudes_ui.hpp"
#include "peer_ui.hpp"
#include "hatch_ui.hpp"

// World filter 9910 resolves to these species in adventure maps 100 and
// 101. The species schedule and an individual's PetSpecialType are separate.
bool WeeklySpecies(int id) { return id == 500313 || id == 500220; }

void DrawDetails(const CabbirdUiServiceV1* ui, Context& c, const CaptureEntry& entry,
                 const EntryOrigin& origin = {}) {
    const std::string nameArg = entry.name;
    const std::string_view nameArgs[]{nameArg};
    DailyLine(ui, StringView(c.text.Format("capture.name", "Name: {0}", nameArgs)));
    if (WeeklySpecies(entry.configId)) {
        DailyLine(ui, StringView(c.text.Text("weekly.schedule",
            "Weekly species · wild spawns refresh on Mondays and Thursdays")));
        if (!entry.special) DailyLine(ui, StringView(c.text.Text("weekly.unmarked",
            "No individual variant was recorded")));
    }
    if (entry.special) {
        const std::string typeArg = SpecialTypeText(c.text, entry.special);
        const std::string_view typeArgs[]{typeArg};
        DailyLine(ui, StringView(c.text.Format("capture.type", "Type: {0}", typeArgs)));
    }
    if (entry.latestVariant) {
        const auto latest = *entry.latestVariant ? SpecialTypeText(c.text, *entry.latestVariant) :
            c.text.Text("apt.ordinary", "Ordinary");
        const std::string_view args[]{latest};
        DailyLine(ui, StringView(c.text.Format("capture.latest_type", "Latest type · {0} · original type retained", args)));
    }
    const std::string sourceArg = CaptureSourceText(c.text, entry);
    const std::string_view sourceArgs[]{sourceArg};
    DailyLine(ui, StringView(c.text.Format("capture.source", "Source: {0}", sourceArgs)));
    if (CaptureSource(entry) == AcquisitionSource::Unknown)
        DailyLine(ui, StringView(c.text.Text("capture.pending", "If the game supplies the missing source later today, this entry will update automatically.")));
    if (skd_share::Measured(static_cast<int>(CaptureSource(entry)))) {
        DrawEntryOrigin(ui, c, entry, origin);
        DrawInitialAptitudes(ui, c, entry);
        DrawEntryComparison(ui, c, entry, origin);
        if (CaptureSource(entry) == AcquisitionSource::ConfirmedHatch && origin.known && origin.egg.Valid())
            DrawEggPeers(ui, c, origin.egg.id, -2, entry.guid);
        if (skd_share::Flash(entry.special)) DrawFactorDetail(ui, c, entry);
    }
    const std::string timeArg = entry.caughtAt;
    const std::string_view timeArgs[]{timeArg};
    DailyLine(ui, StringView(c.text.Format("capture.time", "Recorded at: {0}", timeArgs)));
    if (entry.hatchObserved) {
        int zone;
        {
            std::scoped_lock lock(c.mutex);
            zone = c.dayZone;
        }
        const auto show = [&](const std::string& label, std::uint32_t at) {
            if (at) DailyLine(ui, StringView(label + " · " + ShareTime(at, zone)));
        };
        show(c.text.Text("hour.start", "Incubation started"), entry.hatchStart);
        show(c.text.Text("hour.estimated", "Estimated hatch"), entry.hatchFinish);
        show(c.text.Text("hour.received", "Hatch reward observed"), entry.hatchObserved);
    }
    const std::string level = std::to_string(entry.lv),
        exp = std::to_string(entry.exp), rank = std::to_string(entry.rank);
    const std::string_view baseArgs[]{level, exp, rank};
    DailyLine(ui, StringView(c.text.Format("capture.base",
        "Level {0} / EXP {1} / Rank {2}", baseArgs)));
    const std::string favorLv = std::to_string(entry.favorLv),
        favorVal = std::to_string(entry.favorVal), grade = std::to_string(entry.grade);
    const std::string gradePrefix = GradePrefix(entry);
    const std::string_view favorArgs[]{favorLv, favorVal, grade, gradePrefix};
    DailyLine(ui, StringView(c.text.Format("capture.favor",
    "Favor Lv.{0} ({1}) / Grade {3}{2}", favorArgs)));
    if (entry.hasSix) {
        const auto names = StatNames(c.text);
        DailyLine(ui, StringView(c.text.Text("detail.six", "Six stats")));
        for (std::size_t i = 0; i < entry.six.size(); ++i) {
            static constexpr std::array<const char*, 9> letters{
                "F", "E", "D", "C", "B", "A", "S", "SS", "SSS"};
            const auto gradeLevel = entry.gradeLevels[i];
            const char* letter = gradeLevel >= 1 && gradeLevel <= 9 ? letters[gradeLevel - 1] : "";
            char line[128]{};
            if (i == 3)
                std::snprintf(line, sizeof(line), "%s %s: %.1f%% + %.1f%%", letter, names[i].c_str(),
                    entry.six[i].base / 100.0f, entry.six[i].extra / 100.0f);
            else
                std::snprintf(line, sizeof(line), "%s %s: %.0f + %.0f", letter, names[i].c_str(),
                    entry.six[i].base, entry.six[i].extra);
            DailyLine(ui, StringView(line));
        }
    }
    else {
        DailyLine(ui, StringView(c.text.Text("normal.no_six", "Panel base values and bonuses unavailable.")));
    }
    if (entry.baseSpeed > 0.0f && entry.speed) {
        char value[64]{};
        std::snprintf(value, sizeof(value), "%.0f",
            std::floor(entry.baseSpeed * entry.speed / 10000.0 / 100.0 * 1.10));
        const std::string_view args[]{value};
        DailyLine(ui, StringView(c.text.Format("detail.mount_speed", "Mount speed: {0}", args)));
    } else if (entry.speed) {
        char value[64]{};
        std::snprintf(value, sizeof(value), "%.2f", entry.speed / 100.0);
        const std::string_view args[]{value};
        DailyLine(ui, StringView(c.text.Format("detail.speed_multiplier", "Speed multiplier: {0}%", args)));
    }
    if (entry.height) {
        const std::string body = BodyName(c.text, entry.height);
        const std::string_view bodyArgs[]{body};
        DailyLine(ui, StringView(c.text.Format("detail.body", "Body: {0}", bodyArgs)));
        char value[64]{};
        std::snprintf(value, sizeof(value), "%.0f", entry.height / 10000.0);
        const std::string_view heightArgs[]{value};
        DailyLine(ui, StringView(c.text.Format("detail.height", "Height: {0}cm", heightArgs)));
    }
    if (entry.petStage) {
        const std::string stage = StageName(c.text, entry.petStage);
        const std::string_view stageArgs[]{stage};
        DailyLine(ui, StringView(c.text.Format("detail.stage", "Stage: {0}", stageArgs)));
    }
    if (!entry.elementNames.empty()) {
        std::string e = c.text.Text("detail.elements", "Elements: ");
        for (const auto& name : entry.elementNames) e += name + " ";
        DailyLine(ui, StringView(e));
    } else if (!entry.elements.empty()) {
        std::string e = c.text.Text("detail.element_ids", "Element IDs: ");
        for (const auto id : entry.elements) e += std::to_string(id) + " ";
        DailyLine(ui, StringView(e));
    }
    if (!entry.raceNames.empty()) {
        std::string rr = c.text.Text("detail.races", "Races: ");
        for (const auto& name : entry.raceNames) rr += name + " ";
        DailyLine(ui, StringView(rr));
    } else if (!entry.races.empty()) {
        std::string rr = c.text.Text("detail.race_ids", "Race IDs: ");
        for (const auto id : entry.races) rr += std::to_string(id) + " ";
        DailyLine(ui, StringView(rr));
    }
    if (!entry.factorNames.empty()) {
        std::string factors = c.text.Text("detail.factors", "Factors: ");
        bool factorFirst = true;
        for (int pass = 0; pass < 2; ++pass)
            for (std::size_t i = 0; i < entry.factorNames.size(); ++i) {
                const bool innate = i < entry.factorInnate.size() && entry.factorInnate[i];
                if (innate != (pass == 0)) continue;
                if (!factorFirst) factors += " / ";
                factorFirst = false;
                if (innate) factors += c.text.Text("detail.innate_prefix", "Innate·");
                factors += entry.factorNames[i];
            }
        DailyLine(ui, StringView(factors));
    }
    DrawHomeDetail(ui, c, entry);
    ui->separator(ui->user);
    DailyLine(ui, StringView(c.text.Text("capture.book", "Dex entry")));
    if (entry.desc.empty()) DailyLine(ui, StringView(c.text.Text("capture.no_desc", "No dex description available.")));
    else DailyLine(ui, StringView(entry.desc));
}

void DrawHatchTotal(const CabbirdUiServiceV1* ui, Context& c, std::size_t special, std::size_t ordinary) {
    const auto total = std::to_string(special + ordinary);
    const auto rare = std::to_string(special), normal = std::to_string(ordinary);
    const std::string_view args[]{total, rare, normal};
    DailyLine(ui, StringView(c.text.Format("status.hatch_summary",
        "Hatches including estimates: {0} total, {1} special, {2} ordinary", args)));
}

std::int32_t LaborScore(const CaptureEntry& entry, std::int32_t job) {
    for (const auto& [id, score] : entry.laborGrades) if (id == job) return score;
    return -1;
}

constexpr std::size_t kPageSize = 20;
struct CapturePage {
    std::size_t count{}, unfiltered{};
    std::array<std::size_t, kLaborOptions.size()> byJob{};
    std::vector<CaptureEntry> entries;
    std::map<std::uint64_t, EntryOrigin> origins;
    EntryOrigin Source(std::uint64_t id) const {
        const auto found = origins.find(id);
        return found == origins.end() ? EntryOrigin{} : found->second;
    }
};

// Called under the records lock. Only copy detailed data for the visible page.
// No pointers into the live or archived records leave this scope.
CapturePage CaptureRows(const DailyRecords& day, int page, std::int32_t labor, std::size_t& index) {
    CapturePage result;
    const auto& source = page == 1 ? day.ledger.captures : page == 2 ? day.normalCaptures : day.eggCaptures;
    result.unfiltered = source.size();
    std::vector<const CaptureEntry*> order;
    if (page == 2) {
        for (const auto& entry : source) {
            for (std::size_t i{}; i < kLaborOptions.size(); ++i)
                if (LaborScore(entry, kLaborOptions[i]) >= 0) ++result.byJob[i];
            if (labor && LaborScore(entry, labor) >= 0) order.push_back(&entry);
        }
        if (labor)
            std::stable_sort(order.begin(), order.end(), [labor](const auto* a, const auto* b) {
                return LaborScore(*a, labor) > LaborScore(*b, labor);
            });
    } else if (page == 3) {
        for (const auto& entry : source) order.push_back(&entry);
        for (const auto& entry : day.ledger.captures)
            if (Hatch(CaptureSource(entry))) order.push_back(&entry);
    }
    if (page == 3)
        std::stable_sort(order.begin(), order.end(), [](const auto* a, const auto* b) {
            return CaptureOrder(*a) < CaptureOrder(*b);
        });
    const bool sorted = page == 3 || (page == 2 && labor);
    result.count = sorted ? order.size() : source.size();
    index = (std::min)(index, result.count ? (result.count - 1) / kPageSize : 0);
    const auto first = index * kPageSize;
    const auto end = (std::min)(first + kPageSize, result.count);
    result.entries.reserve(end - first);
    for (auto i = first; i < end; ++i) {
        const auto& entry = sorted ? *order[i] : source[i];
        result.entries.push_back(entry);
        auto origin = OriginOf(day, entry);
        if (origin.known) result.origins.emplace(entry.guid, std::move(origin));
    }
    return result;
}

void DrawCaptures(const CabbirdUiServiceV1* ui, Context& c, int page, const CapturePage& rows,
                  std::uint64_t selected, std::int32_t labor, bool historic = false) {
    if (page == 2 && historic) {
        const auto label = c.detailTrades ? c.text.Text("past.hide", "Hide trade filters") :
                                          c.text.Text("past.filter", "Filter by trade");
        if (DailyButton(ui, label + "##skd-detail-filters", c.detailTrades)) c.detailTrades = !c.detailTrades;
    }
    if (page == 2 && (!historic || c.detailTrades)) {
        std::array<std::string, kLaborOptions.size() + 1> jobs;
        std::size_t selectedJob{};
        for (std::size_t i = 0; i < jobs.size(); ++i) {
            const auto id = i ? kLaborOptions[i - 1] : 0;
            if (id == labor) selectedJob = i;
            const auto name = id ? LaborName(c.text, id) : c.text.Text("normal.all", "All trades");
            const auto amount = std::to_string(i ? rows.byJob[i - 1] : rows.unfiltered);
            const std::string_view args[]{name, amount};
            jobs[i] = c.text.Format("normal.labor_filter", "{0} ({1})", args);
        }
        if (JournalChoice(ui, c.text.Text("past.filter", "Filter by trade") + "###skd-labor", jobs, selectedJob)) {
            std::scoped_lock lock(c.mutex);
            c.selectedLabor = selectedJob ? kLaborOptions[selectedJob - 1] : 0;
            c.selectedNormal = 0;
            c.recordPage[page] = 0;
            if (historic) c.detailTrades = false;
            QueueSettings(c);
            return;
        }
    }
    const auto count = std::to_string(rows.count);
    const std::string_view countArgs[]{count};
    if (page == 1)
        DailyLine(ui, StringView(c.text.Format("captures.title", "Special Kibos: {0}", countArgs)));
    else if (page == 2) {
        const auto heading = labor ? LaborName(c.text, labor) : c.text.Text("normal.heading", "Unmarked catches");
        const std::string_view args[]{heading, count};
        DailyLine(ui, StringView(c.text.Format("normal.heading.labor", "{0} · {1} Kibos", args)));
    }
    if (rows.entries.empty()) {
        if (page == 1) DailyLine(ui, StringView(c.text.Text("captures.empty", "No special Kibo details recorded.")));
        else if (page == 3) DailyLine(ui, StringView(c.text.Text("egg.empty", "No hatched Kibos recorded.")));
        else if (!rows.unfiltered) DailyLine(ui, StringView(c.text.Text("normal.empty", "No confirmed ordinary catches today.")));
        else DailyLine(ui, StringView(c.text.Text("normal.empty_labor", "No recorded Kibos use this trade.")));
        return;
    }
    if (cabbird::plugins::DrawPageControls(ui, c.text, rows.count, kPageSize, c.recordPage[page])) return;
    const bool modal = HAS_UI_FIELD(ui, open_popup) && HAS_UI_FIELD(ui, begin_popup_modal) &&
                       HAS_UI_FIELD(ui, close_current_popup) && HAS_UI_FIELD(ui, end_popup);
    const auto title = c.text.Text("detail.title", "Kibo details") + "###skd-kibo-details";
    const auto select = [&](std::uint64_t id) {
        selected = id;
        c.atlasChoice = 0;
        std::scoped_lock lock(c.mutex);
        (page == 1 ? c.selectedCapture : page == 2 ? c.selectedNormal : c.selectedEgg) = id;
    };
    for (const auto& entry : rows.entries) {
        std::string label;
        if (WeeklySpecies(entry.configId)) label = c.text.Text("weekly.label", "Weekly") + " · ";
        if (entry.special)
            label += CaptureSourceText(c.text, entry) + " · " + SpecialTypeText(c.text, entry.special) + " · ";
        else
            label += CaptureSourceText(c.text, entry) + " · ";
        const std::string level = std::to_string(entry.lv);
        const std::string_view rowArgs[]{entry.name, level, entry.caughtAt};
        label += c.text.Format("capture.row", "{0} · Lv.{1} · {2}", rowArgs);
        if (page == 2 && labor) {
            const auto job = LaborName(c.text, labor), score = std::to_string(LaborScore(entry, labor));
            const std::string_view args[]{job, score};
            label += " · " + c.text.Format("capture.labor_score", "{0} {1}", args);
        }
        label += TalentSuffix(c.text, entry);
        label += page == 1 ? "##skd-capture-" : page == 2 ? "##skd-normal-" : "##skd-egg-";
        if (DailyButton(ui, label + std::to_string(entry.guid), entry.guid == selected)) {
            select(selected == entry.guid ? 0 : entry.guid);
            if (modal && selected) ui->open_popup(ui->user, StringView(title));
        }
        if (!modal && entry.guid == selected) DrawDetails(ui, c, entry, rows.Source(entry.guid));
    }
    if (!modal || !selected) return;
    const auto it = std::ranges::find(rows.entries, selected, &CaptureEntry::guid);
    float width = 1280.0f, height = 720.0f;
    if (HAS_UI_FIELD(ui, overlay_viewport_size)) ui->overlay_viewport_size(ui->user, &width, &height);
    const auto w = (std::max)(1.0f, width - 48.0f), h = (std::max)(1.0f, height - 48.0f);
    if (HAS_UI_FIELD(ui, set_next_window_size_constraints))
        ui->set_next_window_size_constraints(ui->user, (std::min)(w, 280.0f), (std::min)(h, 260.0f), w, h);
    if (HAS_UI_FIELD(ui, set_next_window_size))
        ui->set_next_window_size(ui->user, (std::min)(w, 540.0f), (std::min)(h, 580.0f), 1u << 3u);
    int open = 1;
    if (ui->begin_popup_modal(ui->user, StringView(title), &open, 0)) {
        const bool scroll = HAS_UI_FIELD(ui, begin_child) && HAS_UI_FIELD(ui, end_child);
        if (!scroll || ui->begin_child(ui->user, StringView("##skd-detail-body"), 0, -64.0f, 0)) {
            if (it != rows.entries.end()) DrawDetails(ui, c, *it, rows.Source(it->guid));
        }
        if (scroll) ui->end_child(ui->user);
        if (it == rows.entries.end() || DailyButton(ui, c.text.Text("detail.back", "Back to list"), false)) {
            open = 0;
            ui->close_current_popup(ui->user);
        }
        ui->end_popup(ui->user);
    } else {
        open = 0;
    }
    if (!open) select(0);
}

void DrawHistoryDetail(const CabbirdUiServiceV1* ui, Context& c, const std::string& date) {
    if (!DailyButton(ui, c.text.Text("past.open", "View individual Kibos") + "##skd-detail-open", false)) return;
    std::scoped_lock lock(c.mutex);
    const auto day = c.history.days.find(date);
    if (c.waiting || day == c.history.days.end() || !day->second || !day->second->details) return;
    c.detailDate = date;
    c.detailError = false;
    c.detailRows.reset();
    c.detailTab = std::ranges::any_of(day->second->exact, [](auto count) { return count > 0; }) ? 1 :
        day->second->ordinary[1] ? 3 : 2;
    c.detailTrades = false;
    c.recordPage.fill(0);
    c.selectedCapture = c.selectedNormal = c.selectedEgg = 0;
    if (const auto it = c.closing.find(date); it != c.closing.end()) c.detailRows = it->second;
    else {
        std::scoped_lock persist(c.persistMutex);
        c.detailRequest.emplace(c.account, date);
        SchedulePersistLocked(c, 0u);
    }
}

void CloseHistoryDetail(Context& c) {
    c.detailDate.clear();
    c.detailRows.reset();
    c.recordPage.fill(0);
    c.selectedCapture = c.selectedNormal = c.selectedEgg = 0;
}

bool DrawPreviousDay(const CabbirdUiServiceV1* ui, Context& c) {
    std::shared_ptr<const DailyRecords> day;
    std::string date;
    bool failed{};
    {
        std::scoped_lock lock(c.mutex);
        if (c.detailDate.empty()) return false;
        if (c.waiting) {
            CloseHistoryDetail(c);
            return false;
        }
        day = c.detailRows;
        date = c.detailDate;
        failed = c.detailError;
    }
    const std::string_view args[]{date};
    if (DailyButton(ui, c.text.Format("past.back", "Back to {0}", args) + "##skd-detail-close", false)) {
        std::scoped_lock lock(c.mutex);
        CloseHistoryDetail(c);
        return true;
    }
    if (!day) {
        DailyLine(ui, StringView(failed ?
            c.text.Text("past.error", "This day's details could not be read. Return to the summary to retry.") :
            c.text.Text("past.loading", "Loading individual Kibos…")));
        return true;
    }
    auto& page = c.detailTab;
    JournalRow tabs(ui);
    const auto tab = [&](int id, const std::string& label) {
        tabs.Next(label, id == 1);
        if (DailyButton(ui, label + "##skd-past-" + std::to_string(id), page == id)) page = id;
    };
    tab(1, c.text.Text("page.captures", "Special Kibos"));
    tab(2, c.text.Text("page.normal", "Unmarked catches"));
    tab(3, c.text.Text("page.eggs", "Hatches"));
    std::uint64_t selected{};
    int labor{};
    {
        std::scoped_lock lock(c.mutex);
        selected = page == 1 ? c.selectedCapture : page == 2 ? c.selectedNormal : c.selectedEgg;
        labor = c.selectedLabor;
    }
    const auto rows = CaptureRows(*day, page, labor, c.recordPage[page]);
    if (page == 3) {
        DrawHatchTotal(ui, c, rows.count - day->eggCaptures.size(), day->eggCaptures.size());
        if (rows.count && DrawHatchTalents(ui,c,day.get())) return true;
    }
    DrawCaptures(ui, c, page, rows, selected, labor, true);
    return true;
}

#include "history_ui.hpp"
#include "map_page.hpp"
#include "journal_tools.hpp"
#include "push_ui.hpp"

// These are views of the same journal, not independent tools. Keep only
// the four destinations at the top and expose Kibo filters in their own view.
void DrawJournalNavigation(const CabbirdUiServiceV1* ui, Context& c) {
    auto& page = c.skdPage;
    const auto inKibo = [](int p) { return p != 4 && p != 10 && p != 11 && p != 13; };
    const auto previous = page;
    JournalRow row(ui);
    float em{}, unused{};
    if (HAS_UI_FIELD(ui, overlay_measure_text))
        ui->overlay_measure_text(ui->user, StringView("Ag"), 0, &unused, &em);
    const bool compact = em && row.width && row.width < 31 * em;
    const bool grid = HAS_UI_FIELD(ui, begin_table) && HAS_UI_FIELD(ui, end_table) &&
        HAS_UI_FIELD(ui, table_next_column) && HAS_UI_FIELD(ui, button_selected);
    if (inKibo(page)) c.kiboPage = page;
    if (page >= 1 && page <= 3) c.recordTab = page;
    if (page >= 5 && page <= 8) c.analysisTab = page;
    const bool single = HAS_UI_FIELD(ui, combo) && em > 0 && row.width > 0 &&
        (row.width < 23 * em || row.height < 14 * em + 44);
    if (single) {
        // At the minimum window size with enlarged type, even four short
        // labels would wrap. One picker keeps all destinations reachable.
        const auto prefix = c.text.Text("nav.kibo", "Kibos") + " · ";
        const std::array options{prefix + c.text.Text("nav.overview", "Today at a glance"),
            prefix + c.text.Text("nav.map", "Map scan"),
            prefix + c.text.Text("nav.records", "Kibo records"), prefix + c.text.Text("nav.analysis", "Statistics"),
            prefix + c.text.Text("page.history", "History"), c.text.Text("page.draw", "Draws"),
            c.text.Text("history.memory", "Memory openings"), c.text.Text("nav.full_community", "Community"),
            c.text.Text("nav.push", "Push")};
        const std::array targets{0, 12, c.recordTab, c.analysisTab, 9, 10, 11, 4, 13};
        auto index = static_cast<std::size_t>(std::ranges::find(targets, page) - targets.begin());
        if (JournalChoice(ui, "##skd-destination", options, index)) page = targets[index];
    } else {
        const bool table = grid && ui->begin_table(ui->user, StringView("##journal-main"), 5, 0,
            em && row.width > 54 * em ? 50 * em : 0, 0);
        struct EndNav {
            const CabbirdUiServiceV1* ui;
            ~EndNav() { if (ui) ui->end_table(ui->user); }
        } end{table ? ui : nullptr};
        const auto main = [&](int target, const std::string& label, const char* id) {
            const auto title = label + "##skd-page-" + id;
            if (table) {
                ui->table_next_column(ui->user);
                if (ui->button_selected(ui->user, StringView(title), -1, 0, previous == target, 1)) page = target;
            } else {
                row.Next(label, target == c.kiboPage);
                if (DailyButton(ui, title, previous == target)) page = target;
            }
        };
        main(c.kiboPage, c.text.Text("nav.kibo", "Kibos"), "kibo");
        main(10, c.text.Text("page.draw", "Draws"), "draw");
        main(11, compact ? c.text.Text("nav.memory", "Openings") :
                           c.text.Text("history.memory", "Memory openings"), "memory");
        main(4, compact ? c.text.Text("nav.community", "Share") :
                          c.text.Text("nav.full_community", "Community"), "community");
        main(13, c.text.Text("nav.push", "Push"), "push");
    }
    if (!single && inKibo(page)) {
        const auto tab = [&](int target, const std::string& label, const char* suffix, bool first = false) {
            row.Next(label, first);
            if (DailyButton(ui, label + "##skd-page-" + suffix, page == target)) page = target;
        };
        tab(0, compact ? c.text.Text("nav.today", "Today") :
                         c.text.Text("nav.overview", "Today at a glance"), "summary", true);
        tab(12, compact ? c.text.Text("nav.scan", "Scan") : c.text.Text("nav.map", "Map scan"), "scan");
        tab(c.recordTab, compact ? c.text.Text("nav.details", "Records") :
                                   c.text.Text("nav.records", "Kibo records"), "records");
        tab(c.analysisTab, compact ? c.text.Text("nav.stats", "Stats") :
                                     c.text.Text("nav.analysis", "Statistics"), "analysis");
        tab(9, compact ? c.text.Text("nav.history", "History") :
                         c.text.Text("page.history", "History"), "history");
    }
    if (previous == 9 && page != 9) {
        std::scoped_lock lock(c.mutex);
        if (!c.detailDate.empty()) CloseHistoryDetail(c);
    }
    ui->separator(ui->user);
}

void CABBIRD_CALL Draw(void* raw, const CabbirdUiServiceV1* ui) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        struct CaptureGuard {
            Context& c;
            bool editing{};
            ~CaptureGuard() { if (!editing) c.markers.CancelCapture(); }
        } hotkeys{c};
        if (!ui || !HAS_UI_FIELD(ui, text) || !HAS_UI_FIELD(ui, separator) ||
            !HAS_UI_FIELD(ui, button) || c.window.id == 0u) return;
        ReceivePanel(c);
        CabbirdWindowStateV1 state{sizeof(state)};
        if (!Succeeded(c.windows->state(c.windows->user, c.window, &state)) || state.open == 0)
            return DrawAdvisory(ui,c);
        std::int32_t visible{};
        if (!Succeeded(c.windows->begin(c.windows->user, c.window, 0u, &visible)))
            return DrawAdvisory(ui,c);
        struct EndWin {
            const CabbirdWindowServiceV1* windows;
            CabbirdGenerationHandleV1 handle;
            ~EndWin() { static_cast<void>(windows->end(windows->user, handle)); }
        } endWin{c.windows, c.window};
        DrawAdvisory(ui,c,visible && c.skdPage==4 && !c.queryOpen && c.earlyPrompt.empty());
        // begin_window may return success with a collapsed/hidden window. Its
        // matching end_window must still run or Cabbird marks the UI stack unbalanced.
        if (visible == 0) return;
        {
            std::scoped_lock lock(c.mutex);
            if (!c.waiting && c.displayedAccount!=c.account) {
                if (!c.displayedAccount.empty()) {
                    c.recordPage={};
                    c.sightingsPage=c.fieldPage=c.factorPage=c.aptitudePage=c.summaryPage=0;
                    c.selectedCapture=c.selectedNormal=c.selectedEgg=0;
                    c.hatchPage=c.hatchMaskPage=c.hatchSpeciesPage=c.wishPage=0;
                    c.hatchSpecies=c.focusedSpecies=0;
                    c.earlyPrompt.clear();
                    c.mapPage={};
                    c.notices.showActivity=c.notices.showSettings=false;
                    c.notices.activityPage=c.notices.eventPage=c.talentPage=0;
                    c.talentOpen=false;
                    c.notices.lastPage=-1;
                    c.historyView={};
                    c.memoryView={};
                }
                c.displayedAccount=c.account;
            }
        }
        auto& page = c.skdPage;
        if constexpr (skd_share::Configured) {
            if (DrawEarlyConfirm(ui, c)) return;
            if (page == 4 && c.queryOpen && DrawSummary(ui, c)) return;
        }
        if (page == 9 && c.historyView.remove.open) return DrawHistory(ui, c);
        DrawJournalNavigation(ui, c);
        DrawNoticeDisclosure(ui,c,page);
        const bool pinned = page == 12 && PinMapActions(ui, c);

        // The content scrolls independently. Keep navigation reachable after
        // paging through long records, without carrying a scroll offset to another page.
        struct EndContent {
            const CabbirdUiServiceV1* ui{};
            ~EndContent() { if (ui) ui->end_child(ui->user); }
        } content;
        if (HAS_UI_FIELD(ui, begin_child) && HAS_UI_FIELD(ui, end_child)) {
            content.ui = ui;
            const auto id = page == 12 && c.mapPage.settings ? "##journal-map-settings" :
                "##journal-content-" + std::to_string(page);
            std::string panel=id;
            if(page==4){
                std::scoped_lock lock(c.mutex);
                if(c.ranks.open){
                    if(c.ranks.preview)panel+="-export";
                    else if(c.ranks.state==RankMessage::PendingBrowser)panel+="-permission";
                    else if(c.ranks.devices)panel+="-devices";
                    else if(c.ranks.builds.open)panel+="-build";
                    else panel+="-rank";
                }
            }
            if (!ui->begin_child(ui->user, StringView(panel), 0, 0, 0)) return;
        }
        if (page == 13) {
            DrawPushPage(ui, c);
            return;
        }
        if (page == 12) {
            DrawMapPage(ui, c, pinned);
            hotkeys.editing = c.mapPage.settings;
            return;
        }
        if (page >= 1 && page <= 3) {
            const std::array options{c.text.Text("page.captures", "Special Kibos"),
                c.text.Text("page.normal", "Unmarked catches"), c.text.Text("page.eggs", "Hatches")};
            auto selected = static_cast<std::size_t>(page - 1);
            if (JournalChoice(ui, "##skd-record-type", options, selected))
                page = 1 + static_cast<int>(selected);
        } else if (page >= 5 && page <= 8) {
            const std::array options{c.text.Text("page.field", "Respawns"), c.text.Text("page.study", "Egg results"),
                c.text.Text("page.aptitudes", "Aptitudes"), c.text.Text("page.rainbow", "Rainbow factors")};
            auto selected = static_cast<std::size_t>(8 - page);
            if (JournalChoice(ui, "##skd-analysis-type", options, selected))
                page = 8 - static_cast<int>(selected);
        }
        if (page == 9 || page == 11) {
            std::size_t pending{};
            {
                std::scoped_lock lock(c.mutex);
                if (!c.waiting) pending = c.history.remaining;
            }
            if (pending) {
                const auto count = std::to_string(pending);
                const std::string_view args[]{count};
                DailyLine(ui, StringView(c.text.Format("past.reading", "Reading history · {0} days left", args)));
            } else if (page == 11) HistoryPanel{ui, c, c.memoryView, true}.Draw();
            else if (!DrawPreviousDay(ui, c)) DrawHistory(ui, c);
            return;
        }
        if (page == 0) {
            bool closed{}, sent{}, localOnly{};
            {
                std::scoped_lock lock(c.mutex);
                localOnly = !c.waiting && c.LocalOnly(c.ledger.date);
                if (const auto* early = c.community.Early(c.ledger.date); early && !c.waiting) {
                    closed = true;
                    sent = early->sent;
                }
            }
            if (localOnly) DrawMissingJournal(ui, c);
            if (closed) DailyLine(ui, StringView(sent ?
                c.text.Text("early.done", "Kibo snapshot received · counting continues") :
                c.text.Text("early.frozen", "Counting continues · see Community for the last upload")));
        }
        if (page == 10) {
            std::string account;
            {
                std::scoped_lock lock(c.mutex);
                if (!c.waiting) account = c.account;
            }
            return skd_draw::Draw(c.draws.get(), ui, account);
        }
        if (page == 4) return DrawCommunity(ui, c);
        if (page == 5) return DrawRainbow(ui, c);
        if (page == 6) return DrawAptitudes(ui, c);
        if (page == 7) return DrawHatchStudy(ui, c);
        if (page == 8) {
            EncounterStats stats;
            {
                std::scoped_lock lock(c.mutex);
                if (!c.waiting) stats.Read(c);
            }
            return DrawField(ui, c, stats);
        }

        const auto drawClock = [&] {
            GameClock server;
            {
                std::scoped_lock lock(c.mutex);
                server = c.clock;
            }
            const auto now = server.Wall();
            char clock[32]{}, resetIn[32]{};
            std::snprintf(clock, sizeof(clock), "%04u-%02u-%02u %02u:%02u:%02u",
                now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
            const auto celebration = CalendarDayText(c.text, now);
            std::string local = clock;
            if (!celebration.empty()) local += " · " + celebration;
            const std::string_view clockArgs[]{local};
            auto line = server.Synced() ? c.text.Format("status.server", "Server time {0}", clockArgs) :
                                          c.text.Format("status.now", "Local time {0}", clockArgs);
            const int untilReset = ((now.wHour < 4 ? 4 : 28) - now.wHour) * 3600 - now.wMinute * 60 - now.wSecond;
            if (untilReset > 0) {
                std::snprintf(resetIn, sizeof(resetIn), "%02d:%02d:%02d",
                    untilReset / 3600, (untilReset / 60) % 60, untilReset % 60);
                const std::string_view resetArgs[]{resetIn};
                line += " · " + c.text.Format("status.reset_in", "04:00 reset in {0}", resetArgs);
            }
            DailyLine(ui, StringView(line));
        };

        Ledger snapshot;
        CapturePage rows;
        std::array<std::uint64_t, 5> wildExact{}, eggExact{}, quotaExact{};
        std::uint64_t wildSource{}, eggSource{}, unknownSource{}, otherSource{}, confirmedHatched{};
        std::uint64_t bossCaptured{};
        std::uint64_t baselineCount{}, selected{};
        EncounterStats encounters;
        std::int32_t labor{};
        std::size_t ordinaryHatches{};
        {
            std::unique_lock lock(c.mutex);
            if (c.waiting) {
                lock.unlock();
                DailyLine(ui, StringView(c.text.Text("status.login", "Log in and let the inventory load to see your daily journal.")));
                return;
            }
            const auto& day = static_cast<const DailyRecords&>(c);
            const auto& ledger = day.ledger;
            snapshot.date = ledger.date;
            snapshot.total = ledger.total;
            ordinaryHatches = day.eggCaptures.size();
            if (!page) {
                encounters.Read(c);
                snapshot.baseline = InventoryKnown(day);
                snapshot.exact = ledger.exact;
                snapshot.normalKills = ledger.normalKills;
                snapshot.eliteKills = ledger.eliteKills;
                snapshot.bossKills = ledger.bossKills;
                baselineCount = day.baselineCount;
                unknownSource =
                    ledger.total > ledger.captures.size() ? ledger.total - ledger.captures.size() : 0u;
                for (const auto& entry : ledger.captures) {
                    const auto source = CaptureSource(entry);
                    if (source == AcquisitionSource::Other) {
                        ++otherSource;
                    } else if (source == AcquisitionSource::Unknown) {
                        ++unknownSource;
                    } else if (Hatch(source)) {
                        ++eggSource;
                        if (source == AcquisitionSource::ConfirmedHatch) ++confirmedHatched;
                        if (entry.special >= 1u && entry.special <= 5u) ++eggExact[entry.special - 1u];
                    } else {
                        ++wildSource;
                        if (entry.special >= 1u && entry.special <= 5u) {
                            ++wildExact[entry.special - 1u];
                            if (source == AcquisitionSource::ConfirmedCapture) {
                                if (entry.bossCaptured) ++bossCaptured;
                                else ++quotaExact[entry.special - 1u];
                            }
                        }
                    }
                }
            } else {
                if (page == 2 && !day.normalDate.empty()) snapshot.date = day.normalDate;
                if (page == 3 && !day.eggDate.empty()) snapshot.date = day.eggDate;
                selected = page == 1 ? c.selectedCapture : page == 2 ? c.selectedNormal : c.selectedEgg;
                labor = c.selectedLabor;
                rows = CaptureRows(day, page, labor, c.recordPage[page]);
            }
        }
        if (page) {
            if (page == 1 && snapshot.total > rows.count) {
                const auto count = std::to_string(snapshot.total - rows.count);
                const std::string_view args[]{count};
                DailyLine(ui, StringView(c.text.Format("captures.partial_note",
                    "{0} earlier special Kibos only have counts.", args)));
            }
            if (page == 3) {
                DrawHatchTotal(ui, c, rows.count - ordinaryHatches, ordinaryHatches);
                if (rows.count && DrawHatchTalents(ui,c,nullptr)) return;
            }
            DrawCaptures(ui, c, page, rows, selected, labor);
        } else {
            const std::string date = snapshot.date;
            const std::string_view dateArgs[]{date};
            const auto total = std::to_string(snapshot.total);
            const std::string_view totalArgs[]{total};
            DailyLine(ui, StringView(c.text.Format("status.date", "Journal for {0}", dateArgs) + "  ·  " +
                c.text.Format("status.total", "Special Kibos acquired: {0}", totalArgs)));
            std::uint64_t quotaUsed{};
            std::array<std::uint64_t, 5> quotaLeft{};
            for (std::size_t i{}; i < quotaExact.size(); ++i) {
                const auto held = (std::min)(quotaExact[i], std::uint64_t{3});
                quotaUsed += held;
                quotaLeft[i] = 3 - held;
            }
            const std::string quotaUsedText = std::to_string(quotaUsed),
                quotaLeftText = std::to_string(15 - quotaUsed);
            const std::string_view quotaTotalArgs[]{quotaUsedText, quotaLeftText};
            DailyLine(ui, StringView(c.text.Format("status.quota",
                "Daily target: {0}/15 · {1} left (3 per type, confirmed captures only)", quotaTotalArgs)));
            const std::string quotaFoundFlash = std::to_string(quotaExact[1]),
                quotaFoundStar = std::to_string(quotaExact[3]),
                quotaFoundColor = std::to_string(quotaExact[0]),
                quotaFoundFlashStar = std::to_string(quotaExact[4]),
                quotaFoundFlashColor = std::to_string(quotaExact[2]);
            const std::string_view quotaFoundArgs[]{quotaFoundFlash, quotaFoundStar, quotaFoundColor,
                quotaFoundFlashStar, quotaFoundFlashColor};
            DailyLine(ui, StringView(c.text.Format("status.quota_found",
                "Found: Flash {0} · Star {1} · Color {2} · Star Flash {3} · Color Flash {4}", quotaFoundArgs)));
            const std::string quotaFlash = std::to_string(quotaLeft[1]),
                quotaStar = std::to_string(quotaLeft[3]),
                quotaColor = std::to_string(quotaLeft[0]),
                quotaFlashStar = std::to_string(quotaLeft[4]),
                quotaFlashColor = std::to_string(quotaLeft[2]);
            const std::string_view quotaLeftArgs[]{quotaFlash, quotaStar, quotaColor, quotaFlashStar,
                quotaFlashColor};
            DailyLine(ui, StringView(c.text.Format("status.quota_left",
                "Left: Flash {0} · Star {1} · Color {2} · Star Flash {3} · Color Flash {4}", quotaLeftArgs)));
            const std::string eggFlash = std::to_string(eggExact[1]),
                eggStar = std::to_string(eggExact[3]),
                eggColor = std::to_string(eggExact[0]),
                eggFlashStar = std::to_string(eggExact[4]),
                eggFlashColor = std::to_string(eggExact[2]);
            const std::string_view quotaEggArgs[]{eggFlash, eggStar, eggColor, eggFlashStar,
                eggFlashColor};
            DailyLine(ui, StringView(c.text.Format("status.quota_egg",
                "Hatched: Flash {0} · Star {1} · Color {2} · Star Flash {3} · Color Flash {4}", quotaEggArgs)));
            const std::string quotaBoss = std::to_string(bossCaptured);
            const std::string_view quotaBossArgs[]{quotaBoss};
            DailyLine(ui, StringView(c.text.Format("status.quota_boss",
                "Boss specials counted separately: {0}", quotaBossArgs)));
            DailyLine(ui, StringView(EncounterText(c, encounters.all, c.text.Text("field.special", "Overworld · special"))));
            DrawRoundCounts(ui, c, encounters.all);
            DrawExcludedDeaths(ui, c, encounters.excluded);
            DrawHatchTotal(ui, c, static_cast<std::size_t>(eggSource), ordinaryHatches);
            const std::array<std::string,4> modes{
                c.text.Text("summary.all","By species"), c.text.Text("summary.discovery","Highlights"),
                c.text.Text("summary.wish_title","Wishlist"), c.text.Text("export.tools","Export and backup")};
            JournalRow choices(ui);
            for (std::size_t i=0; i<modes.size(); ++i) {
                choices.Next(modes[i], i==0);
                if (DailyButton(ui, modes[i]+"##journal-tool-"+std::to_string(i),c.summaryMode==i)) c.summaryMode=i;
            }
            if (c.summaryMode==1) return DrawHighlights(ui,c,encounters);
            if (c.summaryMode==2) return DrawWishes(ui,c,encounters);
            if (c.summaryMode==3) return DrawExports(ui,c);
            if (!snapshot.baseline)
                DailyLine(ui, StringView(c.text.Text("status.empty_store",
                    "Sightings saved locally. Sharing starts after the inventory is verified.")));
            if (!snapshot.total && encounters.species.empty() && snapshot.baseline)
                DailyLine(ui, StringView(c.text.Text("status.none", "No special Kibos recorded.")));
            const auto sources = c.showSources ? c.text.Text("nav.less", "Hide breakdown") :
                                                 c.text.Text("nav.sources", "Sources and types");
            if (DailyButton(ui, sources + "###skd-sources", c.showSources)) c.showSources = !c.showSources;
            if (c.showSources) {
                const auto sourceBreakdown = [&](const std::array<std::uint64_t, 5>& counts) {
                    const std::string sourceFlash = std::to_string(counts[1]),
                        sourceStar = std::to_string(counts[3]), sourceColor = std::to_string(counts[0]),
                        sourceFlashStar = std::to_string(counts[4]), sourceFlashColor = std::to_string(counts[2]);
                    const std::string_view args[]{sourceFlash, sourceStar, sourceColor, sourceFlashStar, sourceFlashColor};
                    return c.text.Format("status.breakdown",
                        "Color {2} / Flash {0} / Color Flash {4} / Star {1} / Star Flash {3}", args);
                };
                DailyLine(ui, StringView(sourceBreakdown(snapshot.exact)));
                const std::string wildText = std::to_string(wildSource), eggText = std::to_string(eggSource);
                const auto knownHatched = SourceShare(c, confirmedHatched, eggSource);
                const auto likelyHatched = SourceShare(c, eggSource - confirmedHatched, eggSource);
                const std::string_view wildArgs[]{wildText}, eggArgs[]{eggText, knownHatched, likelyHatched};
                DailyLine(ui, StringView(c.text.Format("status.captured_specials",
                    "Confirmed special catches {0}", wildArgs)));
                DailyLine(ui, StringView(sourceBreakdown(wildExact)));
                DailyLine(ui, StringView(c.text.Format("status.hatched_specials",
                    "Special hatches {0} · {1} confirmed · {2} likely", eggArgs)));
                DailyLine(ui, StringView(sourceBreakdown(eggExact)));
                if (otherSource) {
                    const auto count = std::to_string(otherSource);
                    const std::string_view args[]{count};
                    DailyLine(ui, StringView(c.text.Format("status.other_specials", "Other known sources: {0}", args)));
                }
                if (unknownSource != 0u) {
                    const std::string unknownText = std::to_string(unknownSource);
                    const std::string_view unknownArgs[]{unknownText};
                    DailyLine(ui, StringView(c.text.Format("status.unknown_specials",
                        "Source unknown: {0}", unknownArgs)));
                }
                if (DailyButton(ui, c.text.Text("field.legacy", "All recorded deaths · includes unverified areas") +
                                          "##skd-all-deaths", c.oldKills)) c.oldKills = !c.oldKills;
                if (c.oldKills) {
                    const std::string normalKills = std::to_string(snapshot.normalKills),
                        eliteKills = std::to_string(snapshot.eliteKills),
                        bossKills = std::to_string(snapshot.bossKills);
                    const std::string_view normalArgs[]{normalKills};
                    DailyLine(ui, StringView(c.text.Format("status.normal_kills",
                        "Normal Kibos defeated: {0}", normalArgs)));
                    const std::string_view eliteArgs[]{eliteKills};
                    DailyLine(ui, StringView(c.text.Format("status.elite_kills",
                        "Elite Kibos defeated: {0}", eliteArgs)));
                    const std::string_view bossArgs[]{bossKills};
                    DailyLine(ui, StringView(c.text.Format("status.boss_kills",
                        "Boss Kibos defeated: {0}", bossArgs)));
                }
                if (snapshot.baseline) {
                    const std::string baseline = std::to_string(baselineCount);
                    const std::string_view baselineArgs[]{baseline};
                    DailyLine(ui, StringView(c.text.Format("status.baseline",
                        "Baseline: {0} existing special Kibos are not counted today.", baselineArgs)));
                }
            }
            ui->separator(ui->user);
            DrawEncounterRows(ui, c, encounters);
            drawClock();
        }
    } catch (...) {}
}

} // namespace

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1* descriptor) {
    if (!descriptor || descriptor->struct_size < sizeof(*descriptor) ||
        descriptor->api_major != CABBIRD_PLUGIN_API_V1_MAJOR)
        return MakeStatus(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *descriptor = {sizeof(*descriptor), CABBIRD_PLUGIN_API_V1_MAJOR, CABBIRD_PLUGIN_API_V1_MINOR,
        StringView(CABBIRD_DAILY_ID), StringView("Azur Daily"),
        StringView("z1364525045 / Stars426 / Sakuya / Cabbird / DayDreamerDD / CarolBicsi / \xE9\x93\xB6\xE8\x8A\xB1"), StringView("1.8.3"), Load, Start, Stop, Unload, Update, Draw};
    return Ok();
}
