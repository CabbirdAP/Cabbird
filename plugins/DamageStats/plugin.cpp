// SPDX-License-Identifier: AGPL-3.0-only
#include "encounter.hpp"
#include "report_image.hpp"
#include "report_icons.hpp"
#include "cabbird/plugin_support/chart_surface.hpp"
#include "live_reader.hpp"
#include "timeline_graph.hpp"
#include "cabbird/sdk/config_save_queue.hpp"
#include "cabbird/sdk/localization.hpp"
#include "cabbird/sdk/services/ui_resources.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace {
using cabbird::sdk::StringView;
using cabbird::sdk::Succeeded;
using cabbird::sdk::Ok;
using Json = nlohmann::json;
constexpr std::size_t kRowsPerPage = 100;
constexpr std::size_t kAllUnits = 6;

struct Document {
    damage_stats::ReportComposition composition;
    std::vector<std::uint8_t> overview, narrowOverview;
    std::string name;
    damage_stats::HistoryLabel meta;
    std::filesystem::path path;
    damage_stats::Encounter encounter;
    std::int64_t previewStart{};
};

struct PlayerFilter {
    std::map<std::string, std::string> names;
    std::optional<std::string> selected;
    bool Accept(const std::string& id) const { return !selected || id == *selected; }
};

struct LaneSelection {
    std::shared_ptr<const Document> document;
    std::vector<const damage_stats::Timeline*> events;
    std::vector<const damage_stats::BuffRange*> ranges;
    double from{}, to{};
};

struct LaneJob {
    std::shared_ptr<const LaneSelection> selection;
    std::size_t player{};
    int page{}, requestedPage{};
    damage_stats::TimelineArt art;
    std::atomic_bool ready{};
    bool uploaded{};
    std::array<CabbirdGenerationHandleV1, 6> tracks{};
    CabbirdGenerationHandleV1 bands{};

    const damage_stats::Formation& Formation() const {
        return selection->document->encounter.formations[player];
    }
};
using LaneList = std::vector<std::shared_ptr<LaneJob>>;

struct LiveBoard {
    bool compact{};
    damage_stats::ReportComposition composition;
    std::shared_ptr<const damage_stats::Fight> fight;
    damage_stats::Encounter encounter;
    std::vector<std::uint8_t> png;
    std::atomic_bool ready{};
    CabbirdGenerationHandleV1 texture{};
};

struct EventSelection {
    std::string source, id, label;
    std::optional<std::string> buff_target;
    const damage_stats::Detail* detail{};

    bool Matches(const damage_stats::Timeline& row) const {
        if (detail) {
            if (row.kind != "hit" || !row.amount.value_or(0) || row.source_id != detail->source_id ||
                row.target_id != detail->target_id) return false;
            if (detail->attributed ? row.player != detail->player : row.unowned_source != detail->player) return false;
            return detail->skill_id.empty() ? (row.skill_id.empty() || row.skill_id == "0") && row.label == detail->skill
                                            : row.skill_id == detail->skill_id;
        }
        if (source != row.source_id || id != row.skill_id) return false;
        const bool buff = row.kind == "buff" || row.kind == "buff_baseline";
        return buff_target ? buff && *buff_target == row.target_id : !buff;
    }
};

struct BuildTrack {
    std::vector<std::size_t> changes;
    std::size_t cursor{};
};

struct BuildWindow {
    double from{-1}, to{};
    std::vector<BuildTrack> players;
    std::size_t selected{};

    std::size_t Current() const {
        const auto& track = players[selected];
        return track.changes[track.cursor];
    }

    void Select(const std::vector<damage_stats::Build>& rows, double begin, double end) {
        from = begin;
        to = end;
        players.clear();
        selected = 0;
        // The last snapshot before the selection is the equipment in force
        // at its start, even if that player made no changes during the fight.
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const auto& row = rows[i];
            const auto time = row.seconds.value_or(0);
            if (end > 0 && time > end) continue;
            if (players.empty() || rows[players.back().changes.back()].player_id != row.player_id) {
                players.push_back({{i}});
            } else if (time < begin) {
                players.back().changes.front() = i;
            } else if (!row.same_as_previous) {
                players.back().changes.push_back(i);
            }
        }
        for (auto& player : players) player.cursor = player.changes.size() - 1;
    }
};

struct SheetWork {
    damage_stats::Sheet sheet;
    std::vector<std::uint8_t> png;
    std::atomic_bool ready{};
};

struct SheetView {
    std::atomic<std::shared_ptr<SheetWork>> pending;
    std::shared_ptr<SheetWork> work;
    CabbirdGenerationHandleV1 texture{};
    std::chrono::steady_clock::time_point started{};
    std::size_t page{}, overviewPage{};
    std::optional<std::size_t> jumpRow;
    bool raw{}, failed{}, overview{}, presented{};
};

// Each team has three heroes and up to three companions. Keep worker
// addresses stable and render the lineup without a single giant texture.
constexpr unsigned kPartyUnits=18, kCardsPerSheet=2;
struct Context {
    std::array<SheetView, 11> sheets;
    std::array<SheetView, kPartyUnits/kCardsPerSheet-1> moreUnits;
    bool snapshotHistory{};
    std::vector<const damage_stats::Timeline*> orderedLog;
    std::string activeTab;
    std::optional<EventSelection> event_selection;
    bool open_events{};
    PlayerFilter log_filter, action_filter, buff_filter;
    damage_stats::EventScope scope;
    std::string focus_target;
    bool event_dirty{true};
    std::vector<damage_stats::Action> ranged_actions;
    std::vector<const damage_stats::Timeline*> events;
    std::size_t event_page{}, settlement{}, units_page{};
    std::array<char, 256> event_query{};
    explicit Context(const CabbirdHostApiV1* host) : text(host) {}
    cabbird::sdk::Localizer text;
    const CabbirdUnityEntitiesServiceV1* entities{};
    const CabbirdIl2CppServiceV1* il2cpp{};
    damage_stats::LiveReader live;
    std::mutex recordingsMutex;
    std::vector<damage_stats::Recording> recordings;
    std::string recordFolder;
    std::string recorder;
    bool newRecorder{};
    std::atomic<std::int64_t> forgottenStart{};
    bool writing{};
    std::atomic_bool refreshHistory{}, saveFailed{}, pauseMeter{};
    std::chrono::steady_clock::time_point nextCleanup{}, nextSampleAttempt{};
    std::atomic_bool enabled{true}, clear{}, unavailable{};
    std::atomic<std::shared_ptr<const damage_stats::Fights>> ranking;
    const CabbirdInputServiceV1* input{};
    bool mouseDown{}, openReport{}, openLive{}, reportRequested{};
    std::optional<std::int64_t> requestedFight;
    std::atomic<std::int64_t> previewRequest{};
    std::atomic<std::shared_ptr<const damage_stats::Recording>> previewReady;
    std::shared_ptr<const damage_stats::Recording> pendingPreview;
    bool reportWasOpen{};
    std::map<std::int64_t, std::string> savedReports;
    std::int64_t savedStart{};
    std::string savedPath;
    int overlay{1}, livePlayer{};
    unsigned fightNumber{};
    float x{3}, y{45}, zoom{1};
    Json names;
    cabbird::sdk::ConfigSaveQueue save;
    const CabbirdCoreServiceV1* core{};
    const CabbirdUiServiceV1* ui{};
    const CabbirdWindowServiceV1* windows{};
    const CabbirdSchedulerServiceV1* scheduler{};
    const CabbirdTextureServiceV1* textures{};
    damage_stats::ReportIcons icons;
    CabbirdGenerationHandleV1 window{};
    std::atomic_bool stopping{false};
    std::mutex mutex;
    std::string pending_path;
    std::filesystem::path export_path;
    std::shared_ptr<const Document> pngReport;
    std::vector<damage_stats::Sheet> pngSections;
    damage_stats::ReportLabels labels;
    CabbirdGenerationHandleV1 overviewTexture{};
    bool overviewRequested{}, overviewCompact{};
    bool showOverview{};
    std::array<std::size_t, 6> overviewPages{};
    std::string selectedSection;
    std::chrono::steady_clock::time_point overviewStart{}, liveStart{}, nextBoard{};
    std::optional<std::string> historySkill, liveSkill;
    std::shared_ptr<LiveBoard> liveBoard, nextLive;
    std::atomic<std::shared_ptr<LiveBoard>> boardJob;
    std::string pngSaved;
    std::vector<std::filesystem::path> expired;
    std::atomic_bool hasExpired{};
    std::shared_ptr<const Document> imported;
    std::vector<std::shared_ptr<const Document>> history;
    bool importing{};
    bool exporting{};
    damage_stats::Error error{};
    damage_stats::Error export_error{};
    bool exported{};
    std::array<char, 4096> path{};
    std::array<char, 4096> destination{};
    std::array<char, 4096> history_folder{};
    std::string scan_folder;
    std::filesystem::path pendingRemoval, removeOnScan;
    std::atomic_bool removalFailed{};
    std::optional<damage_stats::HistoryResult> scanned_history;
    bool scanning_history{};
    std::optional<damage_stats::HistoryResult> disk_history;
    int show_history{};
    std::size_t history_page{};
    std::array<char, 192> historyQuery{};
    std::vector<std::size_t> matches;
    bool refreshMatches{}, fileTools{}, paired{true};
    BuildWindow buildWindow;
    std::optional<std::pair<std::size_t, std::uint32_t>> selectedGear;
    std::size_t selected{}, comparison{}, players_page{}, details_page{}, timeline_page{}, official_page{}, compare_page{};
    std::size_t buffs_page{}, actions_page{};
    std::vector<damage_stats::Buff> selected_buffs;
    double buff_from{}, buff_to{};
    std::array<char, 256> actions_query{};
    const damage_stats::Encounter* actions_cache{};
    std::vector<const damage_stats::Action*> filtered_actions;
    std::size_t formation{}, unit{}, timeline_ranges_page{};
    double timeline_from{}, timeline_to{};
    std::array<char, 256> timeline_query{};
    const damage_stats::Encounter* timeline_cache{};
    std::vector<const damage_stats::Timeline*> timeline_events;
    std::vector<const damage_stats::BuffRange*> timeline_ranges;
    CabbirdGenerationHandleV1 timeline_graph{};
    LaneList lanes, overviewLanes;
    std::atomic<std::shared_ptr<LaneJob>> queuedLanes;
    std::atomic_bool painting{};
    const damage_stats::Timeline* marked_event{};
    const damage_stats::Timeline* jumpEvent{};
    const damage_stats::Timeline* seekEvent{};
    std::optional<double> dragStart;
    bool chartDown{};
    float timeline_seek{};
    bool seekFromOverview{};
    std::optional<std::size_t> player;
    std::vector<const damage_stats::Detail*> filtered_details;
    bool select_details{};
    int compare{1};
    damage_stats::TimeAnchor compare_anchor{};
    std::array<CabbirdGenerationHandleV1, 2> compare_graphs{};
    const damage_stats::Encounter* compare_current{};
    const damage_stats::Encounter* compare_other{};
    double compare_start{}, compare_end{};
    std::array<double, 2> compare_offsets{};
    damage_stats::ComparisonData compare_results;
};

CabbirdStatusV1 Status(std::uint32_t code) { return {code, 0, {}}; }

template<typename T>
const T* Query(const CabbirdHostApiV1* host, std::string_view id) {
    const auto value = cabbird::sdk::Host(host).Query<T>(id);
    if constexpr (std::is_same_v<T, CabbirdUiServiceV1>)
        return value && value->struct_size >= offsetof(CabbirdUiServiceV1, item_hover_fraction) ? value.get() : nullptr;
    else return value && value->struct_size >= sizeof(T) ? value.get() : nullptr;
}

std::string T(Context& c, std::string_view key, std::string_view english) {
    return c.text.Text(key, english);
}

void Text(Context& c, std::string_view value) { c.ui->text(c.ui->user, StringView(value)); }

std::string Number(double value) {
    char bytes[64]{};
    std::snprintf(bytes, sizeof(bytes), "%.2f", value);
    return bytes;
}

std::string Time(const std::optional<double>& value) {
    return value ? Number(*value) : std::string("-");
}

std::string Dps(const damage_stats::Total& row, const damage_stats::Encounter& encounter) {
    return encounter.seconds && *encounter.seconds > 0 ? Number(static_cast<double>(row.damage) / *encounter.seconds) : std::string("-");
}

bool Button(Context& c, std::string_view key, std::string_view english, bool enabled = true) {
    return c.ui->button_enabled(c.ui->user, StringView(T(c, key, english)), 0, 0, enabled) != 0;
}

void Cell(Context& c, std::string_view value) {
    c.ui->table_next_column(c.ui->user);
    Text(c, value);
}

void Header(Context& c, std::initializer_list<std::pair<std::string_view, std::string_view>> columns) {
    c.ui->table_next_row(c.ui->user);
    for (const auto& [key, english] : columns) Cell(c, T(c, key, english));
}

bool Table(Context& c, std::string_view id, int columns) {
    return c.ui->begin_table(c.ui->user, StringView(id), columns, 0, 0, 0) != 0;
}

void Log(Context& c, std::string_view value) noexcept {
    try {
        if (c.core && c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_ERROR, StringView(value));
    } catch (...) {}
}

void ReleaseLaneTextures(Context& c, LaneJob& job) {
    if (job.bands.id) c.textures->release(c.textures->user, std::exchange(job.bands, {}));
    for (auto& lane : job.tracks)
        if (lane.id) c.textures->release(c.textures->user, std::exchange(lane, {}));
}

void ReleaseLanes(Context& c, LaneList& lanes) {
    for (auto& job : lanes) ReleaseLaneTextures(c, *job);
    lanes.clear();
}

void ReleaseTimelineGraph(Context& c) {
    c.queuedLanes.store({});
    ReleaseLanes(c, c.lanes);
    if (c.timeline_graph.id) c.textures->release(c.textures->user, std::exchange(c.timeline_graph, {}));
}

void ReleaseComparison(Context& c) {
    for (auto& graph : c.compare_graphs)
        if (graph.id) c.textures->release(c.textures->user, std::exchange(graph, {}));
    c.compare_current = c.compare_other = nullptr;
}

void DiscardSheet(Context& c, SheetView& view) {
    view.pending.store({});
    view.work.reset();
    if (view.texture.id) c.textures->release(c.textures->user, std::exchange(view.texture, {}));
    view.started = {};
    view.failed = false;
    view.presented = false;
}

void ResetSelection(Context& c) {
    c.snapshotHistory = false;
    for (auto& view : c.moreUnits) DiscardSheet(c,view);
    for (auto& view : c.sheets) {
        DiscardSheet(c, view);
        view.page = view.overviewPage = 0;
        view.jumpRow.reset();
        view.raw = false;
    }
    if (c.overviewTexture.id)
        c.textures->release(c.textures->user, std::exchange(c.overviewTexture, {}));
    c.overviewRequested = false;
    c.overviewStart = {};
    c.historySkill.reset();
    c.showOverview = true;
    c.overviewPages = {};
    c.orderedLog.clear();
    c.selectedSection.clear();
    c.log_filter = {};
    c.action_filter = {};
    c.scope = {};
    c.focus_target.clear();
    c.ranged_actions.clear();
    c.event_dirty = true;
    c.buff_filter = {};
    c.events.clear();
    c.event_page = 0;
    c.event_query.fill(0);
    c.player.reset();
    c.select_details = false;
    c.settlement = c.units_page = 0;
    c.filtered_details.clear();
    c.players_page = c.details_page = c.timeline_page = c.official_page = c.compare_page = 0;
    c.buildWindow = {};
    c.selectedGear.reset();
    c.buffs_page = 0;
    c.selected_buffs.clear();
    c.buff_from = c.buff_to = 0;
    c.actions_page = 0;
    c.actions_query.fill(0);
    c.actions_cache = nullptr;
    c.filtered_actions.clear();
    c.formation = c.timeline_ranges_page = 0;
    c.unit = kAllUnits;
    ReleaseLanes(c, c.overviewLanes);
    c.timeline_from = 0;
    c.timeline_to = 0;
    c.timeline_query.fill(0);
    c.timeline_cache = nullptr;
    c.timeline_events.clear();
    c.timeline_ranges.clear();
    c.marked_event = nullptr;
    c.dragStart.reset();
    c.jumpEvent = nullptr;
    c.event_selection.reset();
    c.open_events = false;
    c.timeline_seek = 0;
    c.seekEvent = nullptr;
    c.seekFromOverview = false;
    ReleaseTimelineGraph(c);
    ReleaseComparison(c);
}

bool Cancelled(const void* raw) noexcept {
    return static_cast<const Context*>(raw)->stopping.load();
}

std::string_view PathText(std::string_view path) {
    if (path.size() >= 2 && path.front() == '"' && path.back() == '"') {
        path.remove_prefix(1); path.remove_suffix(1);
    }
    return path;
}

std::filesystem::path Utf8Path(std::string_view path) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(path.data()), path.size()));
}

std::string PathUtf8(const std::filesystem::path& path) {
    const auto bytes = path.u8string();
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

std::filesystem::path HistoryDefault() {
    const auto variable = [](const wchar_t* name) {
        wchar_t* value = nullptr;
        _wdupenv_s(&value, nullptr, name);
        const std::unique_ptr<wchar_t, decltype(&std::free)> owned(value, std::free);
        return owned ? std::filesystem::path(owned.get()) : std::filesystem::path{};
    };
    if (const auto override_path = variable(L"AZUR_DAMAGE_HISTORY"); !override_path.empty()) return override_path;
    const auto appdata = variable(L"LOCALAPPDATA");
    if (appdata.empty()) return {};
    return appdata / L"AzurPromilia" / L"DamageCounter" / L"History";
}

std::string PartyName(Context& c, const std::string& name, bool identified, bool self, unsigned index) {
    std::string role;
    if (self) role=T(c,"party.self","You");
    else {
        const auto number=std::to_string(index);
        const std::array<std::string_view,1> args{number};
        role=identified ? c.text.Format("party.teammate","Teammate {0}",args) :
            c.text.Format("party.participant","P{0}",args);
    }
    return name.empty() ? role : role+" · "+name;
}

// Only the presentation copy gets participant labels. Never key damage or
// compare two fights by an ordinal, localized role or display name.
void LabelParty(Context& c, damage_stats::Encounter& e) {
    // Pre-snapshot local histories have names, sometimes with no config IDs.
    // Resolve only the picture. A nickname is never a unit or damage key.
    if (const auto index=c.names.find("portrait_candidates");index!=c.names.end()) {
        for (auto& build:e.builds) if (build.observed_units) for (auto& unit:build.units) {
            if (!unit.PortraitId().empty() || unit.name.empty()) continue;
            const auto& byName=index->at(unit.companion ? "pet" : "hero");
            const auto group=byName.find(unit.name);
            if (group==byName.end()) continue;
            // Resolve a shared hero name only with an exclusive skill recorded
            // for this exact player and actor. Buff and target IDs are not casts.
            const auto rules=c.names.find("build_rules");
            if (!unit.companion && group->size()>1 && !unit.id.empty() &&
                rules!=c.names.end() && rules->contains("portrait_skills")) {
                const auto& keys=rules->at("portrait_skills");
                std::string matched;
                for (const auto& event:e.timeline) {
                    if (event.player!=build.player_id || event.source_id!=unit.id ||
                        (event.kind!="hit" && event.kind!="action")) continue;
                    const auto it=keys.find(event.skill_id);
                    if (it==keys.end() || std::find(group->begin(),group->end(),*it)==group->end()) continue;
                    if (!matched.empty() && matched!=it->get_ref<const std::string&>()) { matched.clear(); break; }
                    matched=it->get<std::string>();
                }
                if (!matched.empty()) { unit.portrait_fallback=std::move(matched); continue; }
            }
            const auto& id=group->front().get_ref<const std::string&>();
            const auto png=c.icons.Portrait(unit.companion,id);
            if (!png.empty() && std::all_of(group->begin()+1,group->end(),[&](const auto& candidate) {
                return std::ranges::equal(png,c.icons.Portrait(unit.companion,candidate.template get_ref<const std::string&>()));
            })) unit.portrait_fallback=id;
        }
    }
    auto& names=e.participant_names;
    for (const auto& p:e.players) if (p.attributed && !p.id.empty()) names.try_emplace(p.id,p.name);
    for (const auto& b:e.builds) if (!b.player_id.empty()) names.try_emplace(b.player_id,b.player);
    // Observed lanes have no reliable equipped slot. Distinguish duplicate
    // labels by a confirmed unit type and then by order within the formation.
    for (auto& team:e.formations) {
        std::array<std::string,6> labels;
        for (std::size_t i=0;i<team.units.size();++i) {
            const auto& track=team.units[i];
            if (track.id.empty() || std::none_of(team.units.begin(),team.units.end(),[&](const auto& other) {
                return other.id!=track.id && !other.id.empty() && other.name==track.name;
            })) continue;
            labels[i]=track.name;
            for (const auto& [bi,ui]:e.roster_cards) {
                const auto& build=e.builds[bi];
                const auto& unit=build.units[ui];
                if (build.player_id==team.player_id && unit.id==track.id) {
                    labels[i]=(unit.companion ? T(c,"build.companion","Kibo") : T(c,"build.hero","Hero"))+" · "+track.name;
                    break;
                }
            }
        }
        for (std::size_t i=0;i<labels.size();++i) if (!labels[i].empty()) {
            team.units[i].name=labels[i];
            if (std::count(labels.begin(),labels.end(),labels[i])>1)
                team.units[i].name+=" #"+std::to_string(1+std::count(labels.begin(),labels.begin()+i,labels[i]));
        }
    }
    if (names.size()<2) return;
    unsigned index{};
    const bool identified=!e.local_player_id.empty() && names.contains(e.local_player_id);
    // Keep the live damage ranking's ordinals when a replay also describes
    // players who only appear in a status effect or a snapshot.
    std::set<std::string_view> credited;
    for (const auto& p:e.players) if (p.attributed && p.damage) credited.insert(p.id);
    for (bool active:{true,false}) for (auto& [id,name] : names) {
        if (active!=credited.contains(id)) continue;
        const bool self=identified && id==e.local_player_id;
        if (!self) ++index;
        name=PartyName(c,name==id ? std::string{} : name,identified,self,index);
    }
    const auto assign=[&](std::string& display,const std::string& id) {
        if (const auto it=names.find(id);it!=names.end()) display=it->second;
    };
    const auto pair=[&](std::string& display,const std::string& owner,const std::string& other) {
        if (!names.contains(owner)) return;
        display=names.at(owner);
        if (other!=owner && names.contains(other)) display+=" \u2192 "+names.at(other);
    };
    for (auto& p:e.players) if (p.attributed) assign(p.name,p.id);
    for (auto& b:e.builds) assign(b.player,b.player_id);
    for (auto& f:e.formations) assign(f.name,f.player_id);
    for (auto& d:e.details) if (d.attributed) assign(d.player_name,d.player);
    for (auto& a:e.actions) assign(a.player_name,a.player);
    for (auto* rows:{&e.timeline,&e.notices})
        for (auto& v:*rows) pair(v.player_name,v.player,v.other_player);
    for (auto& b:e.buffs) pair(b.player,b.player_id,b.other_player);
    for (auto& o:e.settlements) {
        assign(o.player,o.owner_id);
        for (auto n:o.units) e.official[n].player=o.player;
    }
    if (identified) std::stable_partition(e.roster_cards.begin(),e.roster_cards.end(),[&](const auto& card){
        return e.builds[card.first].player_id==e.local_player_id;
    });
}

void CABBIRD_CALL Import(void* raw, CabbirdGenerationHandleV1) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        std::string pending;
        std::shared_ptr<const damage_stats::Recording> preview;
        {
            std::scoped_lock lock(c.mutex);
            pending = std::move(c.pending_path);
            preview = std::move(c.pendingPreview);
        }
        const auto path = Utf8Path(pending);
        auto result = preview ? damage_stats::AnalyzeRecording(*preview, &c.names)
                              : damage_stats::ReadEncounter(path, Cancelled, &c, &c.names);
        std::shared_ptr<Document> document;
        if (result.error == damage_stats::Error::None) {
            document = std::make_shared<Document>();
            document->path = path;
            if (preview) {
                document->previewStart = preview->hits.front().time;
                document->name = T(c, "report.preview", "Battle snapshot");
                document->meta.date = document->name;
            } else {
                document->name = PathUtf8(path.filename());
                document->meta = damage_stats::DescribeHistory(path);
            }
            document->encounter = std::move(result.encounter);
            LabelParty(c,document->encounter);
            if (c.textures) {
                try {
                    document->overview = damage_stats::OverviewPng(document->encounter, document->meta, c.labels, c.icons, nullptr, &document->composition);
                    document->narrowOverview = damage_stats::OverviewPng(document->encounter, document->meta, c.labels, c.icons, nullptr, nullptr, true);
                }
                catch (...) { Log(c, "DamageStats: overview unavailable, using summary table"); }
            }
        }
        std::scoped_lock lock(c.mutex);
        c.error = result.error;
        c.importing = false;
        c.imported = std::move(document);
    } catch (...) {
        {
            std::scoped_lock lock(c.mutex);
            c.error = damage_stats::Error::Invalid;
            c.importing = false;
        }
        Log(c, "DamageStats archive import failed");
    }
}

void CancelReportFollow(Context& c) {
    c.requestedFight.reset();
    c.previewReady.store({});
    c.previewRequest = 0;
}

void RequestImport(Context& c, std::string_view path,
                   std::shared_ptr<const damage_stats::Recording> preview = {}) {
    if (path.empty() && !preview) return;
    if (!preview) CancelReportFollow(c);
    {
        std::scoped_lock lock(c.mutex);
        if (c.importing || c.exporting) return;
        c.pending_path = path;
        c.pendingPreview = std::move(preview);
        c.importing = true;
        c.error = {};
    }
    CabbirdGenerationHandleV1 task{};
    const auto status = c.scheduler->schedule(c.scheduler->user, 0, Import, &c, &task);
    if (!Succeeded(status) || !task.id) {
        {
            std::scoped_lock lock(c.mutex);
            c.pending_path.clear();
            c.pendingPreview.reset();
            c.importing = false;
            c.error = damage_stats::Error::File;
        }
        Log(c, "DamageStats could not schedule archive import");
    }
}

void ForgetFiles(Context& c, const std::vector<std::filesystem::path>& removed) {
    {
        std::scoped_lock lock(c.recordingsMutex);
        std::erase_if(c.savedReports, [&](const auto& entry) {
            return std::find(removed.begin(), removed.end(), Utf8Path(entry.second)) != removed.end();
        });
        if (std::find(removed.begin(), removed.end(), Utf8Path(c.savedPath)) != removed.end()) {
            c.savedPath.clear();
            auto rows = c.ranking.load();
            if (rows && !rows->empty() && !rows->back()->started) c.ranking.compare_exchange_strong(rows, nullptr);
        }
    }
    std::scoped_lock lock(c.mutex);
    c.expired.insert(c.expired.end(), removed.begin(), removed.end());
    c.hasExpired = true;
}

void CABBIRD_CALL ScanHistory(void* raw, CabbirdGenerationHandleV1) noexcept {
    auto& c = *static_cast<Context*>(raw);
    damage_stats::HistoryResult result;
    try {
        std::string folder;
        std::filesystem::path removal;
        {
            std::scoped_lock lock(c.mutex);
            folder = c.scan_folder;
            removal.swap(c.removeOnScan);
        }
        const auto root = Utf8Path(folder);
        if (!removal.empty() && !Cancelled(&c)) {
            std::error_code ec;
            if (damage_stats::CanRemoveRecording(root,removal,c.recorder) &&
                std::filesystem::remove(removal,ec)) {
                c.forgottenStart = std::stoll(removal.stem().wstring());
                ForgetFiles(c,{removal});
            } else {
                c.removalFailed = true;
                Log(c, "DamageStats: history item missing, changed or not a local recording");
            }
        }
        result = damage_stats::ListHistory(root, Cancelled, &c);
        for (const auto& path : result.entries) {
            if (Cancelled(&c)) { result.error = damage_stats::Error::Cancelled; break; }
            result.labels.push_back(damage_stats::DescribeHistory(path,c.recorder));
        }
    } catch (...) {
        result.error = damage_stats::Error::File;
        Log(c, "DamageStats could not read the history folder");
    }
    std::scoped_lock lock(c.mutex);
    c.scanning_history = false;
    c.scanned_history = std::move(result);
}

void RequestHistory(Context& c, std::string_view folder, std::filesystem::path removal = {}) {
    if (folder.empty()) return;
    {
        std::scoped_lock lock(c.mutex);
        if (c.scanning_history) return;
        c.scan_folder = folder;
        c.removeOnScan = std::move(removal);
        c.removalFailed = false;
        c.pendingRemoval.clear();
        c.scanning_history = true;
        c.scanned_history.reset();
    }
    c.disk_history.reset();
    c.history_page = 0;
    CabbirdGenerationHandleV1 task{};
    const auto status = c.scheduler->schedule(c.scheduler->user, 0, ScanHistory, &c, &task);
    if (!Succeeded(status) || !task.id) {
        std::scoped_lock lock(c.mutex);
        c.scanning_history = false;
        c.removeOnScan.clear();
        c.scanned_history.emplace(damage_stats::Error::File);
    }
}

void CABBIRD_CALL Export(void* raw, CabbirdGenerationHandleV1) noexcept {
    auto& c = *static_cast<Context*>(raw);
    auto error = damage_stats::Error::File;
    std::string pngSaved;
    try {
        std::filesystem::path source;
        std::string output;
        std::shared_ptr<const Document> report;
        std::vector<damage_stats::Sheet> sections;
        {
            std::scoped_lock lock(c.mutex);
            source = std::move(c.export_path);
            output = std::move(c.pending_path);
            report = std::move(c.pngReport);
            sections = std::move(c.pngSections);
        }
        if (report) {
            auto folder = output.empty() ? source.parent_path() : Utf8Path(output);
            const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            const auto path = folder / L"Images" / (L"Cabbird-" + std::to_wstring(stamp) + L".png");
            error = damage_stats::SavePng(report->encounter, report->meta, c.labels, path, c.names, c.icons, sections);
            if (error == damage_stats::Error::None) pngSaved = PathUtf8(path);
        } else error = damage_stats::ExportEncounter(source, Utf8Path(output), Cancelled, &c);
    } catch (...) { Log(c, "DamageStats archive export failed"); }
    std::scoped_lock lock(c.mutex);
    c.exporting = false;
    c.exported = error == damage_stats::Error::None;
    c.pngSaved = std::move(pngSaved);
    c.export_error = error;
}

damage_stats::ReportLabels ReportText(Context& c) {
    return {T(c,"report.title","Combat report"), T(c,"live.total","Total damage"),
        T(c,"live.dps","Total DPS"), T(c,"column.hits","Hits"), T(c,"report.duration","Duration (s)"),
        T(c,"column.player","Player"), T(c,"column.share","Share %"), T(c,"live.hero","Hero DPS"),
        T(c,"live.pet","Kibo DPS"), T(c,"column.action","Action"), T(c,"column.source","Source"),
        T(c,"column.target","Target"), T(c,"warning.partial","Incomplete encounter"), T(c,"history.map","Map"),
        T(c,"tab.timeline","Timeline"), T(c,"timeline.ranges","Buff intervals"),
        T(c,"report.trend","Damage over time"), T(c,"report.composition","Damage by skill"),
        T(c,"report.peak","Peak"), T(c,"report.other","Other"), T(c,"report.no_time","No timed hits"),
        T(c,"report.team","Team contribution"), T(c,"report.details","Skill breakdown"),
        T(c,"report.cumulative","Cumulative"),
        T(c,"tab.actions","Actions"), T(c,"report.units","Combat units"),
        T(c,"timeline.ranges","Buff intervals"), T(c,"tab.timeline","Timeline"),
        T(c,"report.snapshot","First observation"), T(c,"record.local","Local observation")};
}

void RequestExport(Context& c, const Document& document, bool png = false) {
    const auto path = PathText(png ? c.history_folder.data() : c.destination.data());
    if (!png && path.empty()) return;
    // Freeze the displayed pages, including filters and pagination. A subsequent
    // tab change or an expired recording may release their UI textures immediately.
    std::vector<damage_stats::Sheet> sections;
    const auto append = [&](const SheetView& view) {
        if (!view.presented || !view.work) return;
        sections.push_back(view.work->sheet);
        sections.back().compact = false;
    };
    if (png) {
        append(c.sheets[10]);
        append(c.sheets[8]);
        for (const auto& view : c.moreUnits) append(view);
        for (unsigned i=0; i<10; ++i) if (i!=8) append(c.sheets[i]);
    }
    {
        std::scoped_lock lock(c.mutex);
        if (c.importing || c.exporting) return;
        c.export_path = document.path;
        c.pngReport = png ? c.history[c.selected] : nullptr;
        c.pngSections = std::move(sections);
        c.pending_path = path;
        c.exporting = true;
        c.exported = false;
        c.export_error = {};
    }
    CabbirdGenerationHandleV1 task{};
    const auto status = c.scheduler->schedule(c.scheduler->user, 0, Export, &c, &task);
    if (!Succeeded(status) || !task.id) {
        std::scoped_lock lock(c.mutex);
        c.pending_path.clear();
        c.export_path.clear();
        c.pngReport.reset();
        c.pngSections.clear();
        c.exporting = false;
        c.export_error = damage_stats::Error::File;
    }
}

void Failures(Context& c, damage_stats::Error error) {
    switch (error) {
    case damage_stats::Error::None: case damage_stats::Error::Cancelled: break;
    case damage_stats::Error::File:
        Text(c, T(c, "error.file", "Could not open the archive")); break;
    case damage_stats::Error::Invalid:
        Text(c, T(c, "error.invalid", "Invalid or unsupported encounter file")); break;
    case damage_stats::Error::TooLarge:
        Text(c, T(c, "error.large", "Archive exceeds the supported size")); break;
    case damage_stats::Error::Exists:
        Text(c, T(c, "error.exists", "The output file already exists")); break;
    }
}

std::pair<std::size_t, std::size_t> Page(Context& c, std::size_t& page, std::size_t count,
                                         std::string_view id = {}, std::size_t per_page = kRowsPerPage) {
    const auto last = count ? (count - 1) / per_page : 0;
    page = (std::min)(page, last);
    if (last) {
        const auto scoped_button = [&](std::string_view key, std::string_view label, bool enabled) {
            const auto title = T(c, key, label) + "###" + std::string(key) + std::string(id);
            return c.ui->button_enabled(c.ui->user, StringView(title), 0, 0, enabled) != 0;
        };
        if (scoped_button("page.previous", "Previous page", page > 0)) --page;
        c.ui->same_line(c.ui->user, 0, -1);
        if (scoped_button("page.next", "Next page", page < last)) ++page;
        c.ui->same_line(c.ui->user, 0, -1);
        const auto current = std::to_string(page + 1), total = std::to_string(last + 1);
        Text(c, c.text.Format("page.count", "{0} / {1}", std::array<std::string_view, 2>{current, total}));
    }
    return {page * per_page, (std::min)(count, (page + 1) * per_page)};
}

using cabbird::plugins::ChartSurface;
struct Probe {
    std::size_t bin{};
    std::uint64_t cumulative{};
};

std::optional<Probe> ReportMotion(ChartSurface& canvas, const damage_stats::Encounter& e, float progress, float phase,
                                  const damage_stats::ReportLayout& layout) {
    const auto& bins=e.damage_curve;
    if (!canvas.Available() || !e.damage || bins.empty())return {};
    const auto dy=static_cast<float>(layout.trendY);
    const bool hover=canvas.hover && canvas.x>=74 && canvas.x<=713 && canvas.y>=283+dy && canvas.y<=449+dy;
    const float u=hover?(canvas.x-74)/639:progress;
    const float at=u*static_cast<float>(bins.size());
    const auto j=std::min(static_cast<std::size_t>(at),bins.size()-1);
    std::uint64_t cumulative=0;
    for(std::size_t k=0;k<j;++k)cumulative+=bins[k];
    const float t=at-static_cast<float>(j);
    const auto amount=hover?double(cumulative+bins[j]):double(cumulative)+double(bins[j])*t*t*(3-2*t);
    const float x=74+639*(hover?float(j+1)/float(bins.size()):u);
    const float y=434+dy-static_cast<float>(140.0*amount/double(e.damage));
    if (hover) {
        const float width=639.f/static_cast<float>(bins.size());
        canvas.Line(x-width/2,294+dy,x-width/2,434+dy,0x1aff8100,width);
        const auto peak=*std::max_element(bins.begin(),bins.end());
        if (bins[j]) {
            const float peakY=434+dy-122.f*static_cast<float>(double(bins[j])/peak);
            canvas.Dot(x-width/2,peakY,6,0xfffcfaff);
            canvas.Dot(x-width/2,peakY,3.8f,0xff6527d9);
        }
    }
    if(hover||progress<1) {
        canvas.Line(x,290+dy,x,435+dy,0x84ff8200,1.5f);
        canvas.Dot(x,y,12,0x30ff8200);
        canvas.Dot(x,y,5,0xfffaffff);
        canvas.Dot(x,y,3,0xffdc7100);
    }
    canvas.Ring(x,y,5+phase*11,(static_cast<unsigned>(150*(1-phase))<<24)|0x00ff8200u,1.6f);
    if (progress<1) {
        const float a=progress*6.283185307f-1.57079633f;
        const float rx=868.f+layout.ringX+69*std::cos(a), ry=371.f+layout.ringY+69*std::sin(a);
        canvas.Dot(rx,ry,9,0x58ffffff);
        canvas.Dot(rx,ry,4,0xffffffff);
    }
    canvas.Paint();
    if(!hover)return {};
    return Probe{j,cumulative+bins[j]};
}

// The texture and its slices are published together by the worker. Keep
// tooltips on that same sample even if a newer live fight is already queued.
const damage_stats::ReportSlice* FocusSkill(ChartSurface& canvas, const damage_stats::Encounter& e,
    const damage_stats::ReportComposition& data,
    std::optional<std::string>& pinned, float phase, const damage_stats::ReportLayout& layout) {
    if (!canvas.Available() || !e.damage || data.slices.empty()) return nullptr;
    const auto& skills = data.slices;
    const float legend = static_cast<float>(data.LegendTop());
    const float legendStep = static_cast<float>(data.LegendStep());
    const int step = (layout.detailSize - 68) / layout.skills;
    const float detailLeft = layout.players && !layout.compact ? 536.f : 40.f;
    const float detailTop = static_cast<float>(layout.detailTop + 59);
    const auto sliceFor = [&](int row) { return data.detailSlices[row]; };
    std::optional<std::size_t> hover;
    if (canvas.hover) {
        const float x = canvas.x-layout.ringX, y = canvas.y-layout.ringY;
        const float distance = std::hypot(x - 868.f, y - 371.f);
        if (distance >= 55 && distance <= 84) {
            const double angle = std::atan2(x - 868.f, 371.f - y);
            const auto fraction = angle / 6.283185307179586 + (angle < 0 ? 1. : 0.);
            std::uint64_t running{};
            for (std::size_t i = 0; i < skills.size(); ++i) {
                running += skills[i].damage;
                if (fraction < static_cast<double>(running) / e.damage) { hover = i; break; }
            }
        } else if (x >= 953 && x <= 1220 && y >= legend && y < legend + skills.size() * legendStep)
            hover = static_cast<std::size_t>((y - legend) / legendStep);
        else if (canvas.x >= detailLeft + 10 && canvas.x <= 1224+layout.detailX &&
                 canvas.y >= detailTop && canvas.y < detailTop + layout.skills * step)
            hover = sliceFor(static_cast<int>((canvas.y - detailTop) / step));
        if (hover && canvas.pressed) {
            if (pinned == skills[*hover].key) pinned.reset();
            else pinned = skills[*hover].key;
        }
    }
    if (!hover && pinned) {
        const auto it = std::find_if(skills.begin(), skills.end(), [&](const auto& s) { return s.key == *pinned; });
        if (it == skills.end()) pinned.reset();
        else hover = static_cast<std::size_t>(it - skills.begin());
    }
    if (!hover) return nullptr;
    const auto& active = skills[*hover];
    constexpr unsigned colors[]{0xffe37100, 0xffd65168, 0xff6527d9, 0xff005ebf, 0xff6b8600};
    const unsigned color = colors[*hover];
    const auto tint = (color & 0x00ffffffu) | 0x16000000u;
    const float y = legend + layout.ringY + legendStep * (0.5f + static_cast<float>(*hover));
    canvas.Line(957.f+layout.ringX, y, 1220.f+layout.ringX, y, tint, legendStep-3);
    for (int row = 0; row < layout.skills; ++row) {
        if (sliceFor(row) != *hover) continue;
        const auto top = detailTop + step * row;
        canvas.Line(detailLeft + 10, top + 12, detailLeft + 10, top + step - 12, color, 3);
        canvas.Line(detailLeft + 86, top + step / 2, 1196.f+layout.detailX, top + step / 2, tint, 42);
    }
    double offset{};
    for (std::size_t i = 0; i < *hover; ++i) offset += skills[i].damage;
    const auto angle = [&](double damage) { return 6.283185307179586 * damage / e.damage; };
    const auto point = [&](double theta) {
        return std::pair{868.f + layout.ringX + 84.f * float(std::sin(theta)),
                         371.f + layout.ringY - 84.f * float(std::cos(theta))};
    };
    const auto steps = 1 + static_cast<int>(56. * active.damage / e.damage);
    auto [x0, y0] = point(angle(offset));
    for (int i = 1; i <= steps; ++i) {
        const auto [x1, y1] = point(angle(offset + double(active.damage) * i / steps));
        canvas.Line(x0,y0,x1,y1,color,2.5f);
        x0 = x1;
        y0 = y1;
    }
    const auto [x1, y1] = point(angle(offset + double(active.damage) * .5));
    canvas.Ring(x1,y1,4 + phase*6,(color & 0xffffffu) | (static_cast<unsigned>(145*(1-phase)) << 24),1.8f);
    canvas.Dot(x1,y1,3,color);
    return &active;
}

bool DisplayBoard(Context& c, const damage_stats::Encounter& e, CabbirdGenerationHandleV1 texture, float width,
                  std::chrono::steady_clock::time_point& start, const damage_stats::ReportComposition& data,
                  std::optional<std::string>& pinned, bool compact) {
    if(!texture.id)return false;
    const auto now=std::chrono::steady_clock::now();
    const auto elapsed=start==std::chrono::steady_clock::time_point{}?0.f:std::chrono::duration<float>(now-start).count();
    const auto alpha=static_cast<std::uint32_t>(145+110*std::min(elapsed*4,1.f));
    const damage_stats::ReportLayout layout(e,false,compact);
    const float scale=std::min((width-42)/layout.Width(),1.f);
    if(scale<=0 || !Succeeded(c.textures->draw(c.textures->user,texture,layout.Width()*scale,layout.Height()*scale,
                                    0x00ffffffu|(alpha<<24))))return false;
    if(start==std::chrono::steady_clock::time_point{})start=now;
    ChartSurface surface(*c.ui,scale);
    const float progress=std::min(1.f,elapsed/1.05f);
    const auto phase = ChartSurface::Phase(1.8);
    if (layout.statusHeight && surface.Available() && surface.hover &&
        surface.y >= layout.StatusTop() && surface.y < layout.StatusTop()+76) {
        static constexpr std::array links{"tab.timeline", "tab.actions", "tab.buffs", "tab.builds"};
        for (int i=0; i<4; ++i) {
            const auto x=40.f+i*(layout.StatusWidth()+12.f);
            if (surface.x < x || surface.x >= x+layout.StatusWidth()) continue;
            surface.Ring(x+layout.StatusWidth()-26,layout.StatusTop()+40.f,13+phase*4,0x84de791d,1.4f);
            if (surface.pressed) {
                c.selectedSection=links[i];
                c.timeline_from=c.timeline_to=0;
                c.focus_target.clear();
                c.action_filter={};
                c.buff_filter={};
                c.actions_query.fill(0);
                c.timeline_query.fill(0);
                c.actions_cache=c.timeline_cache=nullptr;
                c.buff_from=-1;
                c.formation=0;
                c.unit=kAllUnits;
            }
        }
    }
    if (layout.buffRows && surface.Available()) {
        const float left=static_cast<float>(layout.BuffLeft()), right=static_cast<float>(layout.BuffRight());
        const float top=static_cast<float>(layout.BuffTop()+52), bottom=static_cast<float>(layout.Height()-34);
        const bool inspect = surface.hover && surface.x>=left && surface.x<=right && surface.y>=top && surface.y<=bottom;
        if (inspect || progress < 1) {
            const float x=inspect ? surface.x : left+(right-left)*progress;
            surface.Line(x,top,x,bottom,0x9adc7100,1.5f);
            surface.Dot(x,top,3,0xffdc7100);
        }
        if (inspect && surface.pressed) {
            c.timeline_seek=static_cast<float>(e.duration*(surface.x-left)/(right-left));
            c.seekFromOverview=true;
            c.selectedSection="tab.timeline";
        }
    }
    const auto* skill = FocusSkill(surface,e,data,pinned,phase,layout);
    const auto point=ReportMotion(surface,e,progress*(2-progress),phase,layout);
    if (e.damage_curve.empty()) surface.Paint();
    if(point) {
        const auto scaleTime=e.duration/double(e.damage_curve.size());
        const auto begin=Number(scaleTime*point->bin), end=Number(scaleTime*(point->bin+1));
        const auto total=std::to_string(point->cumulative), dmg=std::to_string(e.damage_curve[point->bin]);
        Text(c,c.text.Format("report.probe","{0} - {1} s     Damage {2}     Cumulative {3}",
            std::array<std::string_view,4>{begin,end,dmg,total}));
    } else if (skill) {
        const auto damage = std::to_string(skill->damage), hits = std::to_string(skill->hits);
        const auto percent = Number(100.0 * skill->damage / e.damage);
        Text(c,c.text.Format("report.skill_focus", "{0}     Damage {1}     {2}%     Hits {3}",
             std::array<std::string_view,4>{skill->name,damage,percent,hits}));
    }
    return true;
}

bool DrawOverview(Context& c, const Document& document) {
    if (!c.textures || document.overview.empty()) return false;
    float width = 1140, height{};
    if (c.ui->get_window_size) c.ui->get_window_size(c.ui->user, &width, &height);
    const bool compact = width < 760 && !document.narrowOverview.empty();
    if (compact != c.overviewCompact) {
        if (c.overviewTexture.id)
            c.textures->release(c.textures->user, std::exchange(c.overviewTexture, {}));
        c.overviewCompact = compact;
        c.overviewRequested = false;
    }
    if (!c.overviewRequested) {
        c.overviewRequested = true;
        CabbirdTextureRequestV1 request{sizeof(request)};
        request.format = CABBIRD_TEXTURE_FORMAT_V1_AUTO;
        const auto& png=compact ? document.narrowOverview : document.overview;
        request.encoded_bytes = {png.data(), png.size()};
        if (!Succeeded(c.textures->request(c.textures->user, &request, &c.overviewTexture)))
            Log(c, "DamageStats: overview upload failed");
    }
    return DisplayBoard(c,document.encounter,c.overviewTexture,width,c.overviewStart,document.composition,c.historySkill,compact);
}

void Summary(Context& c, const damage_stats::Encounter& e) {
    if (Table(c, "damage-summary", 4)) {
        Header(c, {{"column.damage", "Damage"}, {"column.hits", "Hits"},
                   {"column.seconds", "Seconds"}, {"column.dps", "DPS"}});
        c.ui->table_next_row(c.ui->user);
        Cell(c, std::to_string(e.damage)); Cell(c, std::to_string(e.hits));
        Cell(c, Time(e.seconds)); Cell(c, Dps(e, e));
        c.ui->end_table(c.ui->user);
    }
}

template<class Row>
std::string BuffBoundary(Context& c, const Row& row) {
    if (row.start_unknown && row.end_unknown) return T(c,"buff.both","Both ends outside the sample");
    if (row.start_unknown) return T(c,"buff.start","Start not observed");
    if (row.end_unknown) return T(c,"buff.end","End not observed");
    return row.open_boundary ? T(c,"buff.open","Open boundary") : T(c,"buff.observed","Observed");
}

void CoverageWarnings(Context& c, const damage_stats::Encounter& e) {
    if (e.interrupted || (e.partial && !e.local_observation)) Text(c, T(c, "warning.partial", "Incomplete encounter"));
    else if (e.local_observation) Text(c, T(c, "record.local", "Local observation"));
    if (e.legacy_mixed_damage) Text(c, T(c, "warning.mixed", "Legacy archive mixes damage sources"));
    if (e.gaps) {
        const auto count = std::to_string(e.gaps);
        Text(c, c.text.Format("warning.gaps", "Data gaps: {0}", std::array<std::string_view, 1>{count}));
    }
    if (e.estimated_hits) {
        const auto count = std::to_string(e.estimated_hits);
        Text(c, c.text.Format("warning.estimates", "Estimated hits: {0}", std::array<std::string_view, 1>{count}));
    }
}

// A tight progress strip stays anchored to its number, including while the
// table scrolls. Only the visible page produces primitives, never an image.
void ShareCell(Context& c, std::string_view label, double fraction, unsigned color) {
    if (!(fraction > 0) || c.ui->struct_size < offsetof(CabbirdUiServiceV1, item_pointer) ||
        !c.ui->draw_item_primitives) { Cell(c, label); return; }
    // The host clips accents to the text item. Reserve a common track width
    // even for a one-digit number to keep ratios comparable across rows.
    Cell(c, std::string(label) + "              ");
    ChartSurface plot(*c.ui,1.f);
    if (!plot.Available()) return;
    const float width = 54.f * static_cast<float>(std::min(1.,fraction));
    plot.Line(0,15,54,15,0x407d8897,2.5f);
    plot.Line(0,15,width,15,color,2.5f);
    if (plot.hover) plot.Dot(width * ChartSurface::Phase(1.2),15,2,0xf0ffffff);
    plot.Paint();
}

void PlayerSources(Context& c, const damage_stats::Player& p) {
    const bool known = p.attributed && p.hero+p.pet == p.damage && p.damage;
    if (!known) { Cell(c,"-"); Cell(c,"-"); return; }
    ShareCell(c,std::to_string(p.hero),double(p.hero)/p.damage,0xffff9a32);
    ShareCell(c,std::to_string(p.pet),double(p.pet)/p.damage,0xff9cb827);
}

bool ReportSection(Context& c, const damage_stats::Encounter& e, unsigned index, bool overview = false, unsigned chunk = 0);

void Players(Context& c, const damage_stats::Encounter& e) {
    if (Button(c, "filter.all", "All players")) {
        c.player.reset(); c.filtered_details.clear(); c.details_page = c.sheets[1].page = 0;
        DiscardSheet(c,c.sheets[1]);
    }
    if (ReportSection(c,e,0)) return;
    const auto [first, last] = Page(c, c.players_page, e.players.size());
    const bool official = std::any_of(e.players.begin(), e.players.end(),
        [](const auto& player) { return player.official_damage || player.official_boss_damage; });
    if (!Table(c, "damage-players", official ? 9 : 7)) return;
    Header(c, {{"column.player", "Player"}, {"report.hero_damage", "Hero damage"}, {"report.pet_damage", "Kibo damage"},
               {"column.damage", "Damage"}, {"column.hits", "Hits"},
               {"column.share", "Share %"}, {"column.dps", "DPS"}});
    if (official) {
        Cell(c, T(c, "column.official", "Official damage"));
        Cell(c, T(c, "column.boss", "Boss damage"));
    }
    for (auto i = first; i < last; ++i) {
        const auto& p = e.players[i];
        c.ui->table_next_row(c.ui->user);
        c.ui->table_next_column(c.ui->user);
        const auto name = (p.name.empty() ? T(c, "value.unknown", "Unknown") : p.name) + "###damage-player-" + std::to_string(i);
        if (c.ui->button(c.ui->user, StringView(name), 0, 0) && c.player != i) {
            c.player = i;
            c.select_details = true;
            c.details_page = c.sheets[1].page = 0;
            DiscardSheet(c,c.sheets[1]);
            c.filtered_details.clear();
            for (const auto& row : e.details)
                if (row.player == p.id && row.attributed == p.attributed) c.filtered_details.push_back(&row);
        }
        PlayerSources(c, p);
        Cell(c, std::to_string(p.damage)); Cell(c, std::to_string(p.hits));
        Cell(c, e.damage ? Number(100.0 * static_cast<double>(p.damage) / static_cast<double>(e.damage)) : "-");
        Cell(c, Dps(p, e));
        if (official) {
            Cell(c, p.official_damage ? std::to_string(*p.official_damage) : "-");
            Cell(c, p.official_boss_damage ? std::to_string(*p.official_boss_damage) : "-");
        }
    }
    c.ui->end_table(c.ui->user);
}

void Details(Context& c, const damage_stats::Encounter& e) {
    if (c.player) {
        const auto& p = e.players[*c.player];
        const auto name = p.name.empty() ? T(c, "value.unknown", "Unknown") : p.name;
        Text(c, c.text.Format("filter.player", "Showing: {0}", std::array<std::string_view, 1>{name}));
        c.ui->same_line(c.ui->user, 0, -1);
        if (Button(c, "filter.all", "All players")) {
            c.player.reset(); c.filtered_details.clear(); c.details_page = c.sheets[1].page = 0;
        DiscardSheet(c,c.sheets[1]);
        }
    }
    if (ReportSection(c,e,1)) return;
    const auto [first, last] = Page(c, c.details_page, c.player ? c.filtered_details.size() : e.details.size());
    if (!Table(c, "damage-details", 7)) return;
    Header(c, {{"column.player", "Player"}, {"column.source", "Source"}, {"column.action", "Action"},
               {"column.target", "Target"}, {"column.damage", "Damage"}, {"column.hits", "Hits"}, {"column.dps", "DPS"}});
    for (auto i = first; i < last; ++i) {
        const auto& row = c.player ? *c.filtered_details[i] : e.details[i];
        c.ui->table_next_row(c.ui->user);
        Cell(c, row.player_name); Cell(c, row.source); Cell(c, row.skill); Cell(c, row.target);
        ShareCell(c, std::to_string(row.damage), e.damage ? double(row.damage)/e.damage : 0, 0xffdc60ba);
        Cell(c, std::to_string(row.hits)); Cell(c, Dps(row, e));
    }
    c.ui->end_table(c.ui->user);
}

std::string Kind(Context& c, std::string_view kind) {
    if (kind == "batch_estimate") return T(c, "kind.batch_estimate", "Superseded estimate");
    if (kind == "zero_hit") return T(c, "kind.zero_hit", "Zero damage");
    if (kind == "action_echo") return T(c, "kind.action_echo", "Repeated action start");
    if (kind == "stop_echo") return T(c, "kind.stop_echo", "Repeated action end");
    if (kind == "official") return T(c, "kind.official", "Official totals");
    if (kind == "confirmation") return T(c, "kind.confirmation", "Confirmation");
    if (kind == "action") return T(c, "kind.action", "Action");
    if (kind == "hit") return T(c, "kind.hit", "Hit");
    if (kind == "heal") return T(c, "kind.heal", "Heal");
    if (kind == "action_stop") return T(c, "kind.stop", "Action end");
    if (kind == "release") return T(c, "kind.release", "Release");
    if (kind == "swap") return T(c, "kind.swap", "Swap");
    if (kind == "death") return T(c, "kind.death", "Death");
    if (kind == "break") return T(c, "kind.break", "Break");
    if (kind == "clear") return T(c, "kind.clear", "Clear");
    if (kind == "gap") return T(c, "kind.gap", "Data gap");
    if (kind == "buff_baseline") return T(c, "kind.baseline", "Initial buff");
    if (kind == "buff") return T(c, "kind.buff", "Buff");
    return T(c, "value.unknown", "Unknown");
}

std::string UnitSlot(Context& c, std::size_t slot, bool companion) {
    const auto number = std::to_string(slot + 1);
    const std::array<std::string_view, 1> args{number};
    return companion ? c.text.Format("timeline.kibo_slot", "Kibo {0}", args) :
        c.text.Format("timeline.character_slot", "Character {0}", args);
}

void RequestTimelineTexture(Context& c, const std::vector<std::uint32_t>& pixels, std::uint32_t height,
    CabbirdGenerationHandleV1& handle) {
    CabbirdTextureRequestV1 request{sizeof(request)};
    request.encoded_bytes = {reinterpret_cast<const std::uint8_t*>(pixels.data()), pixels.size() * sizeof(pixels.front())};
    request.format = CABBIRD_TEXTURE_FORMAT_V1_RGBA8;
    request.width = static_cast<std::uint32_t>(pixels.size() / height);
    request.height = height;
    if (!Succeeded(c.textures->request(c.textures->user, &request, &handle)))
        Log(c, "DamageStats timeline texture unavailable");
}

void CABBIRD_CALL PaintLanes(void* raw, CabbirdGenerationHandleV1) noexcept {
    auto& c = *static_cast<Context*>(raw);
    auto job = c.queuedLanes.exchange({});
    if (job && !c.stopping) {
        try {
            const auto& data = *job->selection;
            job->art = damage_stats::PaintTimeline(data.document->encounter, job->Formation(), c.names, c.icons,
                data.events, data.ranges, data.from, data.to, job->page);
        } catch (...) { Log(c, "DamageStats: could not paint timeline lanes"); }
        job->ready.store(true);
    }
    c.painting.store(false);
}

void PrepareLanes(LaneList& lanes, std::shared_ptr<const LaneSelection> selection, std::size_t formation) {
    const auto& teams = selection->document->encounter.formations;
    const auto first = formation ? formation - 1 : 0;
    const auto last = formation ? formation : teams.size();
    for (auto i = first; i < last; ++i) {
        auto job = std::make_shared<LaneJob>();
        job->selection = selection;
        job->player = i;
        lanes.push_back(std::move(job));
    }
}

void PresentLanes(Context& c, const std::shared_ptr<LaneJob>& current) {
    auto& job = *current;
    if (job.page != job.requestedPage) {
        ReleaseLaneTextures(c, job);
        job.page = job.requestedPage;
        job.art = {};
        job.uploaded = false;
        job.ready = false;
    }
    if (job.uploaded) return;
    if (c.painting.load()) return;
    if (!job.ready.load()) {
        c.painting.store(true);
        c.queuedLanes.store(current);
        CabbirdGenerationHandleV1 task{};
        if (Succeeded(c.scheduler->schedule(c.scheduler->user, 0, PaintLanes, &c, &task)) && task.id) return;
        c.queuedLanes.store({});
        c.painting.store(false);
        Log(c, "DamageStats: timeline worker unavailable");
    }
    auto& art = job.art;
    const auto& data = *job.selection;
    for (std::size_t i = 0; i < art.lanes.size(); ++i) {
        auto& lane = art.lanes[i];
        if (!lane.empty()) RequestTimelineTexture(c, lane, art.laneHeight, job.tracks[i]);
        else if (!job.Formation().units[i].id.empty()) {
            const auto fallback = damage_stats::MakeUnitLane(data.document->encounter, job.Formation().units[i],
                data.from, data.to, damage_stats::LaneFilter{data.events, data.ranges});
            RequestTimelineTexture(c, fallback, damage_stats::kUnitLaneHeight, job.tracks[i]);
        }
        std::vector<std::uint32_t>().swap(lane);
    }
    if (!art.bands.empty()) {
        RequestTimelineTexture(c, art.bands, art.buffHeight * art.rows, job.bands);
        std::vector<std::uint32_t>().swap(art.bands);
    }
    job.uploaded = true;
}

std::string BuffName(const Context& c, const std::string& id);

struct ChartPointer {
    double left, right;
    bool pressed{}, released{};
    std::optional<double> hover;
    const damage_stats::Timeline* event{};

    void Read(Context& c, const damage_stats::Encounter& e,
              const std::vector<const damage_stats::Timeline*>& events, bool unit) {
        float fraction{};
        if (c.ui->struct_size < offsetof(CabbirdUiServiceV1, draw_item_primitives) || !c.ui->item_hover_fraction ||
            !c.ui->item_hover_fraction(c.ui->user, &fraction)) return;
        const auto time = left + (right - left) * fraction;
        hover = time;
        const auto it = std::lower_bound(events.begin(), events.end(), time,
            [](const auto* row, double t) { return row->seconds && *row->seconds < t; });
        const auto* before = it == events.begin() ? nullptr : *std::prev(it);
        const auto* after = it == events.end() ? nullptr : *it;
        const auto* nearest = !after || !after->seconds ||
            (before && time - *before->seconds < *after->seconds - time) ? before : after;
        if (!nearest || *nearest->seconds < left || *nearest->seconds > right ||
            (unit && std::abs(time - *nearest->seconds) > (right - left) * 24 / damage_stats::TimelineArt::width))
            return;
        event = nearest;
        auto caption = Time(event->seconds) + "  " + event->source + "  " + event->label + "  " + event->target;
        if (event->amount) caption += "  " + std::to_string(*event->amount);
        for (const auto& buff : e.buff_ranges) {
            if (buff.from > *event->seconds) break;
            if (buff.target_id == event->source_id && buff.Contains(*event->seconds))
                caption += "  /  " + BuffName(c, buff.buff_id);
        }
        c.ui->text_wrapped(c.ui->user, StringView(caption));
    }
};

void DrawUnitLanes(Context& c, const std::shared_ptr<LaneJob>& current, float width, ChartPointer& pointer, bool overview) {
    PresentLanes(c, current);
    auto& job = *current;
    if (!job.uploaded) return;
    const auto& formation = job.Formation();
    const auto& art = job.art;
    const auto player = std::to_string(job.player);
    if (overview || !c.formation) Text(c, formation.name);
    const float heading = std::clamp(width * 0.16f, 90.f, 168.f);
    const float chartWidth = width - heading - 6;
    for (std::size_t i = 0; i < formation.units.size(); ++i) {
        const auto& unit = formation.units[i];
        if (formation.observed && unit.id.empty()) continue;
        auto label = formation.observed ? unit.name : UnitSlot(c, i / 2, i % 2 != 0);
        if (!formation.observed && !unit.name.empty()) label += " · " + unit.name;
        label += "###damage-timeline-unit-" + player + "-" + std::to_string(i);
        if (c.ui->button_enabled(c.ui->user, StringView(label), heading, 34, !unit.id.empty())) {
            if (overview) {
                c.selectedSection = "tab.timeline";
                c.timeline_query.fill(0);
                c.focus_target.clear();
                c.timeline_from = c.timeline_to = 0;
            }
            c.unit = !overview && c.formation == job.player + 1 && c.unit == i ? kAllUnits : i;
            c.formation = job.player + 1;
            c.timeline_cache = nullptr;
            c.timeline_page = c.timeline_ranges_page = 0;
        }
        c.ui->same_line(c.ui->user, 0, 6);
        if (const auto texture = job.tracks[i]; texture.id &&
            Succeeded(c.textures->draw(c.textures->user, texture, chartWidth, art.laneHeight, 0xffffffff)))
            pointer.Read(c, job.selection->document->encounter, art.actions[i], true);
    }
    if (art.totalRows > art.pageRows) {
        const auto prev = T(c, "timeline.previous_bands", "Previous buffs") + "###damage-prev-buffs-" + player;
        const auto next = T(c, "timeline.next_bands", "More buffs") + "###damage-next-buffs-" + player;
        if (c.ui->button_enabled(c.ui->user, StringView(prev), 0, 0, job.page > 0)) --job.requestedPage;
        c.ui->same_line(c.ui->user, 0, -1);
        if (c.ui->button_enabled(c.ui->user, StringView(next), 0, 0, (job.page + 1) * art.pageRows < art.totalRows))
            ++job.requestedPage;
    }
    if (job.bands.id) {
        Text(c, T(c, "timeline.ranges", "Buff intervals"));
        c.ui->same_line(c.ui->user, heading + 14, 0);
        if (!Succeeded(c.textures->draw(c.textures->user, job.bands, chartWidth, float(art.rows * art.buffHeight), 0xffffffff)))
            return;
        const cabbird::plugins::ChartSurface surface(*c.ui, 1.f);
        if (!surface.hover) return;
        const auto* buff = art.BuffAt(int(surface.x * art.width / chartWidth), int(surface.y));
        if (!buff) return;
        const auto count = std::to_string(buff->stacks);
        const auto& encounter=job.selection->document->encounter;
        auto label = BuffName(c, buff->buff_id) + "  ·  " + encounter.BuffActor(*buff,false)
            + "  ·  " + Number(buff->from) + " – " + Number(buff->to) + " s  ·  "
            + c.text.Format("buff.stack_count", "Stacks ×{0}", std::array<std::string_view, 1>{count});
        if (!buff->source.empty()) label += "  ·  " + T(c, "column.source", "Source") + "  " + encounter.BuffActor(*buff,true);
        if (buff->open_boundary || buff->start_unknown || buff->end_unknown) label += "  ·  " + BuffBoundary(c, *buff);
        c.ui->text_wrapped(c.ui->user, StringView(label));
    }
}

std::string CatalogLabel(const Context& c, const char* category, const std::string& id, bool showId = true) {
    const auto group = c.names.find(category);
    if (group == c.names.end()) return id;
    const auto name = group->find(id);
    if (name == group->end() || !name->is_string()) return id;
    const auto& label = name->get_ref<const std::string&>();
    return showId ? label + " [" + id + "]" : label;
}

std::string BuffName(const Context& c, const std::string& id) {
    if (c.selected < c.history.size()) {
        const auto& names = c.history[c.selected]->encounter.buff_names;
        if (const auto it = names.find(id); it != names.end() && !it->second.empty()) return it->second;
    }
    return CatalogLabel(c, "buffs", id, false);
}

std::string EventTitle(Context& c, const damage_stats::Timeline& row) {
    if (row.kind == "buff" || row.kind == "buff_baseline") {
        auto text = row.label.empty() || row.label == row.skill_id ? BuffName(c, row.skill_id) : row.label;
        using damage_stats::BuffOp;
        switch (row.operation) {
        case BuffOp::Add: text += " / " + T(c, "buff.apply", "Applied"); break;
        case BuffOp::Change: text += " / " + T(c, "buff.change", "Changed"); break;
        case BuffOp::Remove: text += " / " + T(c, "buff.remove", "Removed"); break;
        default: break;
        }
        if (row.stacks) {
            const auto count = std::to_string(*row.stacks);
            text += " / " + c.text.Format("buff.stack_count", "Stacks ×{0}", std::array<std::string_view,1>{count});
        }
        return text;
    }
    return row.label;
}

void EventTable(Context& c, const std::vector<const damage_stats::Timeline*>& events, std::size_t& page) {
    const auto [first, last] = Page(c, page, events.size());
    if (!Table(c, "damage-timeline", 9)) return;
    Header(c, {{"column.seconds", "Seconds"}, {"column.event", "Event"}, {"column.player", "Player"},
               {"column.source", "Source"}, {"column.action", "Action"}, {"column.target", "Target"},
               {"event.amount", "Amount"}, {"event.field", "Field status"}, {"event.packet", "Packet"}});
    for (auto i = first; i < last; ++i) {
        const auto& row = *events[i];
        c.ui->table_next_row(c.ui->user);
        char timestamp[40] = "-";
        if (row.seconds) std::snprintf(timestamp, sizeof(timestamp), "%.3f", *row.seconds);
        Cell(c, (&row == c.marked_event ? "> " : "") + std::string(timestamp));
        Cell(c, Kind(c, row.kind)); Cell(c, row.player_name);
        Cell(c, row.source);
        Cell(c, EventTitle(c,row));
        Cell(c, row.target);
        Cell(c, row.amount ? std::to_string(*row.amount) : "-");
        Cell(c, !row.on_field ? "-" : *row.on_field ? T(c, "event.on_field", "On field") : T(c, "event.off_field", "Off field"));
        auto packet = row.sequence ? std::to_string(*row.sequence) : "";
        if (row.direction && row.route) {
            if (!packet.empty()) packet += " \u00b7 ";
            packet += std::to_string(*row.direction) + "/" + std::to_string(*row.route);
        }
        Cell(c, packet.empty() ? "-" : packet);
    }
    c.ui->end_table(c.ui->user);
}

// Filters are specific to the open recording. A tab change must not silently
// widen an interval or carry a target into a different fight.
bool ScopeControls(Context& c, const damage_stats::Encounter& e, bool withTime = true) {
    if (!e.targets.empty()) {
        const auto all = T(c, "filter.all_targets", "All targets");
        const auto display = [&](const auto& entry) {
            const auto& [id, name] = entry;
            return name.empty() || name == id ? id : name + "  [" + id + "]";
        };
        const auto it = e.targets.find(c.focus_target);
        const auto label = (it == e.targets.end() ? all : display(*it)) + "###damage-target";
        if (c.ui->begin_menu && c.ui->end_menu) {
            if (c.ui->begin_menu(c.ui->user, StringView(label), 1)) {
                if (c.ui->button(c.ui->user, StringView(all), 0, 0)) c.focus_target.clear();
                for (const auto& entry : e.targets) {
                    if (c.ui->button(c.ui->user, StringView(display(entry)), 0, 0)) c.focus_target = entry.first;
                }
                c.ui->end_menu(c.ui->user);
            }
        } else if (c.ui->button(c.ui->user, StringView(label), 0, 0)) {
            auto next = it == e.targets.end() ? e.targets.begin() : std::next(it);
            c.focus_target = next == e.targets.end() ? std::string{} : next->first;
        }
    }
    if (withTime) {
        c.ui->input_double(c.ui->user, StringView(T(c, "timeline.from", "From seconds")), &c.timeline_from, 1, 10);
        c.ui->input_double(c.ui->user, StringView(T(c, "timeline.to", "To seconds (0 = end)")), &c.timeline_to, 1, 10);
        if (!std::isfinite(c.timeline_from) || c.timeline_from < 0) c.timeline_from = 0;
        if (!std::isfinite(c.timeline_to) || c.timeline_to < 0) c.timeline_to = 0;
        if ((c.timeline_from || c.timeline_to) && Button(c, "timeline.reset", "Full range"))
            c.timeline_from = c.timeline_to = 0;
    }
    if (c.scope.from == c.timeline_from && c.scope.to == c.timeline_to && c.scope.target == c.focus_target)
        return false;
    c.scope.Select(e, c.timeline_from, c.timeline_to, c.focus_target);
    c.event_dirty = true;
    c.timeline_cache = c.actions_cache = nullptr;
    c.timeline_page = c.timeline_ranges_page = c.event_page = 0;
    c.buff_from = -1;
    return true;
}

template<class Rows, class Id, class Name>
bool ChoosePlayer(Context& c, const damage_stats::Encounter& e, PlayerFilter& filter, const Rows& rows, Id id, Name name,
                  std::span<const damage_stats::Timeline> notices = {}) {
    if (rows.empty() && notices.empty()) return false;
    const bool first = filter.names.empty();
    if (first) {
        const auto add = [&](const std::string& key, const std::string& fallback) {
            if (filter.names.contains(key)) return;
            const auto it = e.participant_names.find(key);
            filter.names.emplace(key, it == e.participant_names.end() ? fallback : it->second);
        };
        for (const auto& row : rows) {
            if constexpr (requires { row.other_player; }) {
                if (!row.other_player.empty()) {
                    add(row.*id, row.*id);
                    add(row.other_player, row.other_player);
                    continue;
                }
            }
            add(row.*id, row.*name);
        }
        for (const auto& row : notices) {
            add(row.player, row.other_player.empty() ? row.player_name : row.player);
            if (!row.other_player.empty()) add(row.other_player, row.other_player);
        }
    }
    if (filter.names.size() == 1) return first;
    const bool changed = Button(c, "timeline.next_player", "Change player");
    if (changed) {
        const auto next = filter.selected ? filter.names.upper_bound(*filter.selected) : filter.names.begin();
        if (next == filter.names.end()) filter.selected.reset();
        else filter.selected = next->first;
    }
    c.ui->same_line(c.ui->user, 0, -1);
    if (!filter.selected) Text(c, T(c, "filter.all", "All players"));
    else if (filter.selected->empty()) Text(c, T(c, "timeline.unassigned", "Unassigned"));
    else Text(c, filter.names.at(*filter.selected));
    return first || changed;
}

void OpenEvents(Context& c, EventSelection selection) {
    c.event_selection = std::move(selection);
    c.open_events = c.event_dirty = true;
    c.event_query.fill(0);
    c.log_filter.selected.reset();
    c.marked_event = nullptr;
}

void EventLog(Context& c, const damage_stats::Encounter& e) {
    if (c.sheets[6].overview) {
        c.sheets[6].page = 0;
        c.sheets[6].overview = false;
        DiscardSheet(c,c.sheets[6]);
    }
    c.open_events = false;
    if (c.jumpEvent) {
        c.event_dirty = true;
        c.event_selection.reset();
        c.log_filter = {};
        c.event_query.fill(0);
    }
    ScopeControls(c, e);
    bool changed = std::exchange(c.event_dirty, false);
    changed |= ChoosePlayer(c, e, c.log_filter, e.timeline, &damage_stats::Timeline::player,
                                &damage_stats::Timeline::player_name, e.notices);
    if (c.event_selection) {
        if (Button(c, "event.clear_selection", "All events")) {
            c.event_selection.reset();
            changed = true;
        } else {
            c.ui->same_line(c.ui->user, 0, -1);
            Text(c, c.event_selection->label);
        }
    }
    if (c.ui->input_text(c.ui->user, StringView(T(c, "event.search", "Search events, sources, targets or IDs")),
                         c.event_query.data(), c.event_query.size(), 0)) {
        c.event_selection.reset();
        changed = true;
    }
    if (changed) {
        c.events.clear();
        DiscardSheet(c,c.sheets[6]);
        c.event_page = c.sheets[6].page = 0;
        const auto match = [&](const std::string& value) {
            return c.ui->filter_match(c.ui->user, StringView(std::string_view(c.event_query.data())), StringView(value));
        };
        const auto append = [&](const damage_stats::Timeline& row) {
            if (!c.scope.Includes(row) || (c.event_selection && !c.event_selection->Matches(row))) return;
            if (!c.log_filter.Accept(row.player) && row.kind != "gap" && row.kind != "clear" &&
                (row.kind == "hit" || row.other_player.empty() || !c.log_filter.Accept(row.other_player))) return;
            if (!c.event_query[0] || match(row.source) || match(row.target) || match(row.label) ||
                match(row.source_id) || match(row.target_id) || match(row.skill_id) || match(row.kind) || match(Kind(c, row.kind)) ||
                match(row.player) || match(row.other_player) || match(row.player_name)) c.events.push_back(&row);
        };
        auto notice = e.notices.begin();
        for (const auto& row : e.timeline) {
            while (notice != e.notices.end() && damage_stats::Timeline::Earlier(*notice, row)) append(*notice++);
            append(row);
        }
        while (notice != e.notices.end()) append(*notice++);
    }
    if (c.jumpEvent) {
        const auto at = std::find(c.events.begin(), c.events.end(), c.jumpEvent);
        if (at != c.events.end()) {
            c.event_page = static_cast<std::size_t>(at - c.events.begin()) / kRowsPerPage;
            c.sheets[6].page = static_cast<std::size_t>(at - c.events.begin()) / 8;
            c.marked_event = *at;
        }
        c.jumpEvent = nullptr;
    }
    if (!ReportSection(c,e,6)) EventTable(c, c.events, c.event_page);
}

float TimelineWidth(Context& c) {
    float width = 640, height{};
    if (c.ui->get_window_size) c.ui->get_window_size(c.ui->user, &width, &height);
    return std::clamp(width - 40, 300.0f, 1280.0f);
}

void OverviewTimeline(Context& c, const damage_stats::Encounter& e) {
    if (!c.textures || e.formations.empty() || e.duration <= 0) return;
    if (c.overviewLanes.empty()) {
        auto selection = std::make_shared<LaneSelection>();
        selection->document = c.history.at(c.selected);
        selection->to = e.duration;
        selection->events.reserve(e.timeline.size());
        selection->ranges.reserve(e.buff_ranges.size());
        for (const auto& event : e.timeline) selection->events.push_back(&event);
        for (const auto& buff : e.buff_ranges) selection->ranges.push_back(&buff);
        PrepareLanes(c.overviewLanes, std::move(selection), 0);
    }
    ChartPointer pointer{0, e.duration};
    const auto width = TimelineWidth(c);
    for (const auto& job : c.overviewLanes) DrawUnitLanes(c, job, width, pointer, true);
}

void Timeline(Context& c, const damage_stats::Encounter& e) {
    if (c.sheets[2].overview) {
        c.sheets[2].page = 0;
        c.sheets[2].overview = false;
        DiscardSheet(c,c.sheets[2]);
    }
    if (c.seekEvent) {
        c.formation = 0;
        c.unit = kAllUnits;
        c.timeline_query.fill(0);
        c.timeline_cache = nullptr;
    }
    if (!c.textures && !e.damage_curve.empty()) {
        const auto peak = *std::max_element(e.damage_curve.begin(), e.damage_curve.end());
        if (peak) {
            constexpr std::array<std::string_view, 9> bars{" ", "\u2581", "\u2582", "\u2583", "\u2584", "\u2585", "\u2586", "\u2587", "\u2588"};
            std::string curve;
            for (const auto value : e.damage_curve) {
                const auto level = value ? 1 + static_cast<std::size_t>(7.0 * static_cast<double>(value) / static_cast<double>(peak)) : 0;
                curve += bars[level];
            }
            const auto seconds = Time(e.seconds);
            Text(c, c.text.Format("timeline.span", "Damage · 0–{0} s", std::array<std::string_view, 1>{seconds}));
            Text(c, curve);
        }
    }
    const damage_stats::Formation* selected_formation = nullptr;
    const damage_stats::UnitTrack* track = nullptr;
    bool changed = false;
    if (!e.formations.empty()) {
        if (Button(c, "timeline.next_player", "Change player")) {
            c.formation = (c.formation + 1) % (e.formations.size() + 2);
            c.unit = kAllUnits;
            changed = true;
        }
        c.ui->same_line(c.ui->user, 0, -1);
        if (c.formation == 0) {
            Text(c, T(c, "filter.all", "All players"));
        }
        else if (c.formation > e.formations.size()) {
            Text(c, T(c, "timeline.unassigned", "Unassigned"));
            track = &e.unassigned;
        } else {
            const auto& formation = e.formations[c.formation - 1];
            selected_formation = &formation;
            Text(c, formation.name);
            if (Button(c, "timeline.next_unit", "Change unit")) {
                for (std::size_t n = 0; n <= formation.units.size(); ++n) {
                    c.unit = (c.unit + 1) % (formation.units.size() + 1);
                    if (c.unit == kAllUnits || !formation.units[c.unit].id.empty()) break;
                }
                changed = true;
            }
            c.ui->same_line(c.ui->user, 0, -1);
            if (c.unit == kAllUnits) Text(c, T(c, "timeline.all_units", "All units"));
            else {
                track = &formation.units[c.unit];
                const auto name = UnitSlot(c, c.unit / 2, c.unit % 2 != 0);
                Text(c, formation.observed ? track->name : track->name.empty() ? name : name + "  " + track->name);
            }
        }
    }
    changed |= c.ui->input_double(c.ui->user, StringView(T(c, "timeline.from", "From seconds")), &c.timeline_from, 1, 10) != 0;
    changed |= c.ui->input_double(c.ui->user, StringView(T(c, "timeline.to", "To seconds (0 = end)")), &c.timeline_to, 1, 10) != 0;
    changed |= c.ui->input_text(c.ui->user, StringView(T(c, "timeline.search", "Search events or buffs")),
                              c.timeline_query.data(), c.timeline_query.size(), 0) != 0;
    if (changed) c.timeline_page = c.timeline_ranges_page = 0;
    if (!std::isfinite(c.timeline_from) || c.timeline_from < 0) c.timeline_from = 0;
    if (!std::isfinite(c.timeline_to) || c.timeline_to < 0) c.timeline_to = 0;
    if (e.duration > 0 && c.ui->slider_float) {
        const double rangeEnd = c.timeline_to ? std::min(c.timeline_to, e.duration) : e.duration;
        float zoom = float(std::clamp(e.duration / std::max(rangeEnd - c.timeline_from, 0.001), 1., 32.));
        if (c.ui->slider_float(c.ui->user, StringView(T(c,"timeline.zoom","Time zoom")), &zoom, 1, 32)) {
            const double span = e.duration / zoom;
            c.timeline_from = std::clamp((rangeEnd + c.timeline_from - span) / 2, 0., e.duration - span);
            c.timeline_to = c.timeline_from + span;
            changed = true;
        }
        const auto span = (c.timeline_to ? c.timeline_to : e.duration) - c.timeline_from;
        if (span > 0 && span < e.duration) {
            auto start = float(c.timeline_from);
            if (c.ui->slider_float(c.ui->user, StringView(T(c,"timeline.pan","Pan")), &start, 0, float(e.duration-span))) {
                c.timeline_from = start;
                c.timeline_to = start + span;
                changed = true;
            }
        }
        if (Button(c,"timeline.reset","Full range", c.timeline_from || c.timeline_to)) {
            c.timeline_from = c.timeline_to = 0;
            changed = true;
        }
        if (changed) c.timeline_page = c.timeline_ranges_page = 0;
    }
    const auto match = [&](std::string_view value) {
        return c.ui->filter_match(c.ui->user, StringView(std::string_view(c.timeline_query.data())), StringView(value)) != 0;
    };
    changed |= ScopeControls(c, e, false);
    const auto visible = [&](double from, double to) {
        return to >= c.timeline_from && (!c.timeline_to || from <= c.timeline_to);
    };
    const auto duration = e.seconds.value_or(e.duration);
    const auto end = c.timeline_to > 0 ? (std::min)(c.timeline_to, duration) : duration;
    if (changed || c.timeline_cache != &e) {
        c.timeline_cache = &e;
        DiscardSheet(c,c.sheets[2]);
        DiscardSheet(c,c.sheets[5]);
        c.sheets[2].page = c.sheets[5].page = 0;
        c.timeline_events.clear();
        c.timeline_ranges.clear();
        c.marked_event = nullptr;
        const auto belongs = [&](const std::string& unit) {
            if (!c.formation || track || !selected_formation) return true;
            return !unit.empty() && std::any_of(selected_formation->units.begin(), selected_formation->units.end(),
                [&](const auto& slot) { return slot.id == unit; });
        };
        const auto event_count = track ? track->events.size() : e.timeline.size();
        for (std::size_t i = 0; i < event_count; ++i) {
            const auto& row = e.timeline[track ? track->events[i] : i];
            if (!belongs(row.kind == "buff" || row.kind == "buff_baseline" ? row.target_id : row.source_id)) continue;
            if (!c.scope.Includes(row)) continue;
            if (c.timeline_query[0] && !match(row.label) && !match(row.source) && !match(row.target) &&
                !match(row.source_id) && !match(row.target_id) && !match(row.player_name) && !match(row.player) &&
                !match(row.skill_id) && !match(Kind(c, row.kind))) continue;
            c.timeline_events.push_back(&row);
        }
        const auto count = track ? track->buff_ranges.size() : e.buff_ranges.size();
        for (std::size_t i = 0; i < count; ++i) {
            const auto& row = e.buff_ranges[track ? track->buff_ranges[i] : i];
            if (!belongs(row.target_id) || (!c.scope.target.empty() && row.target_id != c.scope.target)) continue;
            if (visible(row.from, row.to) && (!c.timeline_query[0] || match(BuffName(c, row.buff_id)) ||
                match(CatalogLabel(c, "buff_descriptions", row.buff_id)) || match(row.target_id) || match(row.target) || match(row.source) ||
                (row.group<e.buffs.size() && match(e.buffs[row.group].player))))
                c.timeline_ranges.push_back(&row);
        }
        ReleaseTimelineGraph(c);
        if (c.textures && end > c.timeline_from) {
            damage_stats::HitBins bins{c.timeline_from, end};
            for (const auto* event : c.timeline_events) bins.Add(*event);
            const auto graph = damage_stats::MakeTimelineGraph(bins.damage, c.timeline_events, c.timeline_ranges,
                end - c.timeline_from, c.timeline_from, end, {}, 0, c.timeline_from);
            RequestTimelineTexture(c, graph, damage_stats::kTimelineHeight, c.timeline_graph);
            if (!e.formations.empty() && (!c.formation || selected_formation)) {
                auto selection = std::make_shared<LaneSelection>();
                selection->document = c.history.at(c.selected);
                selection->events = c.timeline_events;
                selection->ranges = c.timeline_ranges;
                selection->from = c.timeline_from;
                selection->to = end;
                PrepareLanes(c.lanes, std::move(selection), c.formation);
            }
        }
    }
    if (c.timeline_graph.id) {
        const auto width = TimelineWidth(c);
        CabbirdInputSnapshotV1 input{sizeof(input)};
        const bool down = c.input && c.input->snapshot && Succeeded(c.input->snapshot(c.input->user, &input)) &&
            (input.mouse_buttons & 1);
        ChartPointer pointer{c.timeline_from, end, down && !c.chartDown, !down && c.chartDown};
        c.chartDown = down;
        if (Succeeded(c.textures->draw(c.textures->user, c.timeline_graph, width, 80, 0xffffffff))) {
            pointer.Read(c, e, c.timeline_events, false);
            Text(c, T(c, "timeline.legend", "Total damage · Events · Buff coverage"));
        }
        for (const auto& job : c.lanes) DrawUnitLanes(c, job, width, pointer, false);
        if (pointer.pressed) c.dragStart = pointer.hover;
        if (pointer.hover && pointer.released && c.dragStart) {
            const auto time = *pointer.hover;
            if (std::abs(time - *c.dragStart) > (end - c.timeline_from) * 0.01) {
                c.timeline_from = std::min(time, *c.dragStart);
                c.timeline_to = std::max(time, *c.dragStart);
                c.timeline_cache = nullptr;
                c.timeline_page = c.timeline_ranges_page = 0;
            } else c.jumpEvent = pointer.event;
        }
        if (!down) c.dragStart.reset();
    }
    // Several effects and hits can share an identical timestamp. A card click
    // carries the selected event itself. Only a time slider uses nearest time.
    if (const auto* exact = std::exchange(c.seekEvent,nullptr)) {
        c.seekFromOverview=false;
        c.marked_event=nullptr;
        const auto at = std::find(c.timeline_events.begin(),c.timeline_events.end(),exact);
        if (at != c.timeline_events.end()) {
            c.marked_event = exact;
            const auto i = static_cast<std::size_t>(at - c.timeline_events.begin());
            c.timeline_page = i / kRowsPerPage;
            c.sheets[2].page = i / 8;
        }
    }
    if (end > c.timeline_from && c.ui->slider_float && !c.timeline_events.empty()) {
        const auto left = static_cast<float>(c.timeline_from), right = static_cast<float>(end);
        c.timeline_seek = std::clamp(c.timeline_seek, left, right);
        if (left < right && (c.ui->slider_float(c.ui->user, StringView(T(c, "timeline.seek", "Jump to event (s)")),
                &c.timeline_seek, left, right) || std::exchange(c.seekFromOverview,false))) {
            const auto first = c.timeline_events.begin();
            const auto timed_end = std::find_if(first, c.timeline_events.end(), [](const auto* row) { return !row->seconds; });
            auto nearest = std::lower_bound(first, timed_end, c.timeline_seek,
                [](const auto* row, double time) { return *row->seconds < time; });
            if (nearest != first && (nearest == timed_end ||
                c.timeline_seek - *(*std::prev(nearest))->seconds < *(*nearest)->seconds - c.timeline_seek)) --nearest;
            if (nearest != timed_end) {
                c.marked_event = *nearest;
                c.timeline_page = static_cast<std::size_t>(nearest - first) / kRowsPerPage;
                c.sheets[2].page = static_cast<std::size_t>(nearest - first) / 8;
            }
        }
        if (c.marked_event) {
            const auto& row = *c.marked_event;
            Text(c, Time(row.seconds) + "  ·  " + Kind(c, row.kind) + "  ·  " + row.source + "  " + row.label + "  " + row.target);
        }
    }
    if (!ReportSection(c,e,2)) EventTable(c, c.timeline_events, c.timeline_page);
    if (c.timeline_ranges.empty() || ReportSection(c,e,5)) return;
    Text(c, T(c, "timeline.ranges", "Buff intervals"));
    const auto [left, right] = Page(c, c.timeline_ranges_page, c.timeline_ranges.size(), "buff-ranges");
    if (!Table(c, "damage-timeline-buffs", 7)) return;
    Header(c, {{"column.buff", "Buff"}, {"column.target", "Target"}, {"column.source", "Source"},
               {"column.start", "Start (s)"}, {"column.end", "End (s)"},
               {"column.stacks", "Peak stacks"}, {"column.coverage", "Coverage"}});
    for (auto i = left; i < right; ++i) {
        const auto& row = *c.timeline_ranges[i];
        c.ui->table_next_row(c.ui->user);
        Cell(c, BuffName(c, row.buff_id)); Cell(c, e.BuffActor(row,false)); Cell(c, e.BuffActor(row,true));
        Cell(c, Number(row.from)); Cell(c, Number(row.to)); Cell(c, std::to_string(row.stacks));
        Cell(c, BuffBoundary(c,row));
    }
    c.ui->end_table(c.ui->user);
}

std::string ExecutionCount(Context& c, const damage_stats::Action& action) {
    if (!action.executions) return "-";
    const auto count = std::to_string(action.executions);
    return action.sampled ? c.text.Format("actions.sampled","{0} observed",
        std::array<std::string_view,1>{count}) : count;
}

void Actions(Context& c, const damage_stats::Encounter& e) {
    ScopeControls(c, e);
    const auto changed = c.ui->input_text(c.ui->user, StringView(T(c, "actions.search", "Search players, sources or skills")),
                                          c.actions_query.data(), c.actions_query.size(), 0);
    const auto picked = ChoosePlayer(c, e, c.action_filter, e.actions, &damage_stats::Action::player,
                                     &damage_stats::Action::player_name);
    if (picked || changed || c.actions_cache != &e) {
        c.actions_page = c.sheets[3].page = 0;
        DiscardSheet(c,c.sheets[3]);
        c.filtered_actions.clear();
        if (c.actions_cache != &e) {
            if (c.scope.Whole()) c.ranged_actions.clear();
            else c.ranged_actions = damage_stats::SummarizeActions(e, c.scope);
            c.actions_cache = &e;
        }
        const auto query = StringView(std::string_view(c.actions_query.data()));
        const auto match = [&](std::string_view value) {
            return c.ui->filter_match(c.ui->user, query, StringView(value)) != 0;
        };
        for (const auto& row : c.scope.Whole() ? e.actions : c.ranged_actions) {
            if (!c.action_filter.Accept(row.player)) continue;
            if (!c.actions_query[0] || match(row.player_name) || match(row.player) || match(row.source) ||
                match(row.source_id) || match(row.skill) || match(row.skill_id))
                c.filtered_actions.push_back(&row);
        }
    }
    if (ReportSection(c,e,3)) return;
    const auto [first, last] = Page(c, c.actions_page, c.filtered_actions.size());
    if (!Table(c, "damage-actions", 11)) return;
    Header(c, {{"column.player", "Player"}, {"column.source", "Source"}, {"column.action", "Action"},
               {"actions.executions", "Executions"}, {"column.hits", "Hits"}, {"column.damage", "Damage"},
               {"actions.per_execution", "Damage per linked execution"}, {"actions.mean_interval", "Mean interval (s)"},
               {"actions.on_field", "On-field damage"}, {"actions.off_field", "Off-field damage"},
               {"actions.unknown_field", "Unknown field status"}});
    for (auto i = first; i < last; ++i) {
        const auto& row = *c.filtered_actions[i];
        c.ui->table_next_row(c.ui->user);
        Cell(c, row.player_name); Cell(c, row.source);
        c.ui->table_next_column(c.ui->user);
        if (c.icons.Draw(c.textures, "skill", row.skill_id, 22)) c.ui->same_line(c.ui->user, 0, 4);
        const auto& name = row.skill.empty() ? row.skill_id : row.skill;
        const auto label = (name.empty() ? "-" : name) + "###action-events-" + std::to_string(i);
        if (c.ui->button(c.ui->user, StringView(label), 0, 0))
            OpenEvents(c, {row.source_id, row.skill_id, row.source + " / " + name, std::nullopt});
        Cell(c, ExecutionCount(c,row));
        Cell(c, std::to_string(row.hits));
        ShareCell(c, std::to_string(row.damage), e.damage ? double(row.damage)/e.damage : 0, 0xffdc60ba);
        Cell(c, row.sampled && row.damage_per_execution ? c.text.Format("actions.sampled_average",
            "{0} (same sample)",std::array<std::string_view,1>{Time(row.damage_per_execution)}) :
            Time(row.damage_per_execution));
        Cell(c, Time(row.mean_interval));
        Cell(c, std::to_string(row.on_field)); Cell(c, std::to_string(row.off_field));
        Cell(c, std::to_string(row.unknown_field));
    }
    c.ui->end_table(c.ui->user);
}

void Buffs(Context& c, const damage_stats::Encounter& e) {
    if (e.buffs.empty()) {
        Text(c,T(c,"report.no_effects","No status effects recorded for this fight"));
        return;
    }
    ScopeControls(c, e);
    const double end = c.timeline_to ? (std::min)(c.timeline_to, e.duration) : e.duration;
    const bool bounded = c.timeline_from > 0 || end < e.duration || !c.scope.target.empty();
    const auto picked = ChoosePlayer(c, e, c.buff_filter, e.buffs, &damage_stats::Buff::player_id, &damage_stats::Buff::player);
    if (picked || c.buff_from != c.timeline_from || c.buff_to != end) {
        c.buff_from = c.timeline_from;
        c.buff_to = end;
        c.buffs_page = c.sheets[4].page = 0;
        DiscardSheet(c,c.sheets[4]);
        if (bounded || c.buff_filter.selected) {
            c.selected_buffs = bounded ? damage_stats::BuffCoverage(e, c.buff_from, end, c.scope.target) : e.buffs;
            std::erase_if(c.selected_buffs, [&](const auto& row) {
                return !c.buff_filter.Accept(row.player_id) &&
                       (row.other_player.empty() || !c.buff_filter.Accept(row.other_player));
            });
        }
    }
    const auto& rows = (bounded || c.buff_filter.selected) ? c.selected_buffs : e.buffs;
    if (ReportSection(c,e,4)) return;
    const auto [first, last] = Page(c, c.buffs_page, rows.size());
    if (!Table(c, "damage-buffs", 10)) return;
    Header(c, {{"column.buff", "Buff"}, {"column.player", "Player"}, {"column.target", "Target"},
               {"column.source", "Source"}, {"column.seconds", "Seconds"}, {"column.uptime", "Uptime %"},
               {"column.stacks", "Peak stacks"}, {"column.damage", "Damage"},
               {"column.damage_taken", "Damage taken"}, {"column.coverage", "Coverage"}});
    for (auto i = first; i < last; ++i) {
        const auto& row = rows[i];
        c.ui->table_next_row(c.ui->user);
        c.ui->table_next_column(c.ui->user);
        const auto name = row.name.empty() ? BuffName(c, row.id) : row.name;
        const auto label = name + "###buff-events-" + std::to_string(i);
        if (c.ui->button(c.ui->user, StringView(label), 0, 0))
            OpenEvents(c, {row.source_id, row.id, row.source + " / " + name + " / " + row.target, row.target_id});
        Cell(c, row.player); Cell(c, row.target); Cell(c, row.source);
        Cell(c, Number(row.seconds)); ShareCell(c, Number(row.percent), row.percent/100, 0xff9cb827);
        Cell(c, std::to_string(row.stacks));
        Cell(c, std::to_string(row.dealt)); Cell(c, std::to_string(row.taken));
        Cell(c, BuffBoundary(c,row));
    }
    c.ui->end_table(c.ui->user);
}

void Official(Context& c, const damage_stats::Encounter& e) {
    ReportSection(c,e,7);
    const auto [first, last] = Page(c, c.official_page, e.settlements.size(), "settlements");
    if (!Table(c, "damage-settlements", 6)) return;
    Header(c, {{"column.player", "Player"}, {"official.observed", "Observed damage"},
               {"column.official", "Official damage"}, {"official.delta", "Observed - official"},
               {"column.boss", "Boss damage"}, {"official.sequence", "Sequence"}});
    const auto amount = [&](auto value) { Cell(c, value ? std::to_string(*value) : "-"); };
    for (auto i = first; i < last; ++i) {
        const auto& row = e.settlements[i];
        c.ui->table_next_row(c.ui->user);
        c.ui->table_next_column(c.ui->user);
        const auto label = (c.settlement == i ? "> " : "") + row.player + "###settlement-" + std::to_string(i);
        if (c.ui->button(c.ui->user, StringView(label), 0, 0)) {
            c.settlement = i;
            c.units_page = 0;
        }
        amount(row.observed);
        amount(row.damage);
        if (row.observed && row.damage) {
            const auto a = *row.observed, b = *row.damage;
            Cell(c, a == b ? "0" : a > b ? "+" + std::to_string(a - b) : "-" + std::to_string(b - a));
        } else Cell(c, "-");
        amount(row.boss);
        amount(row.sequence);
    }
    c.ui->end_table(c.ui->user);
    if (c.settlement >= e.settlements.size()) return;
    const auto& selection = e.settlements[c.settlement];
    if (selection.units.empty()) return;
    const auto [begin, end] = Page(c, c.units_page, selection.units.size(), "units");
    if (!Table(c, "damage-official", 6)) return;
    Header(c, {{"column.player", "Player"}, {"column.source", "Source"},
               {"column.damage", "Damage"}, {"column.boss", "Boss damage"},
               {"column.healing", "Healing"}, {"column.damage_taken", "Damage taken"}});
    for (auto i = begin; i < end; ++i) {
        const auto& row = e.official[selection.units[i]];
        c.ui->table_next_row(c.ui->user);
        Cell(c, row.player); Cell(c, row.unit);
        amount(row.damage); amount(row.boss_damage); amount(row.healing); amount(row.damage_taken);
    }
    c.ui->end_table(c.ui->user);
}

std::string BuildElement(Context& c, unsigned element) {
    switch (element) {
        case 0: return T(c, "element.neutral", "Neutral");
        case 1: return T(c, "element.fire", "Fire");
        case 2: return T(c, "element.wind", "Wind");
        case 3: return T(c, "element.earth", "Earth");
        case 4: return T(c, "element.wood", "Wood");
        case 5: return T(c, "element.ice", "Ice");
        case 6: return T(c, "element.water", "Water");
        case 7: return T(c, "element.lightning", "Lightning");
        case 8: return T(c, "element.light", "Light");
        case 9: return T(c, "element.dark", "Dark");
        default: return "#" + std::to_string(element);
    }
}

std::string BuildElements(Context& c, const damage_stats::BuildUnit& unit) {
    std::string result;
    for (const auto element : unit.elements) {
        if (!result.empty()) result += " / ";
        result += BuildElement(c, element);
    }
    return result;
}

std::string AttributeName(Context& c, std::uint32_t id) {
    switch (id) {
        case 1: case 1001: case 2001: return T(c, "build.attack", "Attack");
        case 3: case 1003: case 2003: return T(c, "build.defense", "Defense");
        case 5: case 1005: case 2005: return T(c, "build.hp", "HP");
        case 6: return T(c, "build.energy", "Max energy");
        case 7: return T(c, "build.crit_rate", "Crit rate");
        case 8: return T(c, "build.crit_damage", "Crit damage");
        case 21: return T(c, "build.damage_bonus", "Damage bonus");
        case 22: return T(c, "build.damage_reduction", "Damage reduction");
        case 23: return T(c, "build.healing_bonus", "Healing bonus");
        case 24: return T(c, "build.healing_received", "Healing received bonus");
        case 29: return T(c, "build.defense_penetration", "Defense penetration");
        case 105: return T(c, "build.energy_recovery", "Energy recovery bonus");
        case 107: return T(c, "build.flat_penetration", "Flat physical defense penetration");
        case 110: return T(c, "build.energy_per_second", "Energy per second");
        case 115: return T(c, "build.cooldown", "Cooldown reduction");
        case 118: return T(c, "build.chime_cooldown", "Star Chime cooldown reduction");
        case 222: return T(c, "build.stagger", "Stagger damage bonus");
        case 228: return T(c, "build.energy_attack", "Energy recovery from attacks");
        case 229: case 1229: case 2229: return T(c, "build.ex_power", "EX intensity");
        case 230: return T(c, "build.break_value", "Break value");
        case 231: return T(c, "build.ex_crit", "EX crit rate");
    }
    if (id >= 51 && id <= 60) {
        const auto element = BuildElement(c, id - 51);
        return c.text.Format("build.element_bonus", "{0} damage bonus", std::array<std::string_view, 1>{element});
    }
    const auto value = std::to_string(id);
    return c.text.Format("build.attribute_id", "Attribute #{0}", std::array<std::string_view, 1>{value});
}

std::string GearSlot(Context& c, std::uint32_t slot) {
    switch (slot) {
        case 0: return T(c, "build.soul_essence", "Soul Essence");
        case 1: return T(c, "build.weapon", "Weapon");
        case 2: return T(c, "build.top", "Top");
        case 3: return T(c, "build.bottom", "Bottom");
        case 4: return T(c, "build.head", "Head accessory");
        case 5: return T(c, "build.wrist", "Wrist accessory");
        default: return T(c, "build.item", "Equipment item");
    }
}

std::string GearSource(Context& c, const damage_stats::BuildGear& item) {
    if (item.main.empty()) return {};
    switch (item.origin) {
        case damage_stats::GearOrigin::Module: return T(c, "build.module_stats", "Recorded module");
        case damage_stats::GearOrigin::Catalog: return T(c, "build.catalog_stats", "Catalog estimate");
        case damage_stats::GearOrigin::Base: return T(c, "build.base_stats", "Base stats");
        default: return T(c, "build.recorded_stats", "Recorded stats");
    }
}

std::string GearValue(Context& c, const std::string& value, bool inferred) {
    return inferred ? c.text.Format("build.matched", "{0} (matched)", std::array<std::string_view, 1>{value}) : value;
}

std::string GearGrade(Context& c, std::uint32_t slot) {
    return slot ? T(c, "build.gear_grade", "Gear grade") : T(c, "build.stack", "Stack level");
}

void RarityMark(Context& c, std::uint64_t rarity, bool portrait = false) {
    if (!rarity) return;
    ChartSurface canvas(*c.ui, 1);
    if (!canvas.Available()) return;
    constexpr std::array colors{0xffb7bec9u, 0xff9bdd83u, 0xffffb97fu, 0xffffa5ceu, 0xff69c5ffu};
    const auto ink = colors[(std::min)(static_cast<std::size_t>(rarity), colors.size()) - 1];
    if (portrait) canvas.Line(3, 66, 65, 66, ink, 3);
    else canvas.Dot(4, 8, 3, ink);
    canvas.Paint();
}

std::string SkillName(const damage_stats::BuildSkill& skill) {
    return !skill.name.empty() ? skill.name : skill.id.empty() ? "-" : "#" + skill.id;
}

void BuildAttributes(Context& c, const std::vector<damage_stats::BuildAttribute>& rows) {
    for (const auto& row : rows) {
        auto value = Number(row.percent ? row.value * 100 : row.value);
        if (row.percent) value += '%';
        c.ui->table_next_row(c.ui->user);
        Cell(c, AttributeName(c, row.id));
        Cell(c, row.raw ? c.text.Format("build.raw_value", "{0} (raw)", std::array<std::string_view, 1>{value}) : value);
    }
}

void SetBonus(Context& c, const std::string& table, const damage_stats::BuildUnit& hero) {
    if (hero.set_bonus.empty() || !Table(c, table + "-set", 2)) return;
    Header(c, {{"build.set_bonus", "Set bonus"}, {"build.value", "Value"}});
    BuildAttributes(c, hero.set_bonus);
    c.ui->end_table(c.ui->user);
}

void BuildSkills(Context& c, std::string_view heading, const std::vector<damage_stats::BuildSkill>& skills) {
    if (skills.empty() || !Table(c, heading, 3)) return;
    c.ui->table_next_row(c.ui->user);
    Cell(c, heading); Cell(c, T(c, "build.level", "Level")); Cell(c, T(c, "build.position", "Slot"));
    for (const auto& skill : skills) {
        c.ui->table_next_row(c.ui->user);
        Cell(c, skill.rarity ? "   " + SkillName(skill) : SkillName(skill));
        RarityMark(c, skill.rarity);
        Cell(c, skill.level.empty() ? "-" : skill.level);
        Cell(c, skill.position ? std::to_string(skill.position) : "-");
    }
    c.ui->end_table(c.ui->user);
}

std::string UnfilledGear(Context& c, bool empty) {
    return empty ? T(c, "build.empty_slot", "Empty slot") : T(c, "build.not_captured", "Not recorded");
}

void BuildCard(Context& c, const damage_stats::BuildUnit& unit) {
    const auto field = [&](std::string label, std::string_view value) {
        if (value.empty()) return;
        c.ui->table_next_row(c.ui->user);
        Cell(c, label); Cell(c, value);
    };
    const auto joined = [](const std::vector<std::string>& ids) {
        std::string value;
        for (const auto& id : ids) {
            if (id == "0") continue;
            if (!value.empty()) value += ", ";
            if (id.find_first_not_of("0123456789") == std::string::npos) value += "#";
            value += id;
        }
        return value;
    };
    if (Table(c, "build-overview", 2)) {
        field(T(c, "build.elements", "Elements"), BuildElements(c, unit));
        if (unit.rarity) field(T(c, "build.rarity", "Rarity"), std::to_string(unit.rarity));
        field(T(c, "build.level", "Level"), unit.level);
        field(T(c, "build.rank", "Ascension rank"), unit.rank);
        field(T(c, "build.attunement", "Attunement"), unit.attunement);
        field(T(c, "build.gifts", "Star Gifts"), joined(unit.gifts));
        field(T(c, "build.talents", "Innate talents"), joined(unit.talents));
        c.ui->end_table(c.ui->user);
    }
    if (!unit.attributes.empty() && Table(c, "build-attributes", 2)) {
        if (unit.combined_attributes)
            Header(c, {{"build.combined", "Combined attributes"}, {"build.value", "Value"}});
        else Header(c, {{"build.total_attributes", "Total attributes"}, {"build.value", "Value"}});
        BuildAttributes(c, unit.attributes);
        c.ui->end_table(c.ui->user);
    }
    if (!unit.contributions.empty() && Table(c, "build-contributions", 2)) {
        Header(c, {{"build.contributions", "Attribute contributions"}, {"build.value", "Value"}});
        for (const auto& group : unit.contributions) {
            const auto number = std::to_string(group.module);
            const auto label = c.text.Format("build.module", "Attribute source #{0}", std::array<std::string_view, 1>{number});
            field(label, " ");
            BuildAttributes(c, group.attributes);
        }
        c.ui->end_table(c.ui->user);
    }
    BuildSkills(c, T(c, "build.skills", "Skills"), unit.skills);
    BuildSkills(c, T(c, "build.genes", "Genes"), unit.genes);
    if (!unit.companion && Table(c, "build-equipment", 2)) {
        Header(c, {{"build.equipment", "Equipment"}, {"build.details", "Details"}});
        std::uint32_t next{};
        const auto gaps = [&](std::uint32_t until) {
            for (; next < until && next < unit.empty_slots.size(); ++next)
                field(GearSlot(c, next), UnfilledGear(c, unit.empty_slots[next]));
        };
        for (const auto& item : unit.equipment) {
            gaps(item.slot);
            if (next == item.slot) ++next;
            auto name = !item.name.empty() ? item.name : !item.id.empty() ? "#" + item.id : "#" + item.instance;
            field(GearSlot(c, item.slot), name == "#" ? UnfilledGear(c, false) : name);
            if (item.rarity) field(T(c, "build.rarity", "Rarity"), std::to_string(item.rarity));
            field(T(c, "build.level", "Level"), GearValue(c, item.level, item.inferred_level));
            field(T(c, "build.rank", "Ascension rank"), item.rank);
            field(GearGrade(c, item.slot), GearValue(c, item.grade, item.inferred_grade));
            field(T(c, "build.main_attributes", "Main attributes"), GearSource(c, item));
            BuildAttributes(c, item.main);
            if (!item.bonus.empty()) field(T(c, "build.bonus_attributes", "Bonus attributes"), " ");
            BuildAttributes(c, item.bonus);
        }
        gaps(6);
        c.ui->end_table(c.ui->user);
    }
    for (const auto& item : unit.equipment)
        if (!item.skills.empty()) BuildSkills(c, T(c, "build.essence_skills", "Soul Essence skills"), item.skills);
    SetBonus(c, "build", unit);
}

void GeneGrid(Context& c, const std::string& table, const damage_stats::BuildUnit& pet) {
    if (pet.genes.empty() || !Table(c, table + "-genes", 2)) return;
    std::array<const damage_stats::BuildSkill*, 8> cells{};
    for (const auto& gene : pet.genes)
        if (gene.position && gene.position <= cells.size()) cells[gene.position - 1] = &gene;
    auto unplaced = pet.genes.begin();
    for (std::size_t i{}; i < cells.size(); ++i) {
        if (i % 2 == 0) c.ui->table_next_row(c.ui->user);
        const auto* entry = cells[i];
        if (!entry) {
            while (unplaced != pet.genes.end() && unplaced->position) ++unplaced;
            if (unplaced != pet.genes.end()) entry = &*unplaced++;
        }
        if (!entry) { Cell(c, "-"); continue; }
        auto label = SkillName(*entry);
        if (entry->rarity) label = "   " + label;
        if (!entry->level.empty()) label += "  " + T(c, "build.level", "Level") + " " + entry->level;
        Cell(c, label);
        RarityMark(c, entry->rarity);
    }
    c.ui->end_table(c.ui->user);
}

void EquipmentStrip(Context& c, const std::string& table, const damage_stats::BuildUnit& hero) {
    if (!Table(c, table + "-gear", 6)) return;
    c.ui->table_next_row(c.ui->user);
    const damage_stats::BuildGear* selected{};
    for (std::uint32_t i{}; i < 6; ++i) {
        const auto slot = std::pair{hero.slot, i};
        const auto found = std::find_if(hero.equipment.begin(), hero.equipment.end(),
            [i](const auto& item) { return item.slot == i; });
        c.ui->table_next_column(c.ui->user);
        auto title = GearSlot(c, i) + "###" + table + "-slot-" + std::to_string(i);
        if (c.ui->button_enabled(c.ui->user, StringView(title), 0, 0, found != hero.equipment.end())) {
            if (c.selectedGear == slot) c.selectedGear.reset();
            else c.selectedGear = slot;
        }
        if (found == hero.equipment.end()) { Text(c, UnfilledGear(c, hero.empty_slots[i])); continue; }
        if (c.selectedGear == slot) selected = &*found;
        const auto& item = *found;
        if (!i) c.icons.Draw(c.textures, "essence", item.id, 56);
        if (!item.name.empty()) Text(c, item.name);
        else if (!item.id.empty()) Text(c, "#" + item.id);
        else if (!item.instance.empty()) Text(c, "#" + item.instance);
        else if (item.main.empty()) Text(c, UnfilledGear(c, false));
        if (!item.level.empty()) Text(c, T(c, "build.level", "Level") + " " + GearValue(c, item.level, item.inferred_level));
        if (!item.main.empty()) Text(c, GearSource(c, item));
        unsigned shown{};
        for (const auto* group : {&item.main, &item.bonus}) {
            for (const auto& attr : *group) {
                if (shown == 2) break;
                Text(c, AttributeName(c, attr.id) + "  " + Number(attr.percent ? attr.value * 100 : attr.value) +
                    (attr.percent ? "%" : ""));
                ++shown;
            }
        }
    }
    c.ui->end_table(c.ui->user);
    if (!c.selectedGear || c.selectedGear->first != hero.slot) return;
    // A later column can close or change the selection during the same frame.
    if (!selected || selected->slot != c.selectedGear->second) return;
    Text(c, GearSlot(c, selected->slot) + "  " + selected->name + "  " + selected->id);
    if (!selected->rank.empty()) Text(c, T(c, "build.rank", "Ascension rank") + " " + selected->rank);
    if (!selected->grade.empty())
        Text(c, GearGrade(c, selected->slot) + " " + GearValue(c, selected->grade, selected->inferred_grade));
    BuildSkills(c, T(c, "build.essence_skills", "Soul Essence skills"), selected->skills);
    if ((selected->main.empty() && selected->bonus.empty()) || !Table(c, table + "-gear-detail", 2)) return;
    if (!selected->main.empty()) {
        Header(c, {{"build.main_attributes", "Main attributes"}, {"build.value", "Value"}});
        BuildAttributes(c, selected->main);
    }
    if (!selected->bonus.empty()) {
        Header(c, {{"build.bonus_attributes", "Bonus attributes"}, {"build.value", "Value"}});
        BuildAttributes(c, selected->bonus);
    }
    c.ui->end_table(c.ui->user);
}

std::vector<damage_stats::Readout> UnitReadouts(Context& c, const damage_stats::BuildUnit& unit,
        std::vector<std::pair<std::size_t,std::string>>* groups=nullptr) {
    std::vector<damage_stats::Readout> fields;
    if (!unit.observed_attributes.empty()) {
        const auto value = [&](std::string_view key) -> std::optional<std::int64_t> {
            for (const auto& [name,n] : unit.observed_attributes) if (name==key) return n;
            return {};
        };
        const auto gauge = [&](std::string label, const char* current, const char* maximum) {
            const auto n=value(current), limit=value(maximum);
            if (!n && !limit) return;
            auto text=n ? std::to_string(*n) : std::string("–");
            if (limit) text+=" / "+std::to_string(*limit);
            fields.push_back({std::move(label),std::move(text),n && limit && *limit>0 ?
                              std::clamp(double(*n)/double(*limit),0.,1.) : -1.});
        };
        gauge(AttributeName(c,5),"hp","max_hp");
        gauge(T(c,"report.sp","Energy"),"sp","max_sp");
        using damage_stats::StatGroup;
        auto current=StatGroup::Base;
        if (groups) groups->emplace_back(0,T(c,"snapshot.base","Combat attributes"));
        for (const auto& stat:damage_stats::combatFields) {
            const auto n=value(stat.key);
            const auto old=stat.labelId==7 && !n ? value("crit_bp") : std::nullopt;
            if (!n && !old) continue;
            if (groups && stat.group!=current) {
                current=stat.group;
                auto label=current==StatGroup::Advanced ? T(c,"snapshot.advanced","Break, penetration and cooldowns") :
                    current==StatGroup::Recovery ? T(c,"snapshot.recovery","Healing and energy") :
                    T(c,"snapshot.elements","Elemental damage bonuses");
                if (groups->back().first==fields.size()) groups->back().second=std::move(label);
                else groups->emplace_back(fields.size(),std::move(label));
            }
            // Version 0.3.0 stored CRI with an extra factor of 10,000.
            auto formatted=old ? Number(double(*old)/1000000.)+"%" :
                stat.ratio ? Number(double(*n)/100.)+"%" : std::to_string(*n);
            fields.push_back({AttributeName(c,stat.labelId),std::move(formatted)});
        }
        if (groups && fields.empty()) groups->clear();
    } else {
        for (const auto& a : unit.attributes) {
            if (a.raw) continue;
            if (groups && fields.empty()) groups->emplace_back(0,unit.combined_attributes ?
                T(c,"build.combined","Combined attributes") : T(c,"build.total_attributes","Total attributes"));
            fields.push_back({AttributeName(c,a.id),Number(a.percent ? a.value*100 : a.value)+(a.percent?"%":"")});
        }
    }
    return fields;
}

std::string Grouped(std::uint64_t n);

std::string CardOwner(const damage_stats::Encounter& e, const damage_stats::Build& b) {
    // Equal nicknames are legal. Only add an ordinal when the actual names collide.
    int matches{}, ordinal{};
    for (const auto& [id,name] : e.participant_names) if (name==b.player) {
        ++matches;
        if (id==b.player_id) ordinal=matches;
    }
    return matches>1 && ordinal ? b.player+"  ·  "+std::to_string(ordinal) : b.player;
}

void PopulateUnitCard(Context& c, const damage_stats::Encounter& e, const damage_stats::Build& b,
                      const damage_stats::BuildUnit& unit, damage_stats::SheetRow& out) {
    out.companion=unit.companion;
    out.badge=unit.companion ? T(c,"build.companion","Kibo") : T(c,"build.hero","Hero");
    const auto portrait=c.icons.Portrait(unit.companion,unit.PortraitId());
    out.portrait.assign(portrait.begin(),portrait.end());
    out.subtitle=CardOwner(e,b);
    if (!unit.elements.empty()) out.subtitle+="  ·  "+BuildElements(c,unit);
    if (unit.rarity) out.subtitle+="  ·  "+std::to_string(unit.rarity)+"★";
    if (!unit.level.empty()) out.secondary=T(c,"build.level","Level")+" "+unit.level;
    auto& cells=out.readouts;
    cells=UnitReadouts(c,unit,&out.groups);
    if (cells.empty()) out.note=T(c,"report.no_stats","No unit attributes recorded for this fight");

    const auto section=[&](std::string name,auto fill) {
        const auto start=cells.size();
        fill();
        if (cells.size()!=start) out.groups.emplace_back(start,std::move(name));
    };
    const auto field=[&](std::string name,std::string value) {
        if (!value.empty()) cells.push_back({std::move(name),std::move(value)});
    };
    const auto attributes=[&](const auto& stats) {
        for (const auto& a:stats) {
            if (a.raw) continue;
            field(AttributeName(c,a.id),Number(a.percent ? a.value*100 : a.value)+(a.percent?"%":""));
        }
    };
    const auto skills=[&](const auto& entries) {
        for (const auto& item:entries) {
            auto value=item.level.empty() ? std::string{} : T(c,"build.level","Level")+" "+item.level;
            if (item.rarity) value+="  "+std::to_string(item.rarity)+"★";
            if (value.empty()) field(T(c,"column.skill","Skill"),SkillName(item));
            else field(SkillName(item),std::move(value));
        }
    };
    section(T(c,"snapshot.progress","Progression"),[&] {
        field(T(c,"build.rank","Ascension rank"),unit.rank);
        field(T(c,"build.attunement","Attunement"),unit.attunement);
        for (const auto& gift:unit.gifts) if (gift!="0") field(T(c,"build.gifts","Star Gifts"),gift);
        for (const auto& talent:unit.talents) if (talent!="0") field(T(c,"build.talents","Innate talents"),talent);
    });
    if (!unit.skills.empty()) section(T(c,"build.skills","Skills"),[&]{skills(unit.skills);});
    if (!unit.genes.empty()) section(T(c,"build.genes","Genes"),[&]{skills(unit.genes);});
    for (const auto& item:unit.equipment) {
        auto name=GearSlot(c,item.slot);
        if (!item.name.empty()) name+="  ·  "+item.name;
        if (!item.main.empty()) name+="  ·  "+GearSource(c,item);
        section(std::move(name),[&] {
            field(T(c,"build.level","Level"),GearValue(c,item.level,item.inferred_level));
            field(T(c,"build.rank","Ascension rank"),item.rank);
            field(GearGrade(c,item.slot),GearValue(c,item.grade,item.inferred_grade));
            if (item.rarity) field(T(c,"build.rarity","Rarity"),std::to_string(item.rarity)+"★");
            attributes(item.main);
            skills(item.skills);
        });
        if (!item.bonus.empty()) section(GearSlot(c,item.slot)+"  ·  "+T(c,"build.bonus_attributes","Bonus attributes"),
            [&]{attributes(item.bonus);});
    }
    if (!unit.set_bonus.empty()) section(T(c,"build.set_bonus","Set bonus"),[&]{attributes(unit.set_bonus);});
    if (unit.combat) {
        const auto& combat=*unit.combat;
        section(T(c,"snapshot.results","Battle contribution"),[&] {
            field(c.labels.damage,Grouped(combat.damage));
            field(c.labels.hits,Grouped(combat.hits));
            field(T(c,"snapshot.skill_count","Distinct skills"),Grouped(combat.skills));
            field(T(c,"snapshot.effect_count","Distinct effects"),Grouped(combat.buffs));
            if (combat.actions) field(T(c,"actions.executions","Executions"),Grouped(combat.actions));
            if (e.damage) field(c.labels.share,Number(100.*combat.damage/e.damage)+"%");
            if (e.seconds && *e.seconds>0) field(c.labels.dps,Number(combat.damage / *e.seconds));
        });
        section(T(c,"snapshot.skills","Combat skills and damage"),[&] {
            std::map<std::string_view,std::size_t> byName;
            for (auto i:combat.action_indices) ++byName[e.actions[i].skill];
            for (auto i:combat.action_indices) {
                const auto& a=e.actions[i];
                auto label=a.skill.empty()?a.skill_id:a.skill;
                if (!a.skill.empty() && byName[a.skill]>1) {
                    if (a.first_cast) label+="  ·  "+Number(*a.first_cast)+" s";
                    else label+="  ·  #"+a.skill_id;
                }
                field(std::move(label),Grouped(a.damage)+"   ·   "+c.labels.hits+" "+Grouped(a.hits));
            }
        });
        section(T(c,"snapshot.effects","Effects received and uptime"),[&] {
            for (auto i:combat.buff_indices) {
                const auto& effect=e.buffs[i];
                auto name=effect.name.empty()?BuffName(c,effect.id):effect.name;
                if (!effect.source.empty() && effect.source_id!=effect.target_id) {
                    const auto from=e.participant_names.find(effect.source_player_id);
                    if (from!=e.participant_names.end() && from->first!=b.player_id)
                        name+="  ·  "+from->second;
                    name+="  ·  "+effect.source;
                }
                field(std::move(name),Number(effect.percent)+"%   ·   "+Number(effect.seconds)+" s");
            }
        });
    }
}

void Builds(Context& c, const damage_stats::Encounter& e, bool overview = false) {
    if (e.builds.empty()) {
        Text(c,T(c,"report.no_stats","No unit attributes recorded for this fight"));
        return;
    }
    auto& view = c.buildWindow;
    if (!overview && !e.roster_cards.empty()) {
        if (c.snapshotHistory) {
            if (Button(c,"snapshot.back","Back to full roster")) c.snapshotHistory=false;
        } else if (Button(c,"snapshot.history","Browse snapshots by time")) c.snapshotHistory=true;
    }
    const bool roster=(overview || !c.snapshotHistory) && !e.roster_cards.empty();
    const double begin=roster ? 0. : c.timeline_from, end=roster ? 0. : c.timeline_to;
    if (view.from != begin || view.to != end) {
        view.Select(e.builds, begin, end);
        DiscardSheet(c,c.sheets[8]);
        c.selectedGear.reset();
    }
    if (view.players.empty()) {
        Text(c, T(c, "build.no_snapshot", "No snapshot in this time range"));
        return;
    }
    const auto previousBuild = view.Current();
    if (roster && ReportSection(c,e,10,true)) {
        const auto start=c.sheets[10].work->sheet.offset;
        const auto count=std::min<std::size_t>(kPartyUnits,e.roster_cards.size()-start);
        bool drawn=true;
        for (unsigned chunk=0; chunk*kCardsPerSheet<count; ++chunk)
            if (!ReportSection(c,e,8,true,chunk)) drawn=false;
        if (drawn) return;
    }
    if (view.players.size() > 1 && Table(c, "build-players", static_cast<int>((std::min)(view.players.size(), std::size_t{3})))) {
        for (std::size_t i = 0; i < view.players.size(); ++i) {
            if (i % 3 == 0) c.ui->table_next_row(c.ui->user);
            c.ui->table_next_column(c.ui->user);
            const auto& latest = e.builds[view.players[i].changes.back()];
            const auto label = CardOwner(e,latest) + "###build-player-" + std::to_string(i);
            if (c.ui->button_enabled(c.ui->user, StringView(label), 0, 0, i != view.selected)) {
                view.selected = i;
                c.selectedGear.reset();
            }
        }
        c.ui->end_table(c.ui->user);
    }
    auto& player = view.players[view.selected];
    if (player.changes.size() > 1) {
        const auto previous = player.cursor;
        const auto latest = player.changes.size() - 1;
        if (Button(c, "build.previous", "Previous snapshot", player.cursor > 0)) --player.cursor;
        c.ui->same_line(c.ui->user, 0, -1);
        if (Button(c, "build.next", "Next snapshot", player.cursor < latest)) ++player.cursor;
        c.ui->same_line(c.ui->user, 0, -1);
        if (Button(c, "build.latest", "Latest snapshot", player.cursor < latest)) player.cursor = latest;
        if (previous != player.cursor) c.selectedGear.reset();
    }
    if (!overview && previousBuild != view.Current()) {
        DiscardSheet(c,c.sheets[8]);
        c.sheets[8].page = 0;
    }
    const auto& row = e.builds[view.Current()];
    const bool chart = !roster && ReportSection(c,e,8,false);
    if (chart && row.observed_units) return;
    Text(c, row.player + "    " + (row.seconds ? Time(row.seconds)+" s" : T(c,"build.seen","Observed units")));
    if (row.observed_units) {
        if (Table(c,"observed-build-units",3)) {
            Header(c, {{"build.seen","Observed units"},{"column.source","Source"},{"build.level","Level"}});
            for (const auto& unit : row.units) {
                c.ui->table_next_row(c.ui->user);
                Cell(c,unit.companion ? T(c,"build.companion","Kibo") : T(c,"build.hero","Hero"));
                c.ui->table_next_column(c.ui->user);
                if (c.icons.Draw(c.textures,unit.companion ? "kibo" : "hero",unit.PortraitId(),24))
                    c.ui->same_line(c.ui->user,0,6);
                Text(c,unit.name.empty() ? "#" + unit.config_id : unit.name);
                Cell(c,unit.level.empty() ? T(c,"build.not_captured","Not recorded") : unit.level);
            }
            c.ui->end_table(c.ui->user);
        }
        for (const auto& unit:row.units) {
            const auto fields=UnitReadouts(c,unit);
            if (fields.empty()) continue;
            Text(c,unit.name);
            if (!Table(c,"observed-attributes-"+std::to_string(&unit-row.units.data()),2)) continue;
            for (const auto& field:fields) {
                c.ui->table_next_row(c.ui->user);
                Cell(c,field.label);
                ShareCell(c,field.value,field.fraction,0xff79aa1e);
            }
            c.ui->end_table(c.ui->user);
        }
        if (std::none_of(row.units.begin(),row.units.end(),[](const auto& unit) {
                return !unit.observed_attributes.empty();
            })) Text(c,T(c,"report.no_stats","No unit attributes recorded for this fight"));
        return;
    }
    if (Button(c, "build.pair", "Team overview / unit details")) c.paired = !c.paired;
    if (c.paired) {
        for (std::size_t slot = 0; slot < 3; ++slot) {
            const auto table = "pair-" + std::to_string(slot);
            const damage_stats::BuildUnit* hero{};
            if (std::none_of(row.units.begin(), row.units.end(), [slot](const auto& u) { return u.slot == slot; })) continue;
            if (!Table(c, table, 2)) continue;
            c.ui->table_next_row(c.ui->user);
            for (bool pet : {false, true}) {
                c.ui->table_next_column(c.ui->user);
                const auto it = std::find_if(row.units.begin(), row.units.end(), [&](const auto& u) {
                    return u.slot == slot && u.companion == pet;
                });
                if (it == row.units.end()) continue;
                if (!pet) hero = &*it;
                if (c.icons.Draw(c.textures, pet ? "kibo" : "hero", it->PortraitId(), 68)) {
                    RarityMark(c, it->rarity, true);
                    c.ui->same_line(c.ui->user, 0, 8);
                }
                auto title = UnitSlot(c, slot, pet) + "  " + it->name;
                if (!it->elements.empty()) title += "  " + BuildElements(c, *it);
                if (!it->level.empty()) title += "  " + T(c, "build.level", "Level") + " " + it->level;
                if (!it->rank.empty()) title += "  " + T(c, "build.rank", "Ascension rank") + " " + it->rank;
                Text(c, title);
                const int columns = pet ? 3 : 4;
                if (!it->attributes.empty() && Table(c, table + (pet ? "-pet" : "-hero"), columns)) {
                    std::size_t column{};
                    for (const auto& attr : it->attributes) {
                        if (!(column++ % columns)) c.ui->table_next_row(c.ui->user);
                        Cell(c, AttributeName(c, attr.id) + "\n" + Number(attr.percent ? attr.value * 100 : attr.value)
                            + (attr.percent ? "%" : ""));
                    }
                    c.ui->end_table(c.ui->user);
                }
                if (pet) GeneGrid(c, table, *it);
            }
            c.ui->end_table(c.ui->user);
            if (hero) {
                EquipmentStrip(c, table, *hero);
                SetBonus(c, table, *hero);
            }
        }
        return;
    }
    if (!c.ui->begin_tab_bar(c.ui->user, StringView("damage-build-units"), 0)) return;
    for (const auto& unit : row.units) {
        auto label = UnitSlot(c, unit.slot, unit.companion);
        if (!unit.name.empty()) label += " · " + unit.name;
        else if (!unit.config_id.empty()) label += " · #" + unit.config_id;
        label += "###damage-build-unit-" + std::to_string(unit.slot * 2 + unit.companion);
        if (c.ui->begin_tab_item(c.ui->user, StringView(label), nullptr, 0, 1)) {
            BuildCard(c, unit);
            c.ui->end_tab_item(c.ui->user);
        }
    }
    if (c.ui->begin_tab_item(c.ui->user, StringView(T(c, "build.raw", "Raw snapshot")), nullptr, 0, 1)) {
        c.ui->text_wrapped(c.ui->user, StringView(row.data));
        c.ui->end_tab_item(c.ui->user);
    }
    c.ui->end_tab_bar(c.ui->user);
}

void CompareTimeline(Context& c, const damage_stats::Encounter& current, const Document& document) {
    const auto& other = document.encounter;
    const bool timed = current.seconds && other.seconds && !current.damage_curve.empty() && !other.damage_curve.empty();
    using damage_stats::TimeAnchor;
    const auto button = [&](TimeAnchor anchor, std::string_view key, std::string_view label) {
        if (Button(c, key, label, c.compare_anchor != anchor)) {
            c.compare_anchor = anchor;
            ReleaseComparison(c);
        }
    };
    if (timed) {
        button(TimeAnchor::Start, "compare.anchor_start", "Align at start");
        c.ui->same_line(c.ui->user, 0, -1);
        button(TimeAnchor::FirstBreak, "compare.anchor_break", "Align at first break");
        c.ui->same_line(c.ui->user, 0, -1);
        button(TimeAnchor::Clear, "compare.anchor_clear", "Align at clear");
    }
    const bool initial = c.compare_current != &current || c.compare_other != &other;
    if (initial) {
        c.compare_offsets = {damage_stats::AnchorOffset(current.timeline, c.compare_anchor),
                             damage_stats::AnchorOffset(other.timeline, c.compare_anchor)};
    }
    const auto [left, right] = c.compare_offsets;
    const auto first = -std::max(left, right);
    const auto last = std::max(current.duration - left, other.duration - right);
    double begin = initial ? first : c.compare_start;
    double end = initial ? last : c.compare_end;
    if (timed) {
        c.ui->input_double(c.ui->user, StringView(T(c,"compare.begin","From anchor (s)")), &begin, 1, 10);
        c.ui->input_double(c.ui->user, StringView(T(c,"compare.end","Until anchor (s)")), &end, 1, 10);
        if (Button(c, "timeline.reset", "Full range", begin != first || end != last)) {
            begin = first;
            end = last;
        }
        if (c.timeline_from || c.timeline_to) {
            c.ui->same_line(c.ui->user, 0, -1);
            if (Button(c,"compare.selection","Use timeline selection")) {
                begin = c.timeline_from - left;
                end = (c.timeline_to ? std::min(c.timeline_to, current.duration) : current.duration) - left;
            }
        }
        begin = std::isfinite(begin) ? std::clamp(begin, first, last) : first;
        end = std::isfinite(end) ? std::clamp(end, first, last) : last;
        if (end <= begin) {
            begin = initial ? first : c.compare_start;
            end = initial ? last : c.compare_end;
        }
    }
    if (initial || c.compare_start != begin || c.compare_end != end) {
        ReleaseComparison(c);
        c.compare_current = &current;
        c.compare_other = &other;
        c.compare_page = c.sheets[9].page = 0;
        DiscardSheet(c,c.sheets[9]);
        c.compare_start = begin;
        c.compare_end = end;
        std::optional<std::pair<double,double>> range;
        if (timed && (begin != first || end != last)) range.emplace(begin, end);
        c.compare_results = damage_stats::Compare(current, other, c.compare_anchor, range);
        if (timed && c.textures) {
            damage_stats::HitBins a{begin + left, end + left}, b{begin + right, end + right};
            for (const auto& hit : current.timeline) a.Add(hit);
            for (const auto& hit : other.timeline) b.Add(hit);
            const auto peak = std::max(*std::max_element(a.damage.begin(), a.damage.end()),
                                       *std::max_element(b.damage.begin(), b.damage.end()));
            const auto request = [&](const damage_stats::HitBins& bins, auto& graph) {
                auto pixels = damage_stats::MakeTimelineGraph(bins.damage, {}, {}, end - begin,
                    0, end - begin, -begin, peak);
                RequestTimelineTexture(c, pixels, damage_stats::kTimelineHeight, graph);
            };
            request(a, c.compare_graphs[0]);
            request(b, c.compare_graphs[1]);
        }
    }
    float width = 640, height{};
    if (c.ui->get_window_size) c.ui->get_window_size(c.ui->user, &width, &height);
    width = std::clamp(width - 40, 150.0f, 960.0f);
    if (timed) {
        const auto a = Number(begin), b = Number(end);
        Text(c, c.text.Format("compare.time_range", "{0} to {1} s", std::array<std::string_view, 2>{a, b}));
    }
    Text(c, c.history[c.selected]->name);
    if (c.compare_graphs[0].id)
        c.textures->draw(c.textures->user, c.compare_graphs[0], width, damage_stats::kTimelineHeight, 0xffffffff);
    Text(c, document.name);
    if (c.compare_graphs[1].id)
        c.textures->draw(c.textures->user, c.compare_graphs[1], width, damage_stats::kTimelineHeight, 0xffffffff);
}

void Comparison(Context& c, const damage_stats::Encounter& current) {
    if (c.history.size() < 2) {
        Text(c, T(c, "compare.need_two", "Open a second encounter from history to compare"));
        return;
    }
    if (c.ui->checkbox(c.ui->user, StringView(T(c, "compare.enable", "Compare encounter")), &c.compare) && !c.compare)
        ReleaseComparison(c);
    if (!c.compare) return;
    if (c.comparison == c.selected || c.comparison >= c.history.size())
        c.comparison = c.selected ? c.selected - 1 : 1;
    const auto previous = c.comparison == c.selected + 1 ? 2u : 1u;
    if (Button(c, "compare.previous", "Earlier encounter", c.comparison >= previous)) c.comparison -= previous;
    c.ui->same_line(c.ui->user, 0, -1);
    const auto next = c.comparison + 1 == c.selected ? 2u : 1u;
    if (Button(c, "compare.next", "Later encounter", c.comparison + next < c.history.size())) c.comparison += next;
    CompareTimeline(c, current, *c.history[c.comparison]);
    const auto& result = c.compare_results;
    if (ReportSection(c,current,9)) return;
    const auto [first, last] = Page(c, c.compare_page, result.rows.size(), "comparison");
    if (!Table(c, "damage-comparison", 5)) return;
    Header(c, {{"column.player", "Player"}, {"compare.current", "Current damage"},
               {"compare.other", "Compared damage"}, {"compare.change", "Damage change"}, {"compare.dps", "DPS change"}});
    for (auto i = first; i < last; ++i) {
        const auto& row = result.rows[i];
        const bool both = row.current && row.other;
        c.ui->table_next_row(c.ui->user);
        Cell(c, row.name);
        Cell(c, row.current ? std::to_string(*row.current) : "-");
        Cell(c, row.other ? std::to_string(*row.other) : "-");
        Cell(c, both ? Number(static_cast<double>(*row.current) - static_cast<double>(*row.other)) : "-");
        Cell(c, both && result.current_seconds > 0 && result.other_seconds > 0 ?
            Number(static_cast<double>(*row.current) / result.current_seconds -
                   static_cast<double>(*row.other) / result.other_seconds) : "-");
    }
    c.ui->end_table(c.ui->user);
}

// Workers rasterize immutable pages. The render callback only submits changed
// textures and a clipped accent layer to the window.
void CABBIRD_CALL PaintSheet(void* raw, CabbirdGenerationHandleV1) noexcept {
    auto job = static_cast<SheetView*>(raw)->pending.exchange({});
    if (!job) return;
    try { job->png = damage_stats::SheetPng(job->sheet); }
    catch (...) { job->png.clear(); }
    job->ready.store(true);
}

std::string Grouped(std::uint64_t n) {
    auto value = std::to_string(n);
    for (auto i = value.size(); i > 3; i -= 3) value.insert(i - 3, ",");
    return value;
}

std::string ActorLine(const std::string& player, const std::string& source, const std::string& target) {
    auto text = player;
    if (!source.empty() && source != player) text += (text.empty() ? "" : "  /  ") + source;
    if (!target.empty()) text += (text.empty() ? "" : "  →  ") + target;
    return text;
}

std::optional<std::size_t> AnimateSheet(Context& c, SheetView& view, float scale) {
    const auto& model = view.work->sheet;
    const auto now = std::chrono::steady_clock::now();
    if (view.started == std::chrono::steady_clock::time_point{}) view.started = now;
    const auto elapsed = std::chrono::duration<float>(now - view.started).count();
    ChartSurface layer(*c.ui,scale);
    if (!layer.Available()) return {};
    const float left = float(model.TrackLeft()), right = float(model.TrackRight());
    std::optional<std::size_t> clicked;
    using damage_stats::SheetChart;
    for (std::size_t i = 0; i < model.rows.size(); ++i) {
        const auto& row = model.rows[i];
        const float top = float(model.RowTop(i));
        const float y = top + float(model.TrackY());
        const bool hover = layer.hover && layer.y >= top && layer.y < top + model.RowHeight(i) &&
                           layer.x >= 22 && layer.x < model.Width() - 22;
        if (hover) {
            layer.Line(26,top+12,26,top+model.RowHeight(i)-12,0xffe37100,4);
            if (layer.pressed) clicked = model.offset + i;
        }
        const float pace = std::clamp((elapsed - .043f*float(i)) / .68f, 0.f, 1.f);
        const float t = 1 - (1-pace)*(1-pace)*(1-pace);
        if (t == 1 && !hover) continue;
        const float pitch=float(model.ReadoutPitch());
        for (std::size_t j=0;j<row.readouts.size();++j) {
            const auto f=row.readouts[j].fraction;
            if (f<=0) continue;
            auto [x,cy]=model.ReadoutPos(i,j);
            cy+=top;
            const auto edge=x+(pitch-28)*float(f);
            if (t<1.f) layer.Line(x+(edge-x)*t,cy,edge,cy,0xffebdfd8,3.f);
            if (hover) layer.Dot(edge,cy,3.f,0xffe88220);
        }
        const auto at = [&](double u) { return left + (right-left)*float(std::clamp(u,0.,1.)); };
        const auto highlight = [&](float begin, float end, float cy, unsigned ink) {
            const auto x = begin + (end-begin)*t;
            if (x < end) layer.Line(x,cy,end,cy,0xf5f7f4f1,10.f);
            layer.Dot(x,cy,5.5f,0xeeffffff);
            layer.Dot(x,cy,3.7f,ink);
            if (hover) layer.Ring(x,cy,7.f+ChartSurface::Phase(1.3)*4.f,0x65c78727,1.6f);
        };
        if (row.chart == SheetChart::Moment) {
            if (row.first >= 0) layer.Ring(at(row.first),y,6.f+9.f*(hover?ChartSurface::Phase(1.5):t),0x96d65168,1.6f);
        } else if (row.chart == SheetChart::Compare) {
            if (row.first>0) highlight(left,at(row.first),y-7,0xffe37100);
            if (row.second>0) highlight(left,at(row.second),y+7,0xffd65168);
        } else if (row.chart == SheetChart::Interval) {
            if (row.second > row.first) highlight(at(row.first),at(row.second),y,0xff6b8600);
        } else {
            const auto end = row.chart == SheetChart::Split ? row.second : row.first;
            if (end>0) highlight(left,at(end),y,0xffe37100);
        }
    }
    layer.Paint();
    return clicked;
}

const damage_stats::Timeline* BuffStart(const damage_stats::Encounter& e, const damage_stats::BuffRange& band) {
    if (band.group>=e.buffs.size()) return nullptr;
    const auto& effect=e.buffs[band.group];
    auto it=std::lower_bound(e.timeline.begin(),e.timeline.end(),band.from,
        [](const auto& event,double time) { return event.seconds && *event.seconds<time; });
    for (;it!=e.timeline.end() && it->seconds==band.from;++it) {
        if ((it->kind=="buff" || it->kind=="buff_baseline") && it->skill_id==band.buff_id &&
            it->target_id==band.target_id && it->source_id==effect.source_id &&
            it->operation!=damage_stats::BuffOp::Remove &&
            (!it->stacks || *it->stacks==band.stacks)) return &*it;
    }
    return nullptr;
}

bool ReportSection(Context& c, const damage_stats::Encounter& e, unsigned index, bool overview, unsigned chunk) {
    if (!c.textures || !c.scheduler || !c.scheduler->schedule) return false;
    using damage_stats::SheetChart;
    static constexpr std::array tabs{"tab.players","tab.details","tab.timeline","tab.actions","tab.buffs",
        "timeline.ranges","tab.log","tab.official","tab.builds","tab.compare","snapshot.roster"};
    auto& view = chunk ? c.moreUnits[chunk-1] : c.sheets[index];
    const auto& buffs = !overview && (c.timeline_from>0 || (c.timeline_to && c.timeline_to<e.duration) ||
        !c.scope.target.empty() || c.buff_filter.selected) ? c.selected_buffs : e.buffs;
    const bool playerOnly = !overview && c.player.has_value();
    std::size_t unitCount{};
    if (index==8) {
        if (overview) unitCount=e.roster_cards.size();
        else unitCount=std::max<std::size_t>(1,e.builds[c.buildWindow.Current()].units.size());
    }
    const std::array counts{e.players.size(),playerOnly ? c.filtered_details.size() : e.details.size(),
        overview ? e.timeline.size() : c.timeline_events.size(),
        overview ? e.actions.size() : c.filtered_actions.size(),buffs.size(),
        overview ? e.buff_ranges.size() : c.timeline_ranges.size(),
        overview ? e.timeline.size()+e.notices.size() : c.events.size(),
        e.settlements.size(),unitCount,c.compare_results.rows.size(),e.roster_cards.size()};
    const auto count = counts[index];
    if (!count) return false;
    const auto eventAt = [&](std::size_t i) -> const damage_stats::Timeline& {
        if (overview) return index==6 && !e.notices.empty() ? *c.orderedLog[i] : e.timeline[i];
        return *(index == 6 ? c.events : c.timeline_events)[i];
    };
    const auto& key = tabs[index];
    const auto actionAt = [&](std::size_t i) -> const damage_stats::Action& { return overview ? e.actions[i] : *c.filtered_actions[i]; };
    const auto intervalAt = [&](std::size_t i) -> const damage_stats::BuffRange& {
        return overview ? e.buff_ranges[i] : *c.timeline_ranges[i];
    };
    const bool continuous=index==8 && overview;
    const auto perPage = index==10 ? kPartyUnits : index==8 ? kCardsPerSheet : overview ? 5u : 8u;
    if (view.overview != overview) {
        DiscardSheet(c,view);
        view.overview = overview;
        view.page = overview ? view.overviewPage : 0;
    }
    if (!overview && view.jumpRow) {
        view.page = *view.jumpRow / perPage;
        view.jumpRow.reset();
    }
    if (continuous) view.page=c.sheets[10].work->sheet.offset/kCardsPerSheet+chunk;
    view.page = (std::min)(view.page, (count-1)/perPage);
    const auto first = view.page*perPage, last = (std::min)(count, first+perPage);
    float width = 1140, height{};
    if (c.ui->get_window_size) c.ui->get_window_size(c.ui->user,&width,&height);
    // A selected document is immutable. Filter changes invalidate just the
    // affected section, so a static overview formats no rows on the next frame.
    if (!view.work || view.work->sheet.offset != first || view.work->sheet.total != count ||
        view.work->sheet.compact != (width < 800)) {
        damage_stats::Sheet model;
        model.compact = width < 800;
        model.offset = first;
        model.total = count;
        model.section = index;
        const auto metric = [&](std::string_view title, const std::string& context,
                                const std::string& label, const std::string& value) {
            model.title=T(c,key,title); model.context=context; model.metricLabel=label; model.metric=value;
        };
        const auto seconds = [&](double t){return Number(t)+" s";};
        const auto share = [&](std::uint64_t n){return e.damage ? double(n)/e.damage : 0.;};
        const auto ratio = [&](double time){return e.duration > 0 ? std::clamp(time/e.duration,0.,1.) : 0.;};
        const auto pct = [&](std::uint64_t n){return e.damage ? Number(100*share(n))+"%" : std::string("–");};
        const auto opt = [](std::optional<std::uint64_t> n){return n ? Grouped(*n) : std::string("–");};
        const auto amount = Grouped(e.damage);
        const auto hits = [&](std::uint64_t n){return c.labels.hits+"  "+Grouped(n);};
        const bool scoped = !overview && ((index>=2 && index<=6) || index==8);
        const auto begin=Number(scoped ? c.timeline_from : 0.);
        const auto end=Number(scoped && c.timeline_to ? std::min(c.timeline_to,e.duration) : e.duration);
        const auto period = c.text.Format("report.range", "{0} – {1} s",std::array<std::string_view,2>{begin,end});
        switch (index) {
        case 0: metric("Players",c.labels.team,c.labels.damage,amount); break;
        case 1: metric("Damage details",c.labels.breakdown,c.labels.damage,amount); break;
        case 2: metric("Timeline",T(c,"timeline.legend","Damage / events / buff coverage"),c.labels.time,Number(e.duration)); break;
        case 3: metric("Actions",period,c.labels.skill,Grouped(count)); break;
        case 4: metric("Buff coverage",period,T(c,"column.buff","Buff"),Grouped(count)); break;
        case 5: metric("Buff intervals",period,c.labels.buffs,Grouped(count)); break;
        case 6: metric("Event log",period,T(c,"column.event","Event"),Grouped(count)); break;
        case 7: metric("Official totals",T(c,"official.observed","Observed damage"),c.labels.damage,amount); break;
        case 10: {
            const auto pets=std::count_if(e.roster_cards.begin(),e.roster_cards.end(),[&](auto pos) {
                return e.builds[pos.first].units[pos.second].companion;
            });
            model.title=T(c,"snapshot.roster","Full roster");
            model.context=c.text.Format("snapshot.counts","{0} heroes  ·  {1} Kibo",
                std::array<std::string_view,2>{std::to_string(count-pets),std::to_string(pets)});
            if (e.participant_names.size()>1) {
                const auto players=std::to_string(e.participant_names.size());
                model.context=c.text.Format("party.count","{0} players",std::array<std::string_view,1>{players})+"  ·  "+model.context;
            }
            model.metricLabel=c.labels.damage;
            model.metric=amount;
            break;
        }
        case 8: metric("Build snapshots",period,T(c,"report.units","Combat units"),Grouped(count)); break;
        case 9: metric("Comparison",T(c,"compare.current","Current damage")+"  /  "+T(c,"compare.other","Compared damage"),
            T(c,"sheet.other","Reference encounter"),c.comparison < c.history.size()?c.history[c.comparison]->meta.date:""); break;
        }
        model.rows.reserve(last-first);
        for (auto i=first;i<last;++i) {
            auto& out = model.rows.emplace_back();
            switch (index) {
            case 0: {
                const auto& p = e.players[i];
                const bool known = p.attributed && p.hero+p.pet==p.damage && p.damage;
                out={p.name.empty()?T(c,"value.unknown","Unknown"):p.name,hits(p.hits)+"   ·   "+Dps(p,e)+" DPS",
                     Grouped(p.damage),pct(p.damage),known ? T(c,"report.hero_damage","Hero damage")+" "+Grouped(p.hero)+
                     "  ·  "+T(c,"report.pet_damage","Kibo damage")+" "+Grouped(p.pet) : c.labels.damage,
                     known?SheetChart::Split:SheetChart::Share,share(known?p.hero:p.damage),share(p.damage)};
                break;
            }
            case 1: {
                const auto& r = playerOnly ? *c.filtered_details[i] : e.details[i];
                out={r.skill.empty()?r.skill_id:r.skill,ActorLine(r.player_name,r.source,r.target),Grouped(r.damage),
                    pct(r.damage),hits(r.hits)+"  ·  "+Dps(r,e)+" DPS",SheetChart::Share,share(r.damage)};
                break;
            }
            case 2: case 6: {
                const auto& r=eventAt(i);
                auto label = EventTitle(c,r);
                out={label.empty()?Kind(c,r.kind):label,ActorLine(r.player_name,r.source,r.target),opt(r.amount),
                    r.seconds?seconds(*r.seconds):"–",Kind(c,r.kind),SheetChart::Moment,r.seconds?ratio(*r.seconds):-1.};
                if (r.cast_end && r.seconds) {
                    out.chart=SheetChart::Interval;
                    out.second=ratio(*r.cast_end);
                    out.value=seconds(*r.cast_end-*r.seconds);
                    out.secondary=Number(*r.seconds)+" – "+seconds(*r.cast_end);
                    if (r.sampled) out.note=T(c,"actions.observed_span","Observed cast duration");
                }
                break;
            }
            case 3: {
                const auto& a=actionAt(i);
                auto stats = T(c,"actions.executions","Executions")+" "+ExecutionCount(c,a);
                out={a.skill.empty()?a.skill_id:a.skill,ActorLine(a.player_name,a.source,{}),Grouped(a.damage),pct(a.damage),
                    std::move(stats),
                    SheetChart::Share,share(a.damage)};
                out.readouts={{T(c,"actions.first_cast","First cast"),a.first_cast?seconds(*a.first_cast):"–"},
                    {T(c,"actions.last_cast","Last cast"),a.last_cast?seconds(*a.last_cast):"–"},
                    {T(c,"actions.mean_interval","Mean interval (s)"),Time(a.mean_interval)},
                    {a.sampled?T(c,"actions.sample_damage","Damage per sampled cast"):T(c,"actions.per_execution","Damage per linked execution"),
                        Time(a.damage_per_execution)},
                    {T(c,"actions.on_field","On-field damage"),Grouped(a.on_field)},
                    {T(c,"actions.off_field","Off-field damage"),Grouped(a.off_field)},
                    {T(c,"actions.unknown_field","Unknown field status"),Grouped(a.unknown_field)},
                    {c.labels.hits,Grouped(a.hits)}};
                break;
            }
            case 4: {
                const auto& b=buffs[i];
                out={b.name.empty()?BuffName(c,b.id):b.name,ActorLine(b.player,b.source,b.target),Number(b.percent)+"%",
                    seconds(b.seconds),T(c,"column.stacks","Peak stacks")+" "+Grouped(b.stacks)+"  ·  "+BuffBoundary(c,b),
                    SheetChart::Share,std::clamp(b.percent/100,0.,1.)};
                out.readouts={{T(c,"column.damage","Damage"),Grouped(b.dealt)},
                    {T(c,"column.damage_taken","Damage taken"),Grouped(b.taken)},
                    {T(c,"column.target","Target"),b.target},
                    {T(c,"column.source","Source"),b.source}};
                break;
            }
            case 5: {
                const auto& b=intervalAt(i);
                out={BuffName(c,b.buff_id),ActorLine({},e.BuffActor(b,true),e.BuffActor(b,false)),seconds(b.to-b.from),
                    Number(b.from)+" – "+seconds(b.to),BuffBoundary(c,b),SheetChart::Interval,ratio(b.from),ratio(b.to),
                    b.start_unknown,b.end_unknown};
                break;
            }
            case 7: {
                const auto& r=e.settlements[i];
                const double max=double(std::max({r.damage.value_or(0),r.observed.value_or(0),std::uint64_t{1}}));
                out={r.player,T(c,"column.boss","Boss damage")+" "+opt(r.boss),opt(r.damage),opt(r.observed),
                    T(c,"column.official","Official damage")+"  /  "+T(c,"official.observed","Observed damage"),
                    SheetChart::Compare,r.damage.value_or(0)/max,r.observed.value_or(0)/max};
                break;
            }
            case 10:
            case 8: {
                const auto [build,at]=overview ? e.roster_cards[i] : std::pair{c.buildWindow.Current(),i};
                const auto& b=e.builds[build];
                if (b.units.empty()) {
                    out.title=b.player;
                    out.note=T(c,"report.no_stats","No unit attributes recorded for this fight");
                    break;
                }
                const auto& unit=b.units[at];
                const auto when=b.observed_units ? unit.observed_at : b.seconds;
                out={unit.name.empty()?b.player:unit.name,{},when?seconds(*when):"–",{},
                    b.observed_units ? T(c,"report.snapshot","First observation") : T(c,"tab.builds","Build snapshots"),
                    SheetChart::Moment,when?ratio(*when):-1.};
                if (index==10) {
                    out.companion=unit.companion;
                    out.badge=unit.companion ? T(c,"build.companion","Kibo") : T(c,"build.hero","Hero");
                    const auto portrait=c.icons.Portrait(unit.companion,unit.PortraitId());
                    out.portrait.assign(portrait.begin(),portrait.end());
                    out.subtitle=CardOwner(e,b);
                    if (e.participant_names.size()>1 && (i==first ||
                            e.builds[e.roster_cards[i-1].first].player_id!=b.player_id)) {
                        out.partyTitle=out.subtitle;
                        out.partySelf=!e.local_player_id.empty() && b.player_id==e.local_player_id;
                        unsigned heroes{},pets{};
                        for (const auto& [bi,ui]:e.roster_cards) {
                            const auto& owner=e.builds[bi];
                            if (owner.player_id==b.player_id) (owner.units[ui].companion ? pets : heroes)++;
                        }
                        out.partyCounts=c.text.Format("snapshot.counts","{0} heroes  ·  {1} Kibo",
                            std::array<std::string_view,2>{std::to_string(heroes),std::to_string(pets)});
                        const auto actor=std::find_if(e.players.begin(),e.players.end(),[&](const auto& p) {
                            return p.attributed && p.id==b.player_id;
                        });
                        if (actor!=e.players.end())
                            out.partyScore=Grouped(actor->damage)+"   ·   "+pct(actor->damage);
                    }
                    out.note=when ? out.note+"  "+out.value : "";
                    if (unit.combat) out.note+=(out.note.empty() ? "" : "   ·   ")+hits(unit.combat->hits);
                    out.chart=SheetChart::Share;
                    out.value=unit.combat ? Grouped(unit.combat->damage) : "–";
                    out.secondary=unit.combat ? pct(unit.combat->damage) : "";
                    out.first=unit.combat ? share(unit.combat->damage) : 0.;
                } else PopulateUnitCard(c,e,b,unit,out);
                break;
            }
            case 9: {
                const auto& r=c.compare_results.rows[i];
                auto a=r.current.value_or(0), b=r.other.value_or(0);
                const double max=double(std::max({a,b,std::uint64_t{1}}));
                const auto delta = !r.current || !r.other ? std::string("–") :
                    a==b ? "0" : a>b ? "+"+Grouped(a-b) : "−"+Grouped(b-a);
                out={r.name,T(c,"sheet.other","Reference encounter")+" "+opt(r.other),opt(r.current),delta,
                    opt(r.current)+"   /   "+opt(r.other),SheetChart::Compare,a/max,b/max};
                break;
            }
            }
            if (out.title.empty()) out.title=T(c,"value.unknown","Unknown");
        }
        DiscardSheet(c,view);
        view.work = std::make_shared<SheetWork>();
        view.work->sheet = std::move(model);
        view.pending.store(view.work);
        CabbirdGenerationHandleV1 task{};
        if (!Succeeded(c.scheduler->schedule(c.scheduler->user,0,PaintSheet,&view,&task)) || !task.id) {
            view.pending.store({});
            view.failed = true;
            Log(c,"DamageStats: report page worker unavailable");
        }
    }
    auto& work = *view.work;
    view.presented = true;
    if (!view.texture.id && !view.failed && work.ready.load()) {
        CabbirdTextureRequestV1 request{sizeof(request)};
        request.format=CABBIRD_TEXTURE_FORMAT_V1_AUTO;
        request.encoded_bytes={work.png.data(),work.png.size()};
        if (work.png.empty() || !Succeeded(c.textures->request(c.textures->user,&request,&view.texture))) {
            Log(c,"DamageStats: report page upload failed");
            view.failed = true;
        }
    }
    if (view.failed) return false;
    const auto scale = std::min(1.f,std::max(0.f,width-42.f)/work.sheet.Width());
    if (view.texture.id && c.textures->state) {
        CabbirdTextureStateV1 state{sizeof(state)};
        if (!Succeeded(c.textures->state(c.textures->user,view.texture,&state)) ||
            (state.flags & CABBIRD_TEXTURE_STATE_V1_FAILED)) {
            view.failed = true;
            Log(c,"DamageStats: report page texture unavailable");
            return false;
        }
    }
    const bool shown = view.texture.id && scale>0 && Succeeded(c.textures->draw(c.textures->user,
        view.texture,work.sheet.Width()*scale,work.sheet.Height()*scale,0xffffffff));
    if (shown) {
        if (const auto selected = AnimateSheet(c,view,scale)) {
            const auto i=*selected;
            if (overview) {
                c.selectedSection = index==5 ? "tab.timeline" : key;
                if (index==2 || index==3 || index==4 || index==5 || index==6) {
                    c.focus_target.clear();
                    c.timeline_from=c.timeline_to=0;
                }
                if (index==1) {
                    c.player.reset();
                    c.filtered_details.clear();
                    c.details_page=i/kRowsPerPage;
                } else if (index==2 || index==5) {
                    c.formation=0;
                    c.unit=kAllUnits;
                    c.timeline_query.fill(0);
                    c.timeline_cache=nullptr;
                    c.seekEvent=index==2 ? &eventAt(i) : BuffStart(e,intervalAt(i));
                } else if (index==3) {
                    c.action_filter={};
                    c.actions_query.fill(0);
                    c.actions_cache=nullptr;
                } else if (index==4) {
                    c.buff_filter={};
                    c.buff_from=-1;
                } else if (index==6) {
                    c.jumpEvent=&eventAt(i);
                } else if (index==7) {
                    c.settlement=i;
                    c.official_page=i/kRowsPerPage;
                    c.units_page=0;
                } else if (index==8 || index==10) {
                    c.selectedSection="tab.builds";
                    c.snapshotHistory=false;
                    c.selectedGear.reset();
                }
                if (index!=2 && index!=6 && index!=8 && index!=10) view.jumpRow=i;
                if (index==5 || (index==2 && eventAt(i).seconds)) {
                    c.timeline_seek=float(index==5 ? intervalAt(i).from : *eventAt(i).seconds);
                    c.seekFromOverview=true;
                }
            } else if (index==0) {
                c.player=i;
                c.select_details=true;
                c.details_page=c.sheets[1].page=0;
                DiscardSheet(c,c.sheets[1]);
                c.filtered_details.clear();
                const auto& player=e.players[i];
                for (const auto& detail : e.details)
                    if (detail.player==player.id && detail.attributed==player.attributed)
                        c.filtered_details.push_back(&detail);
            } else if (index==1) {
                const auto& d = playerOnly ? *c.filtered_details[i] : e.details[i];
                c.focus_target.clear();
                c.timeline_from=c.timeline_to=0;
                OpenEvents(c,{{},{},ActorLine(d.player_name,d.skill,d.target),std::nullopt,&d});
            } else if (index==3) {
                const auto& a=actionAt(i);
                OpenEvents(c,{a.source_id,a.skill_id,a.source+" / "+a.skill,std::nullopt});
            } else if (index==4) {
                const auto& b=buffs[i];
                OpenEvents(c,{b.source_id,b.id,ActorLine(b.source,b.name,b.target),b.target_id});
            } else if (index==2) {
                c.jumpEvent=&eventAt(i);
                c.selectedSection="tab.log";
            } else if (index==5 || index==6) {
                const auto when = index==5 ? std::optional<double>(intervalAt(i).from) : eventAt(i).seconds;
                if (when && (index!=6 || std::any_of(e.timeline.begin(),e.timeline.end(),
                        [&](const auto& entry){ return &entry==&eventAt(i); }))) {
                    c.seekEvent=index==6 ? &eventAt(i) : BuffStart(e,intervalAt(i));
                    c.timeline_seek=static_cast<float>(*when);
                    c.seekFromOverview=true;
                    c.selectedSection="tab.timeline";
                }
            } else if (index==7) {
                c.settlement=i;
                c.units_page=0;
            }
        }
    } else {
        Text(c,work.sheet.title);
    }
    if (!continuous && count>perPage) Page(c,view.page,count,std::string("sheet-")+key,perPage);
    if (overview) view.overviewPage=view.page;
    if (!overview && index!=7 && index!=8) {
        if (count>perPage) c.ui->same_line(c.ui->user,0,-1);
        const auto label=(view.raw ? T(c,"sheet.graph","Chart") : T(c,"sheet.rows","Data table"))+
            "###sheet-toggle-"+key;
        if (c.ui->button(c.ui->user,StringView(label),0,0)) view.raw=!view.raw;
        return !view.raw;
    }
    return true;
}

// Keep the complete encounter accessible below the board. These pages are
// independent of each drill-down's player, time-range and target filters.
void OverviewSections(Context& c, const damage_stats::Encounter& e) {
    if (c.textures && c.scheduler) {
        if (!e.notices.empty() && c.orderedLog.empty()) {
            c.orderedLog.reserve(e.timeline.size()+e.notices.size());
            auto notice=e.notices.begin();
            for (const auto& event:e.timeline) {
                while (notice!=e.notices.end() && damage_stats::Timeline::Earlier(*notice,event))
                    c.orderedLog.push_back(&*notice++);
                c.orderedLog.push_back(&event);
            }
            while (notice!=e.notices.end()) c.orderedLog.push_back(&*notice++);
        }
        Builds(c,e,true);
        OverviewTimeline(c,e);
        if (e.buffs.empty()) Text(c,T(c,"report.no_effects","No status effects recorded for this fight"));
        for (unsigned i : {4U,5U,0U,1U,2U,3U,6U,7U}) ReportSection(c,e,i,true);
        if (std::none_of(c.sheets.begin(),c.sheets.begin()+9,[](const auto& view){return view.failed;})) {
            if (c.history.size() >= 2) Comparison(c,e);
            return;
        }
    }
    const auto section = [&](std::size_t slot, std::string_view key, std::string_view title,
                             std::size_t count, auto headings, auto render) {
        if (!count) return;
        const auto label = T(c,key,title) + "   " + std::to_string(count) + "    >###report-" + std::string(key);
        if (c.ui->button(c.ui->user,StringView(label),0,30)) c.selectedSection = key;
        const auto [first,last] = Page(c,c.overviewPages[slot],count,key,6);
        const auto id = "overview-" + std::string(key);
        if (!Table(c,id,static_cast<int>(headings.size()))) return;
        Header(c,headings);
        for (auto i=first;i<last;++i) {
            c.ui->table_next_row(c.ui->user);
            render(i);
        }
        c.ui->end_table(c.ui->user);
    };
    using Columns = std::initializer_list<std::pair<std::string_view,std::string_view>>;
    section(0,"tab.players","Players",e.players.size(),Columns{
        {"column.player","Player"},{"report.hero_damage","Hero damage"},{"report.pet_damage","Kibo damage"},
        {"column.damage","Damage"},{"column.hits","Hits"},{"column.dps","DPS"}},[&](std::size_t i) {
        const auto& p=e.players[i];
        Cell(c,p.name.empty()?T(c,"value.unknown","Unknown"):p.name);
        PlayerSources(c,p);
        Cell(c,std::to_string(p.damage)); Cell(c,std::to_string(p.hits)); Cell(c,Dps(p,e));
    });
    section(1,"tab.details","Damage details",e.details.size(),Columns{
        {"column.player","Player"},{"column.source","Source"},{"column.action","Action"},{"column.target","Target"},
        {"column.damage","Damage"},{"column.hits","Hits"}},[&](std::size_t i) {
        const auto& row=e.details[i];
        Cell(c,row.player_name); Cell(c,row.source); Cell(c,row.skill); Cell(c,row.target);
        ShareCell(c,std::to_string(row.damage),e.damage?double(row.damage)/e.damage:0,0xffff9a32);
        Cell(c,std::to_string(row.hits));
    });
    section(2,"tab.timeline","Timeline",e.timeline.size(),Columns{
        {"column.seconds","Seconds"},{"column.event","Event"},{"column.player","Player"},{"column.source","Source"},
        {"column.action","Action"},{"column.target","Target"},{"event.amount","Amount"}},[&](std::size_t i) {
        const auto& event=e.timeline[i];
        ShareCell(c,Time(event.seconds),e.duration?event.seconds.value_or(0)/e.duration:0,0xffdc60ba);
        Cell(c,Kind(c,event.kind)); Cell(c,event.player_name); Cell(c,event.source);
        Cell(c,EventTitle(c,event)); Cell(c,event.target);
        Cell(c,event.amount?std::to_string(*event.amount):"-");
    });
    section(3,"tab.actions","Actions",e.actions.size(),Columns{
        {"column.player","Player"},{"column.source","Source"},{"column.action","Action"},
        {"actions.executions","Executions"},{"column.hits","Hits"},{"column.damage","Damage"}},[&](std::size_t i) {
        const auto& row=e.actions[i];
        Cell(c,row.player_name); Cell(c,row.source); Cell(c,row.skill.empty()?row.skill_id:row.skill);
        Cell(c,ExecutionCount(c,row)); Cell(c,std::to_string(row.hits));
        ShareCell(c,std::to_string(row.damage),e.damage?double(row.damage)/e.damage:0,0xffdc60ba);
    });
    section(4,"tab.buffs","Buff coverage",e.buffs.size(),Columns{
        {"column.buff","Buff"},{"column.player","Player"},{"column.source","Source"},{"column.target","Target"},
        {"column.seconds","Seconds"},{"column.uptime","Uptime %"},{"column.stacks","Peak stacks"}},[&](std::size_t i) {
        const auto& row=e.buffs[i];
        Cell(c,row.name.empty()?BuffName(c,row.id):row.name); Cell(c,row.player);
        Cell(c,row.source); Cell(c,row.target); Cell(c,Number(row.seconds));
        ShareCell(c,Number(row.percent),row.percent/100,0xff9cb827); Cell(c,std::to_string(row.stacks));
    });
    section(5,"timeline.ranges","Buff intervals",e.buff_ranges.size(),Columns{
        {"column.buff","Buff"},{"column.source","Source"},{"column.target","Target"},{"column.start","Start (s)"},
        {"column.end","End (s)"},{"column.stacks","Peak stacks"},{"column.coverage","Coverage"}},[&](std::size_t i) {
        const auto& row=e.buff_ranges[i];
        Cell(c,BuffName(c,row.buff_id)); Cell(c,e.BuffActor(row,true)); Cell(c,e.BuffActor(row,false));
        Cell(c,Number(row.from)); Cell(c,Number(row.to)); Cell(c,std::to_string(row.stacks));
        Cell(c,BuffBoundary(c,row));
    });
    if (c.selectedSection == "timeline.ranges") c.selectedSection = "tab.timeline";
    if (!e.settlements.empty()) Official(c,e);
    if (!c.textures || !c.scheduler) Builds(c,e,true);
    if (c.history.size() >= 2) Comparison(c,e);
}

void SavePaths(Context& c) {
    {
        std::scoped_lock lock(c.recordingsMutex);
        c.recordFolder = PathText(c.history_folder.data());
    }
    c.save.Queue(Json{{"path", c.path.data()}, {"destination", c.destination.data()}, {"recorder", c.recorder},
                      {"history_folder", c.history_folder.data()}, {"live", c.enabled.load()},
                      {"overlay", c.overlay != 0}, {"x", c.x}, {"y", c.y}, {"zoom", c.zoom}}.dump());
}

void CABBIRD_CALL WriteFights(void* raw, CabbirdGenerationHandleV1) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        for (;;) {
            std::vector<damage_stats::Recording> pending;
            std::string folder;
            {
                std::scoped_lock lock(c.recordingsMutex);
                if (c.recordings.empty()) { c.writing = false; return; }
                folder = c.recordFolder;
                pending.swap(c.recordings);
            }
            for (const auto& recording : pending) {
                std::filesystem::path saved;
                const auto status = damage_stats::SaveRecording(recording, Utf8Path(folder), &saved, c.recorder);
                if (status != damage_stats::Error::None) {
                    c.saveFailed = true;
                    Log(c, "DamageStats: cannot write live encounter");
                } else {
                    {
                        std::scoped_lock lock(c.recordingsMutex);
                        c.savedStart = recording.hits.front().time;
                        c.savedPath = PathUtf8(saved);
                        c.savedReports[c.savedStart] = c.savedPath;
                        while (c.savedReports.size() > 32) c.savedReports.erase(c.savedReports.begin());
                    }
                    c.refreshHistory = true;
                    if (c.core && c.core->log)
                        c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView("DamageStats: live encounter saved"));
                }
            }
        }
    } catch (...) {
        std::scoped_lock lock(c.recordingsMutex);
        c.writing = false;
        c.saveFailed = true;
    }
}

void QueueFights(Context& c) {
    auto pending = c.live.Take();
    if (pending.empty()) return;
    {
        std::scoped_lock lock(c.recordingsMutex);
        for (auto& recording : pending) c.recordings.push_back(std::move(recording));
        if (c.writing || c.stopping) return;
        c.writing = true;
    }
    CabbirdGenerationHandleV1 task{};
    if (!Succeeded(c.scheduler->schedule(c.scheduler->user, 0, WriteFights, &c, &task)) || !task.id) {
        std::scoped_lock lock(c.recordingsMutex);
        c.writing = false;
        c.saveFailed = true;
    }
}

CabbirdStatusV1 CABBIRD_CALL Sample(void* raw, const CabbirdIl2CppApiV1* api) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        using namespace cabbird::plugins::automation;
        Require(ApiAvailable(api) && api->il2cpp_array_length, "Live damage API unavailable");
        c.live.Poll(Runtime(*api), *c.entities);
        QueueFights(c);
        if (const auto start = c.previewRequest.exchange(0)) c.previewReady.store(c.live.Preview(start));
        const auto now = damage_stats::Meter::Clock::now();
        if (now >= c.live.report && c.core && c.core->log && c.live.stats.hits) {
            c.live.report = now + std::chrono::seconds(60);
            const auto& s = c.live.stats;
            char msg[256]{};
            std::snprintf(msg, sizeof(msg), "DamageStats sample world=%d entities=%u monsters=%u properties=%u "
                          "slotsRead=%u fresh=%u attributed=%u names=%u effects=%u errors=%u",
                          s.world, s.entities, s.monsters, s.props, s.readSlots, s.hits, s.attributed,
                          c.live.Names(), c.live.Effects(), c.live.ReadErrors());
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView(msg));
        }
        if (c.live.dirty) {
            auto rows = c.live.Snapshot();
            if (!rows.empty()) c.ranking.store(std::make_shared<const damage_stats::Fights>(std::move(rows)));
            c.live.dirty = false;
        }
        return Ok();
    } catch (const std::exception& e) { if (!c.unavailable) Log(c, e.what()); }
    catch (...) { if (!c.unavailable) Log(c, "DamageStats: live sampling failed"); }
    return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
}

void CABBIRD_CALL Cleanup(void* raw, CabbirdGenerationHandleV1) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        std::string folder;
        {
            std::scoped_lock lock(c.recordingsMutex);
            folder = c.recordFolder;
        }
        std::vector<std::filesystem::path> removed;
        if (damage_stats::PruneRecordings(Utf8Path(folder), std::chrono::system_clock::now(), &removed, c.recorder)) {
            ForgetFiles(c,removed);
            c.refreshHistory = true;
        }
    } catch (...) { Log(c, "DamageStats: could not prune expired recordings"); }
}

void CABBIRD_CALL Update(void* raw, double) noexcept {
    auto& c = *static_cast<Context*>(raw);
    if (c.stopping.load()) return;
    try {
        const auto now = std::chrono::steady_clock::now();
        if (const auto start = c.forgottenStart.exchange(0); start && c.live.Forget(start))
            c.ranking.store(std::make_shared<const damage_stats::Fights>(c.live.Snapshot()));
        if (now >= c.nextCleanup) {
            c.nextCleanup = now + std::chrono::minutes(1);
            if (c.live.DiscardExpired())
                c.ranking.store(std::make_shared<const damage_stats::Fights>(c.live.Snapshot()));
            CabbirdGenerationHandleV1 task{};
            if (!Succeeded(c.scheduler->schedule(c.scheduler->user, 0, Cleanup, &c, &task)))
                Log(c, "DamageStats: cleanup scheduling failed");
        }
        const bool clear = c.clear.exchange(false);
        if (c.pauseMeter.exchange(false) || clear) {
            c.live.Close(clear ? "reset" : "pause");
            QueueFights(c);
            c.live.Reset(clear);
            if (clear) c.ranking.store(nullptr);
            c.unavailable = false;
            c.nextSampleAttempt = {};
        }
        if (!c.enabled || now < c.nextSampleAttempt) return;
        if (!c.entities || !c.il2cpp || !c.il2cpp->with_runtime) {
            c.unavailable = true;
            return;
        }
        // The HUD can open at login, before AzurWorld exists. Only delay the
        // first poll: an active encounter must still expire on an empty map.
        if (!c.live.stats.world && !c.entities->entity_count(c.entities->user)) return;
        if (Succeeded(c.il2cpp->with_runtime(c.il2cpp->user, Sample, &c))) {
            if (c.unavailable.exchange(false)) Log(c, "DamageStats: live sampling resumed");
            return;
        }
    } catch (...) {
        if (!c.unavailable) Log(c, "DamageStats: live update failed");
    }
    // A failed callback during a transition must not latch the meter off or
    // clear the last encounter. Retry on the Game thread at a bounded rate.
    c.unavailable = true;
    c.nextSampleAttempt = std::chrono::steady_clock::now() + std::chrono::seconds(2);
}

std::string Whole(double value) {
    char bytes[64]{};
    std::snprintf(bytes, sizeof(bytes), "%.0f", value);
    std::string result(bytes);
    for (auto i = result.size(); i > 3; i -= 3) result.insert(i - 3, ",");
    return result;
}

std::string MeterRate(double amount, double seconds) {
    if (seconds <= 0) return "-";
    char value[64]{};
    std::snprintf(value, sizeof(value), "%.1f", amount / seconds);
    std::string rate(value);
    if (rate.ends_with(".0")) rate.resize(rate.size() - 2);
    return rate;
}

std::string Duration(double seconds) {
    const int n = static_cast<int>(seconds);
    char value[32]{};
    std::snprintf(value, sizeof(value), "%02d:%02d", n / 60, n % 60);
    return value;
}

const damage_stats::LiveRow* LocalRow(const damage_stats::Fight& fight, std::string_view label = {}) {
    const damage_stats::LiveRow *explicitRow{}, *match{};
    bool duplicate{};
    for (const auto& row : fight.rows) {
        if (row.local) {
            if (explicitRow) return nullptr;
            explicitRow=&row;
        }
        if (label.empty() || row.name!=label) continue;
        duplicate |= match!=nullptr;
        match=&row;
    }
    if (explicitRow) return explicitRow;
    // Imported names are not evidence of who recorded a fight.
    return fight.from_archive || duplicate ? nullptr : match;
}

std::string PlayerLabel(Context& c, const damage_stats::Fight& fight, const damage_stats::LiveRow& row) {
    if (fight.rows.size()<2) {
        if (!row.name.empty()) return row.name;
        return row.local ? c.live.selfLabel : T(c, "value.unknown", "Unknown");
    }
    const bool duplicate=row.name.empty() || std::any_of(fight.rows.begin(),fight.rows.end(),[&](const auto& other) {
        return other.player!=row.player && other.name==row.name;
    });
    if (!duplicate) return row.name;
    const auto* self=LocalRow(fight);
    // Match LabelParty's archive-key order even as the damage ranking moves.
    const auto id=std::to_string(row.player);
    unsigned index=1;
    for (const auto& peer:fight.rows)
        if (&peer!=self && std::to_string(peer.player)<id) ++index;
    return PartyName(c,row.name,self!=nullptr,self==&row,index);
}

void OpenFightReport(Context& c, const damage_stats::Fight* fight) {
    c.openLive = false;
    c.openReport = true;
    c.show_history = !fight;
    CancelReportFollow(c);
    if (fight) {
        c.requestedFight = fight->started;
        if (fight->started) c.previewRequest = fight->started;
    }
}

// Requests come from the HUD, the plugin window and previous/next in the live
// list. Only a matching saved report may replace an in-progress snapshot.
void ResolveFightReport(Context& c) {
    if (!c.requestedFight) return;
    {
        std::scoped_lock lock(c.mutex);
        if (c.importing || c.exporting || c.imported) return;
    }
    const auto start = *c.requestedFight;
    std::string path;
    {
        std::scoped_lock lock(c.recordingsMutex);
        if (start == c.savedStart) path = c.savedPath;
        else if (auto found = c.savedReports.find(start); found != c.savedReports.end()) path = found->second;
    }
    if (!path.empty()) {
        RequestImport(c, path);
    } else if (auto preview = c.previewReady.exchange({}); preview && !preview->hits.empty() &&
               preview->hits.front().time == start) {
        RequestImport(c, {}, std::move(preview));
    } else return;
    c.show_history = 0;
    c.openLive = false;
    c.openReport = true;
}

void LiveOverlay(Context& c) {
    if (!c.enabled || !c.overlay) return;
    const auto history = c.ranking.load();
    const auto* fight = history && !history->empty() ? history->back().get() : nullptr;
    const auto& ui = *c.ui;
    if (!ui.overlay_viewport_size || !ui.overlay_rect_filled || !ui.overlay_text || !ui.overlay_measure_text) return;
    float width{}, height{};
    ui.overlay_viewport_size(ui.user, &width, &height);
    if (width <= 0 || height <= 0) return;
    const auto count = fight ? std::min<std::size_t>(fight->rows.size(), 6) : 0;
    const auto* recent = fight ? LocalRow(*fight,c.live.selfLabel) : nullptr;
    const bool hasRecent = recent && recent->latestSkill > 0;
    const float h = 126 + 28 * static_cast<float>(count) + (hasRecent ? 21 : 0);
    const float scale = std::min({c.zoom, width / 380, height / h});
    const float x = (width - scale * 380) * c.x / 100, y = (height - scale * h) * c.y / 100;
    const auto rect = [&](float left, float top, float w, float size, unsigned color, float radius) {
        ui.overlay_rect_filled(ui.user, x + scale * left, y + scale * top, scale * w, scale * size, color, radius * scale);
    };
    const auto label = [&](float left, float top, const std::string& text, float size, unsigned ink, bool right = false,
                           float limit = 0) {
        float tw{}, th{};
        if (right || limit) ui.overlay_measure_text(ui.user, StringView(text), scale * size, &tw, &th);
        if (limit && tw > limit * scale) {
            const float fit = size * limit * scale / tw;
            top += (size - fit) * .5f;
            size = fit;
            tw = limit * scale;
        }
        ui.overlay_text(ui.user, x + scale * left - (right ? tw : 0), y + scale * top, StringView(text), ink, scale * size);
    };
    // The HUD uses ABGR. Keep its geometry identical to the click target.
    constexpr unsigned ink = 0xff201c1c, muted = 0xff675d59, accent = 0xffd36400;
    constexpr unsigned colors[]{accent, 0xffca4e64, 0xff5d23ca, 0xff005bb2, 0xff667c00, 0xffb05abb};
    if (ui.overlay_glass) {
        CabbirdUiGlassStyleV1 glass{sizeof(glass)};
        glass.variant = CABBIRD_UI_GLASS_V1_REGULAR;
        glass.tint_rgba = CABBIRD_RGBA_V1(247,249,251,198);
        glass.rounding = 18 * scale;
        glass.scale = scale;
        glass.opacity = 1;
        glass.refraction_scale = 0.85f;
        ui.overlay_glass(ui.user, x, y, 380 * scale, h * scale, &glass);
    } else {
        rect(-2, 3, 384, h + 2, 0x181d1108, 20);
        rect(0, 1, 380, h, 0x33231e14, 18);
        rect(0, 0, 380, h, 0xf1fbf9f7, 18);
    }
    rect(13, 7, 21, 21, 0xffec7908, 6);
    constexpr float bars[]{5,10,7,13};
    for (int n = 0; n < 4; ++n)
        rect(16.5f + n * 4, 24 - bars[n], 2.5f, bars[n], 0xffffffff, 1.2f);
    label(40, 8, T(c, "live.title", "Damage meter"), 17, ink);
    if (fight) label(285, 10, fight->number ? "#" + std::to_string(fight->number) :
        T(c, "live.last", "Last fight"), 14, accent, true);
    CabbirdInputSnapshotV1 input{sizeof(input)};
    const bool canClick = c.input && c.input->snapshot && c.windows->set_open &&
        Succeeded(c.input->snapshot(c.input->user, &input));
    const bool hover = canClick && input.mouse_x >= x + scale * 295 && input.mouse_x <= x + scale * 370 &&
        input.mouse_y >= y + scale * 3 && input.mouse_y <= y + scale * 31;
    const bool down = canClick && (input.mouse_buttons & 1);
    if (hover && down && !c.mouseDown) {
        if (!Succeeded(c.windows->set_open(c.windows->user, c.window, 1))) {
            Log(c, "DamageStats: report window request failed");
            c.mouseDown = true;
            return;
        }
        c.reportRequested = true;
        if (c.core && c.core->log) c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
            StringView("DamageStats: report requested from meter"));
        c.fightNumber = 0;
        OpenFightReport(c, fight);
    }
    c.mouseDown = down;
    rect(295, 4, 75, 26, hover ? 0xffe17002 : 0xffffeedd, 13);
    const auto reportLabel = T(c, "live.report", "Report");
    float labelWidth{}, labelHeight{};
    ui.overlay_measure_text(ui.user, StringView(reportLabel), scale * 14, &labelWidth, &labelHeight);
    label(332.5f - labelWidth / (2 * scale), 9, reportLabel, 14, hover ? 0xffffffff : accent);
    rect(10, 34, 360, 48, 0xfaffffff, 12);
    rect(122, 45, 1, 26, 0xffece8e5, 0);
    rect(238, 45, 1, 26, 0xffece8e5, 0);
    label(18, 38, T(c, "live.time", "Observed time"), 12, muted);
    label(134, 38, T(c, "live.dps", "Total DPS"), 12, muted);
    label(250, 38, T(c, "live.total", "Total damage"), 12, muted);
    label(18, 55, Duration(fight ? fight->seconds : 0), 18, colors[3]);
    label(134, 55, fight ? MeterRate(fight->total, fight->seconds) : "-", 18, colors[1], false, 98);
    label(250, 55, fight ? Whole(fight->total) : "0", 18, accent, false, 114);
    label(16, 92, T(c, "column.player", "Player"), 13, muted);
    label(151, 92, T(c, "live.hero", "Hero DPS"), 13, muted, true);
    label(226, 92, T(c, "live.pet", "Kibo DPS"), 13, muted, true);
    label(298, 92, T(c, "column.damage", "Damage"), 13, muted, true);
    label(364, 92, T(c, "column.share", "Share %"), 13, muted, true);
    const float phase = ChartSurface::Phase(2.4);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& row = fight->rows[i];
        const auto top = 114 + 28 * static_cast<float>(i);
        const auto share = fight->total > 0 ? static_cast<float>(row.total / fight->total) : 0.f;
        rect(12, top, 356, 25, 0xdfffffff, 8);
        rect(12, top, 356 * share, 25, (colors[i] & 0xffffffu) | 0x13000000u, 8);
        if (share > 0) {
            rect(13, top + 22, 354 * share, 2, colors[i], 1);
            const float sheen = std::min(18.f, 354 * share);
            rect(13 + (354 * share - sheen) * phase, top + 22, sheen, 2, 0x78ffffff, 1);
        }
        if (recent==&row && row.local && count>1) rect(13,top+5,3,15,0xff438b0b,1);
        label(20, top + 4, PlayerLabel(c, *fight, row), 14, ink, false, 62);
        const bool split = row.hero + row.pet == row.total;
        label(151, top + 4, split ? MeterRate(row.hero, fight->seconds) : "-", 14, ink, true, 64);
        label(226, top + 4, split ? MeterRate(row.pet, fight->seconds) : "-", 14, ink, true, 69);
        label(298, top + 4, Whole(row.total), 14, ink, true, 66);
        label(364, top + 4, Number(100.0 * row.total / fight->total), 14, colors[i], true, 60);
    }
    if (hasRecent) {
        auto skill = CatalogLabel(c, "skill", std::to_string(recent->latestSkill));
        float w{}, heightPx{};
        ui.overlay_measure_text(ui.user, StringView(skill), 13 * scale, &w, &heightPx);
        if (w > 257 * scale) skill = std::to_string(recent->latestSkill);
        label(16, h - 24, T(c, "live.recent", "Last skill"), 13, muted);
        label(364, h - 24, skill, 13, colors[1], true);
    }
}

void CABBIRD_CALL PaintLiveBoard(void* raw,CabbirdGenerationHandleV1) noexcept {
    auto& c=*static_cast<Context*>(raw);
    auto job=c.boardJob.exchange({});
    if(!job || c.stopping)return;
    try {
        const auto& f=*job->fight;
        auto& e=job->encounter;
        e.duration=f.seconds;
        if(f.seconds>0)e.seconds=f.seconds;
        e.damage=static_cast<std::uint64_t>(std::round(f.total));
        if(std::any_of(f.curve.begin(),f.curve.end(),[](auto v){return v!=0;}))
            e.damage_curve.assign(f.curve.begin(),f.curve.end());
        for(const auto& row:f.rows){
            auto& player=e.players.emplace_back();
            player.id=std::to_string(row.player);
            player.name=row.name;
            player.hero=static_cast<std::uint64_t>(std::round(row.hero));
            player.pet=static_cast<std::uint64_t>(std::round(row.pet));
            player.attributed=true;
            player.damage=static_cast<std::uint64_t>(std::round(row.total));
            player.hits=row.hits;
            e.hits+=row.hits;
            for(const auto& [key,d]:row.sources){
                const auto skill=key.skill;
                auto& detail=e.details.emplace_back();
                detail.player=player.id;
                detail.player_name=player.name;
                if (key.kind == damage_stats::SourceKind::Hero) detail.actor_kind="hero";
                if (key.kind == damage_stats::SourceKind::Pet) detail.actor_kind="pet";
                detail.attributed=true;
                detail.source=key.actor;
                detail.target=d.target;
                detail.damage=static_cast<std::uint64_t>(std::round(d.damage));
                detail.hits=d.hits;
                if (skill > 0) {
                    detail.skill_id=std::to_string(skill);
                    detail.skill=CatalogLabel(c,"skill",detail.skill_id,false);
                }
            }
        }
        damage_stats::PrepareDetails(e.details);
        if (const auto* self=LocalRow(f)) e.local_player_id=std::to_string(self->player);
        LabelParty(c,e);
        damage_stats::HistoryLabel meta;
        if(f.number)meta.date="#"+std::to_string(f.number);
        job->png=damage_stats::OverviewPng(e,meta,c.labels,c.icons,&f,&job->composition,job->compact);
    } catch (...) {Log(c,"DamageStats: live overview failed");}
    job->ready.store(true);
}

void ReleaseBoard(Context& c,std::shared_ptr<LiveBoard>& job) {
    if(job && job->texture.id)c.textures->release(c.textures->user,job->texture);
    job.reset();
}

bool DrawLiveBoard(Context& c,const std::shared_ptr<const damage_stats::Fight>& fight) {
    if(!c.textures || !c.textures->state || !c.scheduler || !c.scheduler->schedule)return false;
    float width=1140,height{};
    if(c.ui->get_window_size)c.ui->get_window_size(c.ui->user,&width,&height);
    const bool compact=width<760;
    const auto now=std::chrono::steady_clock::now();
    if(c.nextLive && c.nextLive->ready.load()){
        auto& next=*c.nextLive;
        if(next.fight->started!=fight->started || (!next.texture.id && next.png.empty()))ReleaseBoard(c,c.nextLive);
        else if(!next.texture.id){
            CabbirdTextureRequestV1 request{sizeof(request)};
            request.format=CABBIRD_TEXTURE_FORMAT_V1_AUTO;
            request.encoded_bytes={next.png.data(),next.png.size()};
            if(!Succeeded(c.textures->request(c.textures->user,&request,&next.texture)))ReleaseBoard(c,c.nextLive);
        } else {
            CabbirdTextureStateV1 state{sizeof(state)};
            if(!Succeeded(c.textures->state(c.textures->user,next.texture,&state)) ||
               (state.flags&CABBIRD_TEXTURE_STATE_V1_FAILED))ReleaseBoard(c,c.nextLive);
            else if(state.flags&CABBIRD_TEXTURE_STATE_V1_READY){
                if(!c.liveBoard || c.liveBoard->fight->started!=fight->started) {
                    c.liveStart={};
                    c.liveSkill.reset();
                }
                ReleaseBoard(c,c.liveBoard);
                c.liveBoard=std::move(c.nextLive);
            }
        }
    }
    const bool same=c.liveBoard && c.liveBoard->fight->started==fight->started;
    const bool resized=same && c.liveBoard->compact!=compact;
    if(!c.nextLive && (resized || ((!same || c.liveBoard->fight!=fight) && now>=c.nextBoard))){
        c.nextBoard=now+std::chrono::milliseconds(800);
        c.nextLive=std::make_shared<LiveBoard>();
        c.nextLive->compact=compact;
        c.nextLive->fight=fight;
        c.boardJob.store(c.nextLive);
        CabbirdGenerationHandleV1 task{};
        if(!Succeeded(c.scheduler->schedule(c.scheduler->user,0,PaintLiveBoard,&c,&task))||!task.id){
            c.boardJob.store({});
            c.nextLive.reset();
        }
    }
    return same && DisplayBoard(c,c.liveBoard->encounter,c.liveBoard->texture,width,c.liveStart,
                                c.liveBoard->composition,c.liveSkill,c.liveBoard->compact);
}

void DrawMeter(Context& c) {
    int enabled = c.enabled ? 1 : 0;
    if (c.ui->checkbox(c.ui->user, StringView(T(c, "live.enabled", "Live observed damage")), &enabled)) {
        c.enabled = enabled != 0;
        if (!enabled) c.pauseMeter = true;
        if (enabled) c.unavailable = false;
        SavePaths(c);
    }
    c.ui->same_line(c.ui->user, 0, -1);
    if (c.ui->checkbox(c.ui->user, StringView(T(c, "live.overlay", "Show ranking HUD")), &c.overlay)) SavePaths(c);
    c.ui->same_line(c.ui->user, 0, -1);
    if (Button(c, "live.reset", "Reset live stats")) { c.clear = true; c.fightNumber = 0; }
    if (c.saveFailed) Text(c, T(c, "live.save_error", "Cannot save this fight. Check the history folder."));
    if (c.unavailable && c.enabled)
        Text(c, T(c, "live.failed", "Live damage unavailable. Check the plugin log."));
    const auto history = c.ranking.load();
    const auto count = history ? history->size() : 0;
    auto index = count ? count - 1 : 0;
    if (c.fightNumber && count) {
        const auto it = std::find_if(history->begin(), history->end(), [&](const auto& f) { return f->number == c.fightNumber; });
        if (it != history->end()) index = static_cast<std::size_t>(it - history->begin());
    }
    if (Button(c, "history.previous", "Previous encounter", index > 0)) --index;
    c.ui->same_line(c.ui->user, 0, -1);
    if (Button(c, "history.next", "Next encounter", index + 1 < count)) ++index;
    const auto* fight = count ? (*history)[index].get() : nullptr;
    c.fightNumber = index + 1 < count ? fight->number : 0;
    if (fight) {
        c.ui->same_line(c.ui->user, 0, -1);
        Text(c, fight->number ? "#" + std::to_string(fight->number) : T(c, "live.last", "Last fight"));
        c.ui->same_line(c.ui->user, 0, -1);
        if (Button(c, "report.open", "Full report")) OpenFightReport(c, fight);
    }
    const bool chart = fight && DrawLiveBoard(c, (*history)[index]);
    // While a new texture is pending, show its predecessor's numbers alongside it.
    if (chart) fight = c.liveBoard->fight.get();
    if (!chart && Table(c, "live-summary", 3)) {
        Header(c, {{"live.time", "Observed time"}, {"live.dps", "Total DPS"}, {"live.total", "Total damage"}});
        c.ui->table_next_row(c.ui->user);
        Cell(c, Duration(fight ? fight->seconds : 0));
        Cell(c, fight ? MeterRate(fight->total, fight->seconds) : "-");
        Cell(c, fight ? Whole(fight->total) : "0");
        c.ui->end_table(c.ui->user);
    }
    if (Table(c, "live-rank", 5)) {
        Header(c, {{"column.player", "Player"}, {"column.dps", "DPS"}, {"column.damage", "Damage"},
                   {"column.share", "Share %"}, {"column.hits", "Hits"}});
        if (fight) for (const auto& row : fight->rows) {
            c.ui->table_next_row(c.ui->user);
            c.ui->table_next_column(c.ui->user);
            const auto label = PlayerLabel(c, *fight, row) + "###live-person-" + std::to_string(row.player);
            if (c.ui->button(c.ui->user, StringView(label), 0, 0)) c.livePlayer = row.player;
            Cell(c, MeterRate(row.total, fight->seconds));
            Cell(c, Whole(row.total)); Cell(c, Number(100 * row.total / fight->total)); Cell(c, std::to_string(row.hits));
        }
        c.ui->end_table(c.ui->user);
    }
    if (!fight || fight->rows.empty()) return;
    auto selected = std::find_if(fight->rows.begin(), fight->rows.end(), [&](const auto& row) { return row.player == c.livePlayer; });
    const auto* person = selected == fight->rows.end() ? LocalRow(*fight,c.live.selfLabel) : &*selected;
    const auto& player = person ? *person : fight->rows.front();
    Text(c, T(c, "tab.details", "Damage details") + "  ·  " + PlayerLabel(c, *fight, player));
    if (player.latestSkill) {
        c.ui->same_line(c.ui->user, 0, -1);
        Text(c, T(c, "live.recent", "Last skill") + "  " + CatalogLabel(c, "skill", std::to_string(player.latestSkill)));
    }
    if (!Table(c, "live-damage", 5)) return;
    Header(c, {{"column.source", "Source"}, {"column.action", "Action"}, {"column.target", "Target"},
               {"column.damage", "Damage"}, {"column.hits", "Hits"}});
    for (const auto& [key, detail] : player.sources) {
        c.ui->table_next_row(c.ui->user);
        Cell(c, key.actor); Cell(c, CatalogLabel(c, "skill", std::to_string(key.skill)));
        Cell(c, detail.target.empty() ? "-" : detail.target); Cell(c, Whole(detail.damage)); Cell(c, std::to_string(detail.hits));
    }
    c.ui->end_table(c.ui->user);
}
void DrawHistory(Context& c, bool busy) {
    const bool opened = c.ui->checkbox(c.ui->user, StringView(T(c, "history.show", "Saved encounters")),
                                      &c.show_history) && c.show_history;
    if (!c.show_history) {
        c.pendingRemoval.clear();
        return;
    }
    if (c.fileTools && c.ui->input_text(c.ui->user, StringView(T(c, "history.folder", "History folder")),
                         c.history_folder.data(), c.history_folder.size(), 0)) {
        c.disk_history.reset();
        SavePaths(c);
    }
    const auto folder = PathText(c.history_folder.data());
    bool scanning;
    {
        std::scoped_lock lock(c.mutex);
        scanning = c.scanning_history;
        if (c.scanned_history) {
            if (c.scan_folder == folder) {
                c.disk_history = std::move(c.scanned_history);
                c.refreshMatches = true;
            }
            c.scanned_history.reset();
        }
    }
    if (Button(c, "history.refresh", "Refresh history", !scanning && !folder.empty()) ||
        (!scanning && !folder.empty() && (c.refreshHistory.exchange(false) || !c.disk_history || opened)))
        RequestHistory(c, folder);
    if (!c.disk_history) return;
    if (c.removalFailed) Text(c, T(c,"history.remove_error","The file changed or could not be removed"));
    if (c.disk_history->error != damage_stats::Error::None) {
        Text(c, T(c, "history.error", "Could not read history folder"));
        return;
    }
    const auto& entries = c.disk_history->entries;
    if (entries.empty()) {
        Text(c, T(c, "history.empty", "No encounters found in this folder"));
        return;
    }
    if (c.ui->input_text(c.ui->user, StringView(T(c, "history.search", "Date, map or player")),
                          c.historyQuery.data(), c.historyQuery.size(), 0) || c.refreshMatches) {
        c.refreshMatches = false;
        c.pendingRemoval.clear();
        c.matches.clear();
        c.history_page = 0;
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const auto& item = c.disk_history->labels.at(i);
            const auto key = item.date + " " + item.map + " " + item.players + " " + PathUtf8(entries[i].filename());
            if (!c.historyQuery[0] || c.ui->filter_match(c.ui->user, StringView(c.historyQuery.data()), StringView(key)))
                c.matches.push_back(i);
        }
    }
    if (!c.pendingRemoval.empty()) {
        const auto item = std::find(entries.begin(),entries.end(),c.pendingRemoval);
        if (item == entries.end()) c.pendingRemoval.clear();
        else {
            const auto& info = c.disk_history->labels.at(item - entries.begin());
            Text(c, c.text.Format("history.remove_question","Delete the recording from {0} ({1})?",
                std::array<std::string_view,2>{info.date,info.players}));
            if (Button(c,"history.cancel","Cancel")) c.pendingRemoval.clear();
            c.ui->same_line(c.ui->user,0,8);
            if (Button(c,"history.confirm_remove","Delete permanently",info.can_remove && !busy && !scanning &&
                       !c.pendingRemoval.empty())) {
                RequestHistory(c,folder,c.pendingRemoval);
                return;
            }
        }
    }
    const auto [first, last] = Page(c, c.history_page, c.matches.size(), "saved-encounters");
    if (!Table(c, "saved-encounters", 6)) return;
    Header(c, {{"history.date", "Start time"}, {"history.map", "Map"}, {"column.damage","Damage"}, {"column.player", "Player"},
               {"history.open", "Open"},{"history.remove","Delete"}});
    const auto open = T(c, "history.open", "Open");
    const auto remove = T(c, "history.remove", "Delete");
    for (auto index = first; index < last; ++index) {
        const auto i = c.matches[index];
        const auto& file = entries[i];
        const auto& info = c.disk_history->labels.at(i);
        c.ui->table_next_row(c.ui->user);
        Cell(c, info.date.empty() ? PathUtf8(file.filename()) : info.date);
        Cell(c, info.map.empty() ? "-" : info.map);
        Cell(c, info.damage ? Grouped(*info.damage) : "-");
        Cell(c, info.interrupted || (info.partial && !info.local_observation)
            ? info.players + "  " + T(c, "warning.partial", "Incomplete encounter") : info.players);
        c.ui->table_next_column(c.ui->user);
        const auto button = open + "###history-open-" + std::to_string(i);
        if (c.ui->button_enabled(c.ui->user, StringView(button), 0, 0, !busy)) {
            c.pendingRemoval.clear();
            RequestImport(c, PathUtf8(file));
        }
        c.ui->table_next_column(c.ui->user);
        if (!info.can_remove) continue;
        const auto erase = remove + "###history-remove-" + std::to_string(i);
        if (c.ui->button_enabled(c.ui->user, StringView(erase), 0, 0, !busy && !scanning))
            c.pendingRemoval = file;
    }
    c.ui->end_table(c.ui->user);
}

void RemoveExpiredDocuments(Context& c, const std::vector<std::filesystem::path>& expired) {
    if (c.history.empty()) return;
    const auto current = c.history[c.selected];
    const auto reference = c.history[c.comparison];
    if (!std::erase_if(c.history, [&](const auto& doc) {
            return std::find(expired.begin(), expired.end(), doc->path) != expired.end();
        })) return;

    const auto selected = std::find(c.history.begin(), c.history.end(), current);
    const auto comparison = std::find(c.history.begin(), c.history.end(), reference);
    if (selected == c.history.end()) {
        ResetSelection(c);
        c.selected = 0;
    } else {
        c.selected = static_cast<std::size_t>(selected - c.history.begin());
        if (comparison == c.history.end()) {
            ReleaseComparison(c);
            DiscardSheet(c, c.sheets[9]);
        }
    }
    c.comparison = comparison == c.history.end() ? c.selected :
        static_cast<std::size_t>(comparison - c.history.begin());
}

void CABBIRD_CALL Draw(void* raw, const CabbirdUiServiceV1*) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        c.icons.Frame(c.textures);
        LiveOverlay(c);
        if (c.hasExpired.exchange(false)) {
            std::vector<std::filesystem::path> expired;
            {
                std::scoped_lock lock(c.mutex);
                expired.swap(c.expired);
            }
            RemoveExpiredDocuments(c, expired);
        }
        CabbirdWindowStateV1 state{sizeof(state)};
        if (!c.window.id || !Succeeded(c.windows->state(c.windows->user, c.window, &state)) || !state.open) {
            c.reportWasOpen = false;
            return;
        }
        std::int32_t visible{};
        if (!Succeeded(c.windows->begin(c.windows->user, c.window, 0, &visible))) return;
        struct End { Context& c; ~End() { static_cast<void>(c.windows->end(c.windows->user, c.window)); } } end{c};
        if (!visible) return;
        if (std::exchange(c.reportRequested, false) && c.core && c.core->log)
            c.core->log(c.core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView("DamageStats: report visible"));
        if (!c.ui->begin_tab_bar(c.ui->user, StringView("stats-view"), 0)) return;
        struct Tabs {
            Context& c;
            bool archive{};
            ~Tabs() {
                if (archive) c.ui->end_tab_item(c.ui->user);
                c.ui->end_tab_bar(c.ui->user);
            }
        } tabs{c};
        if (!std::exchange(c.reportWasOpen, true) && !c.requestedFight) {
            const auto rows = c.ranking.load();
            if (rows && !rows->empty()) OpenFightReport(c, rows->back().get());
        }
        ResolveFightReport(c);
        if (c.ui->begin_tab_item(c.ui->user, StringView(T(c, "live.title", "Damage meter")), nullptr,
                c.openLive ? CABBIRD_UI_TAB_ITEM_V1_SET_SELECTED : 0, 1)) {
            c.openLive = false;
            DrawMeter(c);
            c.ui->end_tab_item(c.ui->user);
        }
        if (c.ui->slider_float && c.ui->begin_tab_item(c.ui->user, StringView(T(c, "live.layout", "HUD layout")), nullptr, 0, 1)) {
            bool changed = c.ui->slider_float(c.ui->user, StringView(T(c, "live.x", "Horizontal position %")), &c.x, 0, 100) != 0;
            changed |= c.ui->slider_float(c.ui->user, StringView(T(c, "live.y", "Vertical position %")), &c.y, 0, 100) != 0;
            changed |= c.ui->slider_float(c.ui->user, StringView(T(c, "live.zoom", "Scale")), &c.zoom, 0.6f, 2) != 0;
            if (changed) SavePaths(c);
            c.ui->end_tab_item(c.ui->user);
        }
        tabs.archive = c.ui->begin_tab_item(c.ui->user, StringView(T(c, "live.archive", "History and replay")), nullptr, c.openReport ? CABBIRD_UI_TAB_ITEM_V1_SET_SELECTED : 0, 1) != 0;
        if (!tabs.archive) return;
        c.openReport = false;
        std::shared_ptr<const Document> imported;
        damage_stats::Error error;
        damage_stats::Error export_error;
        bool busy, exported;
        std::string pngSaved;
        {
            std::scoped_lock lock(c.mutex);
            imported = std::move(c.imported);
            error = c.error;
            busy = c.importing || c.exporting;
            exported = c.exported;
            pngSaved = c.pngSaved;
            export_error = c.export_error;
        }
        if (imported) {
            ResetSelection(c);
            auto existing = std::find_if(c.history.begin(), c.history.end(), [&](const auto& document) {
                return document->path == imported->path;
            });
            if (existing == c.history.end() && !imported->previewStart && c.selected < c.history.size() &&
                c.history[c.selected]->previewStart) {
                std::scoped_lock lock(c.recordingsMutex);
                const auto it = c.savedReports.find(c.history[c.selected]->previewStart);
                if (it != c.savedReports.end() && Utf8Path(it->second) == imported->path)
                    existing = c.history.begin() + c.selected;
            }
            if (existing != c.history.end()) {
                c.selected = static_cast<std::size_t>(existing - c.history.begin());
                *existing = std::move(imported);
            } else {
                if (c.history.size() == 8) {
                    c.history.erase(c.history.begin());
                    if (c.comparison > 0) --c.comparison;
                }
                c.history.push_back(std::move(imported));
                c.selected = c.history.size() - 1;
            }
        }
        if (Button(c, "history.files", "Import / export")) c.fileTools = !c.fileTools;
        if (c.fileTools && c.ui->input_text(c.ui->user, StringView(T(c, "import.path", "Encounter file path")), c.path.data(), c.path.size(), 0))
            SavePaths(c);
        if (c.fileTools && Button(c, "import.open", "Import archive", !busy)) RequestImport(c, PathText(c.path.data()));
        else Failures(c, error);
        DrawHistory(c, busy);
        if (c.history.empty()) {
            if (c.requestedFight && !busy && c.saveFailed) Text(c,T(c,"error.file","Could not open the archive"));
            return;
        }
        c.selected = (std::min)(c.selected, c.history.size() - 1);
        if (Button(c, "history.previous", "Previous encounter", !busy && c.selected > 0)) { CancelReportFollow(c); --c.selected; ResetSelection(c); }
        c.ui->same_line(c.ui->user, 0, -1);
        if (Button(c, "history.next", "Next encounter", !busy && c.selected + 1 < c.history.size())) { CancelReportFollow(c); ++c.selected; ResetSelection(c); }
        const auto& document = *c.history[c.selected];
        c.ui->same_line(c.ui->user, 0, -1);
        if (Button(c, "report.save", "Save PNG", !busy)) RequestExport(c, document, true);
        if (document.previewStart) {
            c.ui->same_line(c.ui->user, 0, -1);
            if (Button(c, "report.refresh", "Refresh snapshot", !busy)) {
                c.requestedFight = document.previewStart;
                c.previewRequest = document.previewStart;
            }
        }
        auto heading=document.meta.date.empty() ? document.name : document.meta.date + "  " + document.meta.players;
        if (!document.previewStart && !document.encounter.interrupted &&
            (!document.encounter.partial || document.encounter.local_observation))
            heading += "    ·    "+T(c,"report.finished","Battle ended");
        Text(c,heading);
        if (c.fileTools && c.ui->input_text(c.ui->user, StringView(T(c, "export.path", "Output .azurfight path")),
                             c.destination.data(), c.destination.size(), 0)) SavePaths(c);
        if (c.fileTools && Button(c, "export.save", "Export archive", !busy && c.destination[0] && !document.previewStart)) RequestExport(c, document);
        else if (exported && !pngSaved.empty()) c.ui->text_wrapped(c.ui->user, StringView(pngSaved));
        else if (exported) Text(c, T(c, "export.done", "Archive saved"));
        else Failures(c, export_error);
        const auto& e = document.encounter;
        CoverageWarnings(c, e);
        if (!c.ui->begin_tab_bar(c.ui->user, StringView("damage-tabs"), 0)) return;
        for (auto& sheet : c.sheets) sheet.presented = false;
        for (auto& sheet : c.moreUnits) sheet.presented = false;
        const auto tab = [&](std::string_view key, std::string_view english, auto draw, std::uint32_t flags = 0) {
            if (c.selectedSection == key) {
                flags = CABBIRD_UI_TAB_ITEM_V1_SET_SELECTED;
                c.selectedSection.clear();
            }
            if (c.ui->begin_tab_item(c.ui->user, StringView(T(c, key, english)), nullptr, flags, 1)) {
                if (c.activeTab != key) {
                    c.activeTab = key;
                    for (auto& sheet : c.sheets) sheet.started = {};
                    for (auto& sheet : c.moreUnits) sheet.started = {};
                }
                draw(); c.ui->end_tab_item(c.ui->user);
            }
        };
        tab("tab.overview", "Overview", [&] {
            if (!DrawOverview(c, document)) Summary(c, e);
            OverviewSections(c,e);
        }, std::exchange(c.showOverview,false) ? CABBIRD_UI_TAB_ITEM_V1_SET_SELECTED : 0);
        tab("tab.players", "Players", [&] { Players(c,e); });
        tab("tab.details", "Damage details", [&] { Details(c, e); },
            std::exchange(c.select_details, false) ? CABBIRD_UI_TAB_ITEM_V1_SET_SELECTED : 0);
        tab("tab.timeline", "Timeline", [&] { Timeline(c, e); });
        tab("tab.log", "Event log", [&] { EventLog(c, e); },
            (c.jumpEvent || c.open_events) ? CABBIRD_UI_TAB_ITEM_V1_SET_SELECTED : 0);
        tab("tab.actions", "Actions", [&] { Actions(c, e); });
        tab("tab.buffs", "Buff coverage", [&] { Buffs(c, e); });
        if (!e.settlements.empty()) tab("tab.official", "Official totals", [&] { Official(c, e); });
        tab("tab.builds", "Build snapshots", [&] { Builds(c, e); });
        tab("tab.compare", "Comparison", [&] { Comparison(c, e); });
        c.ui->end_tab_bar(c.ui->user);
    } catch (...) { Log(c, "DamageStats window draw failed"); }
}

CabbirdStatusV1 BindConfig(Context& c, const CabbirdHostApiV1* host) {
    const auto* config = Query<CabbirdConfigServiceV1>(host, CABBIRD_CONFIG_SERVICE_V1_ID);
    if (!config || !config->register_schema || !config->read || !config->write_atomic)
        return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
    const auto path_schema = Json{{"type", "string"}, {"maxLength", c.path.size() - 1}};
    const auto schema = Json{{"type", "object"}, {"properties", {{"path", path_schema}, {"destination", path_schema},
                                                                  {"recorder", {{"type", "string"}, {"maxLength", 32}}},
                                                                  {"history_folder", path_schema}, {"live", {{"type", "boolean"}}},
                             {"overlay", {{"type", "boolean"}}}, {"x", {{"type", "number"}}},
                             {"y", {{"type", "number"}}}, {"zoom", {{"type", "number"}}}}},
                             {"required", {"path"}}, {"additionalProperties", false}}.dump();
    CabbirdGenerationHandleV1 handle{};
    const auto registered = config->register_schema(config->user, StringView("damage-stats-settings"), 1,
        {reinterpret_cast<const std::uint8_t*>(schema.data()), schema.size()}, &handle);
    if (!Succeeded(registered)) return registered;
    c.save.Bind(host, config, "damage-stats-settings", 1);
    const auto default_history = PathUtf8(HistoryDefault());
    if (default_history.size() < c.history_folder.size())
        std::memcpy(c.history_folder.data(), default_history.c_str(), default_history.size() + 1);
    std::size_t size{};
    std::uint32_t version{};
    const auto status = config->read(config->user, StringView("damage-stats-settings"), &version, {nullptr, 0}, &size);
    if ((Succeeded(status) || status.code == CABBIRD_STATUS_V1_BUFFER_TOO_SMALL) && version == 1 && size && size <= 65536) {
        std::string bytes(size, '\0');
        if (Succeeded(config->read(config->user, StringView("damage-stats-settings"), &version,
            {reinterpret_cast<std::uint8_t*>(bytes.data()), bytes.size()}, &size)) && size <= bytes.size()) {
            const auto json = Json::parse(bytes.begin(), bytes.begin() + size, nullptr, false);
            if (json.is_object()) {
                const auto loadPath = [&](auto& data, const char* key) {
                    const auto it = json.find(key);
                    if (it == json.end() || !it->is_string()) return;
                    const auto& path = it->template get_ref<const std::string&>();
                    if (path.size() < data.size()) std::memcpy(data.data(), path.c_str(), path.size() + 1);
                };
                loadPath(c.path, "path"); loadPath(c.destination, "destination");
                loadPath(c.history_folder, "history_folder");
                if (json.contains("recorder") && json["recorder"].is_string())
                    c.recorder = json["recorder"].get<std::string>();
                if (json.contains("overlay") && json["overlay"].is_boolean()) c.overlay = json["overlay"].get<bool>();
                const auto slider = [&](const char* key, float& field, float low, float high) {
                    if (json.contains(key) && json[key].is_number()) field = std::clamp(json[key].get<float>(), low, high);
                };
                slider("x", c.x, 0, 100); slider("y", c.y, 0, 100); slider("zoom", c.zoom, 0.6f, 2);
                if (json.contains("live") && json["live"].is_boolean()) c.enabled = json["live"].get<bool>();
            }
        }
    }
    return Ok();
}

CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output) return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        c->input = Query<CabbirdInputServiceV1>(host, CABBIRD_INPUT_SERVICE_V1_ID);
        c->entities = Query<CabbirdUnityEntitiesServiceV1>(host, CABBIRD_UNITY_ENTITIES_SERVICE_V1_ID);
        c->il2cpp = Query<CabbirdIl2CppServiceV1>(host, CABBIRD_IL2CPP_SERVICE_V1_ID);
        if (c->entities && (!c->entities->entity_count || !c->entities->entity_at)) c->entities = nullptr;
        if (c->il2cpp && !c->il2cpp->with_runtime) c->il2cpp = nullptr;
        c->ui = Query<CabbirdUiServiceV1>(host, CABBIRD_UI_SERVICE_V1_ID);
        c->windows = Query<CabbirdWindowServiceV1>(host, CABBIRD_WINDOW_SERVICE_V1_ID);
        c->scheduler = Query<CabbirdSchedulerServiceV1>(host, CABBIRD_SCHEDULER_SERVICE_V1_ID);
        c->core = Query<CabbirdCoreServiceV1>(host, CABBIRD_CORE_SERVICE_V1_ID);
        if (c->core && c->core->plugin_directory) {
            std::size_t size{};
            const auto query = c->core->plugin_directory(c->core->user, nullptr, &size);
            if (size && (Succeeded(query) || query.code == CABBIRD_STATUS_V1_BUFFER_TOO_SMALL)) {
                std::string directory(size, '\0');
                if (Succeeded(c->core->plugin_directory(c->core->user, directory.data(), &size))) {
                    const auto package = Utf8Path(directory.c_str());
                    c->names = damage_stats::LoadNames(package / "assets", c->text.Locale());
                    try { c->icons.Load(package); }
                    catch (const std::exception&) { Log(*c, "DamageStats: optional report icons unavailable"); }
                }
            }
        }
        if (c->names.empty()) Log(*c, "DamageStats: name catalog unavailable, using recorded labels");
        c->live.selfLabel = T(*c, "live.self", "You");
        c->labels = ReportText(*c);
        const auto* textures = Query<CabbirdTextureServiceV1>(host, CABBIRD_TEXTURE_SERVICE_V1_ID);
        if (textures && textures->request && textures->draw && textures->release) c->textures = textures;
        if (!c->ui || !c->ui->text || !c->ui->input_text || !c->ui->button || !c->ui->button_enabled ||
            !c->ui->same_line || !c->ui->checkbox || !c->ui->begin_table || !c->ui->end_table ||
            !c->ui->input_double || !c->ui->filter_match ||
            !c->ui->table_next_column || !c->ui->table_next_row || !c->ui->begin_tab_bar || !c->ui->end_tab_bar ||
            !c->ui->begin_tab_item || !c->ui->end_tab_item || !c->ui->text_wrapped ||
            !c->windows || !c->windows->register_window || !c->windows->release_window ||
            !c->windows->state || !c->windows->begin || !c->windows->end ||
            !c->scheduler || !c->scheduler->schedule) return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        const auto status = BindConfig(*c, host);
        if (!Succeeded(status)) return status;
        if (!damage_stats::IsRecordingId(c->recorder)) {
            c->recorder = damage_stats::NewRecordingId();
            c->newRecorder = true;
        }
        c->recordFolder = PathText(c->history_folder.data());
        c->show_history = 1;
        *output = c.release();
        return Ok();
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}

std::shared_ptr<const damage_stats::Fight> RestoredFight(const damage_stats::Encounter& encounter) {
    auto fight = std::make_shared<damage_stats::Fight>();
    fight->from_archive=true;
    fight->seconds = encounter.seconds.value_or(0);
    if (encounter.damage_curve.size()==fight->curve.size())
        std::copy(encounter.damage_curve.begin(),encounter.damage_curve.end(),fight->curve.begin());
    const auto integer = [](const std::string& value) {
        int id{};
        const auto end = value.data() + value.size();
        const auto result = std::from_chars(value.data(), end, id);
        return result.ec == std::errc{} && result.ptr == end ? id : 0;
    };
    std::map<int, damage_stats::LiveRow> rows;
    for (const auto& event : encounter.timeline) {
        if (event.kind != "hit" || !event.amount || !*event.amount) continue;
        const int id = integer(event.player);
        if (id <= 0) continue;
        auto& row = rows[id];
        row.player = id;
        row.local = !encounter.local_player_id.empty() && event.player==encounter.local_player_id;
        const auto kind = event.actor_kind == "hero" ? damage_stats::SourceKind::Hero :
                          event.actor_kind == "pet" ? damage_stats::SourceKind::Pet : damage_stats::SourceKind::Unknown;
        const auto skill = integer(event.skill_id);
        auto& detail = row.sources[{event.source, skill, event.target_id, kind}];
        detail.target = event.target;
        const auto amount = static_cast<double>(*event.amount);
        detail.damage += amount;
        ++detail.hits;
        if (event.player_name != event.player) row.name = event.player_name;
        row.Credit(kind, skill, amount);
        fight->total += amount;
    }
    if (rows.empty()) return {};
    for (auto& pair : rows) fight->rows.push_back(std::move(pair.second));
    std::stable_sort(fight->rows.begin(), fight->rows.end(), [](const auto& a, const auto& b) {
        return a.total > b.total;
    });
    return fight;
}

void CABBIRD_CALL RestoreLatest(void* raw, CabbirdGenerationHandleV1) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        std::string folder;
        {
            std::scoped_lock lock(c.recordingsMutex);
            folder = c.recordFolder;
        }
        damage_stats::PruneRecordings(Utf8Path(folder), std::chrono::system_clock::now(), nullptr, c.recorder);
        const auto list = damage_stats::ListHistory(Utf8Path(folder), Cancelled, &c);
        for (const auto& path : list.entries) {
            if (Cancelled(&c) || c.ranking.load()) return;
            const auto archive = damage_stats::ReadEncounter(path, Cancelled, &c, &c.names);
            if (archive.error != damage_stats::Error::None || !archive.encounter.local_observation) continue;
            const auto fight = RestoredFight(archive.encounter);
            if (!fight) continue;
            std::shared_ptr<const damage_stats::Fights> empty;
            std::scoped_lock lock(c.recordingsMutex);
            if (c.ranking.compare_exchange_strong(empty, std::make_shared<const damage_stats::Fights>(damage_stats::Fights{fight}))) {
                c.savedStart = 0;
                c.savedPath = PathUtf8(path);
            }
            return;
        }
    } catch (...) { Log(c, "DamageStats: cannot restore latest encounter"); }
}

CabbirdStatusV1 CABBIRD_CALL Start(void* raw) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        c.stopping = false;
        c.unavailable = false;
        c.nextSampleAttempt = {};
        c.nextCleanup = std::chrono::steady_clock::now() + (c.enabled ? std::chrono::minutes(1) : std::chrono::minutes(0));
        const auto title = T(c, "window.title", "Damage Replay Viewer");
        CabbirdWindowSpecV1 spec{};
        spec.struct_size = sizeof(spec);
        spec.id = StringView("damage-stats"); spec.title = StringView(title);
        spec.initial_width = 1200; spec.initial_height = 920;
        spec.minimum_width = 420; spec.minimum_height = 240;
        spec.maximum_width = 8192; spec.maximum_height = 8192; spec.default_open = 0;
        const auto status = c.windows->register_window(c.windows->user, &spec, &c.window);
        if (Succeeded(status) && c.newRecorder) {
            SavePaths(c);
            c.newRecorder = false;
        }
        if (Succeeded(status) && c.enabled) {
            CabbirdGenerationHandleV1 task{};
            if (!Succeeded(c.scheduler->schedule(c.scheduler->user, 0, RestoreLatest, &c, &task)))
                Log(c, "DamageStats: cannot schedule history restore");
        }
        return status;
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}

CabbirdStatusV1 CABBIRD_CALL Stop(void* raw, std::uint32_t) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        c.stopping = true;
        c.live.Close("stop");
        QueueFights(c);
        WriteFights(&c, {});
        {
            std::scoped_lock lock(c.mutex);
            c.pending_path.clear();
            c.export_path.clear();
            c.importing = false;
            c.exporting = false;
        }
        auto status = c.save.Flush() ? Ok() : Status(CABBIRD_STATUS_V1_FAILED);
        c.boardJob.store({});
        ReleaseBoard(c,c.liveBoard);
        ReleaseBoard(c,c.nextLive);
        c.icons.Release(c.textures);
        ResetSelection(c);
        if (c.window.id) {
            const auto released = c.windows->release_window(c.windows->user, c.window);
            if (Succeeded(released) || released.code == CABBIRD_STATUS_V1_NOT_FOUND) c.window = {};
            else status = released;
        }
        return status;
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}

void CABBIRD_CALL Unload(void* raw) noexcept { try { delete static_cast<Context*>(raw); } catch (...) {} }
} // namespace

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1* d) {
    if (!d || d->struct_size < sizeof(*d) || d->api_major != CABBIRD_PLUGIN_API_V1_MAJOR)
        return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {}};
    *d = {sizeof(*d), CABBIRD_PLUGIN_API_V1_MAJOR, CABBIRD_PLUGIN_API_V1_MINOR,
          StringView("carolbcsi.damage-stats"), StringView("Damage Replay Viewer"), StringView("CarolBicsi"), StringView("0.3.4"),
          Load, Start, Stop, Unload, Update, Draw};
    return Ok();
}
