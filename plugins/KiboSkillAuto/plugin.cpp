#include "cabbird/sdk/plugin.h"
#include "cabbird/sdk/config_save_queue.hpp"
#include "cabbird/sdk/cpp.hpp"
#include "cabbird/sdk/localization.hpp"
#include "cabbird/sdk/services/core.h"
#include "cabbird/sdk/services/game_lifecycle.h"
#include "cabbird/sdk/services/json.h"
#include "cabbird/sdk/services/platform.h"
#include "cabbird/sdk/services/ui.h"

#include "embedded_lua.generated.hpp"
#include "lua_bridge.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace cabbird::sdk;
using namespace ksa;

constexpr auto kPluginId = "mayuzumi.kibo-skill-auto";
constexpr auto kPluginName = "Kibo Skill Auto";
constexpr auto kPluginAuthor = "mayuzumi";
constexpr auto kPluginVersion = "1.0.0";
constexpr auto kConfigId = "kibo-skill-auto-settings";
constexpr std::uint32_t kConfigVersion = 1;
constexpr auto kOverrideScriptPath = "override.lua";
constexpr auto kDungeonDiagPath = "dungeon_scan.txt";
constexpr std::size_t kMaxOverrideBytes = 512u * 1024u;

constexpr auto kSchema =
    R"({"type":"object","required":["dungeonKeyword","dungeonIdOverride","enterMode","excludeWorking","allowDuplicateSpecies","swapDelay","enterWait","castDelay","exitWait","stallLimit"],"additionalProperties":false,"properties":{"farmMode":{"type":"integer","minimum":0,"maximum":1},"dungeonKeyword":{"type":"string","maxLength":120},"dungeonIdOverride":{"type":"integer","minimum":0,"maximum":2000000000},"enterMode":{"type":"integer","minimum":0,"maximum":3},"excludeWorking":{"type":"integer","minimum":0,"maximum":1},"allowDuplicateSpecies":{"type":"integer","minimum":0,"maximum":1},"swapDelay":{"type":"number","minimum":0.05,"maximum":10.0},"enterWait":{"type":"number","minimum":0.10,"maximum":20.0},"castDelay":{"type":"number","minimum":0.02,"maximum":10.0},"exitWait":{"type":"number","minimum":0.20,"maximum":20.0},"stallLimit":{"type":"integer","minimum":1,"maximum":20},"showDebugTab":{"type":"integer","minimum":0,"maximum":1}}})";

struct Settings {
    int farmMode{0};  // 0=Daily Entrust (Lv1), 1=Abyss (Suliu I fast retry)
    // Default Lv1 daily material entrust keyword (UTF-8 encoded game table name).
    std::string dungeonKeyword{"\xE9\x93\xB6\xE5\x85\x89\xE9\x97\xAA\xE9\x97\xAA"};  // i18n-data
    std::uint32_t dungeonIdOverride{0};
    int enterMode{0};  // 0=auto, 1=MultiCampaign, 2=EnterEntrust, 3=CampaignCreate
    int excludeWorking{1};
    int allowDuplicateSpecies{1};
    float swapDelay{0.35f};
    float enterWait{0.80f};
    float castDelay{0.15f};
    float exitWait{1.00f};
    std::uint32_t stallLimit{3};
    int showDebugTab{0};  // Default hidden; user can enable from Control tab.
};

std::string EscapeJsonString(std::string_view sv) {
    std::string out;
    out.reserve(sv.size() + 8);
    for (unsigned char c : sv) {
        switch (c) {
            case '\\': out.append("\\\\"); break;
            case '"': out.append("\\\""); break;
            case '\b': out.append("\\b"); break;
            case '\f': out.append("\\f"); break;
            case '\n': out.append("\\n"); break;
            case '\r': out.append("\\r"); break;
            case '\t': out.append("\\t"); break;
            default:
                if (c < 0x20) {
                    char b[8]{};
                    std::snprintf(b, sizeof(b), "\\u%04x", static_cast<unsigned>(c));
                    out.append(b);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

std::string EscapeLuaString(std::string_view sv) {
    std::string out;
    out.reserve(sv.size() + 8);
    for (unsigned char c : sv) {
        switch (c) {
            case '\\': out.append("\\\\"); break;
            case '"': out.append("\\\""); break;
            case '\n': out.append("\\n"); break;
            case '\r': out.append("\\r"); break;
            case '\t': out.append("\\t"); break;
            case '\0': break;
            default: out.push_back(static_cast<char>(c)); break;
        }
    }
    return out;
}

template <class Fn>
struct ScopeExit final {
    Fn fn;
    bool active{true};
    explicit ScopeExit(Fn f) noexcept : fn(std::move(f)) {}
    ~ScopeExit() noexcept {
        if (active) fn();
    }
    ScopeExit(const ScopeExit&) = delete;
    ScopeExit& operator=(const ScopeExit&) = delete;
};

template <class Fn>
ScopeExit<Fn> MakeScopeExit(Fn f) noexcept {
    return ScopeExit<Fn>(std::move(f));
}

std::string SerializeSettings(const Settings& s) {
    const std::string kw = EscapeJsonString(s.dungeonKeyword);
    char tail[384]{};
    const int n = std::snprintf(
        tail, sizeof(tail),
        R"(","dungeonIdOverride":%u,"enterMode":%d,"excludeWorking":%d,"allowDuplicateSpecies":%d,"swapDelay":%.2f,"enterWait":%.2f,"castDelay":%.2f,"exitWait":%.2f,"stallLimit":%u,"showDebugTab":%d})",
        static_cast<unsigned>(s.dungeonIdOverride),
        std::clamp(s.enterMode, 0, 3),
        s.excludeWorking ? 1 : 0,
        s.allowDuplicateSpecies ? 1 : 0,
        std::clamp(s.swapDelay, 0.05f, 10.0f),
        std::clamp(s.enterWait, 0.10f, 20.0f),
        std::clamp(s.castDelay, 0.02f, 10.0f),
        std::clamp(s.exitWait, 0.20f, 20.0f),
        static_cast<unsigned>(std::clamp(s.stallLimit, 1u, 20u)),
        s.showDebugTab ? 1 : 0);
    if (n <= 0 || static_cast<std::size_t>(n) >= sizeof(tail)) {
        return "{}";
    }
    std::string out;
    out.reserve(40 + kw.size() + static_cast<std::size_t>(n));
    out.append(s.farmMode ? R"({"farmMode":1,"dungeonKeyword":")" : R"({"farmMode":0,"dungeonKeyword":")");
    out.append(kw);
    out.append(tail, static_cast<std::size_t>(n));
    return out;
}

class JsonHandle final {
public:
    explicit JsonHandle(const CabbirdJsonServiceV1* svc = nullptr, CabbirdGenerationHandleV1 h = {}) noexcept
        : svc_(svc), handle_(h) {}
    ~JsonHandle() { Reset(); }
    JsonHandle(const JsonHandle&) = delete;
    JsonHandle& operator=(const JsonHandle&) = delete;

    void Reset() noexcept {
        if (svc_ && svc_->release && handle_.id) {
            static_cast<void>(svc_->release(svc_->user, handle_));
            handle_ = {};
        }
    }
    CabbirdGenerationHandleV1 Raw() const noexcept { return handle_; }

private:
    const CabbirdJsonServiceV1* svc_{};
    CabbirdGenerationHandleV1 handle_{};
};

bool ReadJsonNumber(const CabbirdJsonServiceV1* json, CabbirdGenerationHandleV1 root, const char* key,
                    double& out_val) {
    CabbirdGenerationHandleV1 child{};
    if (!Succeeded(json->object_find(json->user, root, StringView(key), &child)) || !child.id) return false;
    JsonHandle guard(json, child);
    std::uint32_t kind{};
    if (!Succeeded(json->kind(json->user, child, &kind))) return false;
    if (kind == CABBIRD_JSON_V1_NUMBER) {
        return Succeeded(json->number_value(json->user, child, &out_val));
    }
    if (kind == CABBIRD_JSON_V1_BOOLEAN && json->boolean_value) {
        int32_t bv = 0;
        if (Succeeded(json->boolean_value(json->user, child, &bv))) {
            out_val = bv ? 1.0 : 0.0;
            return true;
        }
    }
    return false;
}

bool ReadJsonBool(const CabbirdJsonServiceV1* json, CabbirdGenerationHandleV1 root, const char* key,
                  bool& out_val) {
    double d = 0.0;
    if (!ReadJsonNumber(json, root, key, d)) return false;
    out_val = (d != 0.0);
    return true;
}

bool ReadJsonString(const CabbirdJsonServiceV1* json, CabbirdGenerationHandleV1 root, const char* key,
                    std::string& out_val) {
    if (!json->string_value) return false;
    CabbirdGenerationHandleV1 child{};
    if (!Succeeded(json->object_find(json->user, root, StringView(key), &child)) || !child.id) return false;
    JsonHandle guard(json, child);
    std::uint32_t kind{};
    if (!Succeeded(json->kind(json->user, child, &kind)) || kind != CABBIRD_JSON_V1_STRING) return false;
    std::size_t size = 0;
    const auto probe = json->string_value(json->user, child, nullptr, &size);
    if ((!Succeeded(probe) && probe.code != CABBIRD_STATUS_V1_BUFFER_TOO_SMALL) || size == 0 || size > 65536) {
        return false;
    }
    std::string buf(size, '\0');
    if (!Succeeded(json->string_value(json->user, child, buf.data(), &size))) return false;
    if (size > 0 && size <= buf.size() && buf[size - 1] == '\0') {
        buf.resize(size - 1);
    } else {
        buf.resize((std::min)(size, buf.size()));
    }
    out_val = std::move(buf);
    return true;
}

void ParseSettings(const CabbirdJsonServiceV1* json, std::string_view doc, Settings& out) {
    if (!json || !json->parse || !json->release || !json->object_find || !json->kind) return;
    CabbirdGenerationHandleV1 root_h{};
    if (!Succeeded(json->parse(json->user, StringView(doc), &root_h)) || !root_h.id) return;
    JsonHandle root(json, root_h);

    std::string s;
    if (ReadJsonString(json, root.Raw(), "dungeonKeyword", s) && s.size() <= 120) out.dungeonKeyword = std::move(s);
    double d = 0.0;
    if (ReadJsonNumber(json, root.Raw(), "farmMode", d)) out.farmMode = (d != 0.0) ? 1 : 0;
    if (ReadJsonNumber(json, root.Raw(), "dungeonIdOverride", d) && d >= 0.0 && d <= 2000000000.0) {
        out.dungeonIdOverride = static_cast<std::uint32_t>(d);
    }
    if (ReadJsonNumber(json, root.Raw(), "enterMode", d)) out.enterMode = std::clamp(static_cast<int>(d), 0, 3);
    if (ReadJsonNumber(json, root.Raw(), "excludeWorking", d)) out.excludeWorking = (d != 0.0) ? 1 : 0;
    if (ReadJsonNumber(json, root.Raw(), "allowDuplicateSpecies", d)) out.allowDuplicateSpecies = (d != 0.0) ? 1 : 0;
    if (ReadJsonNumber(json, root.Raw(), "swapDelay", d)) out.swapDelay = std::clamp(static_cast<float>(d), 0.05f, 10.0f);
    if (ReadJsonNumber(json, root.Raw(), "enterWait", d)) out.enterWait = std::clamp(static_cast<float>(d), 0.10f, 20.0f);
    if (ReadJsonNumber(json, root.Raw(), "castDelay", d)) out.castDelay = std::clamp(static_cast<float>(d), 0.02f, 10.0f);
    if (ReadJsonNumber(json, root.Raw(), "exitWait", d)) out.exitWait = std::clamp(static_cast<float>(d), 0.20f, 20.0f);
    if (ReadJsonNumber(json, root.Raw(), "stallLimit", d)) {
        out.stallLimit = static_cast<std::uint32_t>(std::clamp(static_cast<int>(d), 1, 20));
    }
    if (ReadJsonNumber(json, root.Raw(), "showDebugTab", d)) out.showDebugTab = (d != 0.0) ? 1 : 0;
}

struct WorkflowRow {
    std::string batch;
    std::string slot1;
    std::string slot2;
    std::string slot3;
    std::string runs;
};

struct CatalogRow {
    std::string name;
    std::string petId;
    std::string progress;
    std::string remaining;
    std::string idle;
    std::string working;
};

struct DisplaySnapshot {
    bool luaStarted{false};
    bool luaInstalled{false};
    bool luaUsingOverride{false};
    bool running{false};
    bool inDungeon{false};
    bool inAbyss{false};
    bool abyssUnlocked{false};
    int farmMode{0};
    bool loadingDone{false};
    bool ctrlValid{false};
    std::string phase{"IDLE"};
    std::string phaseDetail;
    std::string activeBatchDesc;
    std::string lastError;

    int runsCompleted{0};
    int castsConfirmed{0};
    int stallCount{0};

    int resolvedDungeonId{0};
    std::string resolvedDungeonName;
    std::string resolvedDungeonKind;
    int resolvedEnterMode{0};
    std::string dungeonDiag;

    int catalogTotal{0};
    int doneCount{0};
    int todoCount{0};
    int missingCount{0};
    int totalBatches{0};
    int totalRuns{0};
    int totalPets{0};
    int idlePets{0};
    int workingPets{0};

    std::vector<WorkflowRow> workflow;
    std::vector<CatalogRow> catalog;
    std::vector<std::string> logs;
};

std::vector<std::string> SplitLines(std::string_view text) {
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start <= text.size()) {
        const auto pos = text.find('\n', start);
        if (pos == std::string_view::npos) {
            if (start < text.size()) {
                std::string line(text.substr(start));
                if (!line.empty() && line.back() == '\r') line.pop_back();
                lines.push_back(std::move(line));
            }
            break;
        }
        std::string line(text.substr(start, pos - start));
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) lines.push_back(std::move(line));
        start = pos + 1;
    }
    return lines;
}

std::vector<std::string> SplitTabs(std::string_view line) {
    std::vector<std::string> cols;
    std::size_t start = 0;
    while (start <= line.size()) {
        const auto pos = line.find('\t', start);
        if (pos == std::string_view::npos) {
            cols.emplace_back(line.substr(start));
            break;
        }
        cols.emplace_back(line.substr(start, pos - start));
        start = pos + 1;
    }
    return cols;
}

void ParseWorkflowTsv(std::string_view tsv, std::vector<WorkflowRow>& out) {
    out.clear();
    for (const auto& line : SplitLines(tsv)) {
        auto cols = SplitTabs(line);
        if (cols.size() < 5) continue;
        out.push_back({std::move(cols[0]), std::move(cols[1]), std::move(cols[2]),
                       std::move(cols[3]), std::move(cols[4])});
    }
}

void ParseCatalogTsv(std::string_view tsv, std::vector<CatalogRow>& out) {
    out.clear();
    for (const auto& line : SplitLines(tsv)) {
        auto cols = SplitTabs(line);
        if (cols.size() < 6) continue;
        out.push_back({std::move(cols[0]), std::move(cols[1]), std::move(cols[2]),
                       std::move(cols[3]), std::move(cols[4]), std::move(cols[5])});
    }
}

enum class Action : std::uint32_t {
    None = 0,
    Scan = 1,
    SearchDungeon = 2,
    Start = 3,
    Stop = 4,
    StepSwap = 5,
    StepEnter = 6,
    StepCast = 7,
    StepExit = 8,
    ReloadLua = 9,
    RefreshTables = 10,
    StepActivate = 11,
    StepRetry = 12,
};

struct Context {
    explicit Context(const CabbirdHostApiV1* host) : text(host) {}

    Localizer text;
    const CabbirdCoreServiceV1* core{};
    const CabbirdUiServiceV1* ui{};
    const CabbirdWindowServiceV1* windows{};
    const CabbirdConfigServiceV1* config{};
    const CabbirdJsonServiceV1* json{};
    const CabbirdStorageServiceV1* storage{};
    const CabbirdIl2CppServiceV1* il2cpp{};
    const CabbirdIl2CppServiceV2* il2cppV2{};
    const CabbirdGameLifecycleServiceV1* lifecycle{};
    ConfigSaveQueue saves;

    CabbirdGenerationHandleV1 window{};
    CabbirdGenerationHandleV1 cleanup{};
    std::atomic_bool running{false};

    std::mutex settings_mutex;
    Settings settings;
    std::atomic_bool config_dirty{true};

    std::mutex view_mutex;
    int viewMode{0};
    std::string filterKw;
    std::atomic_bool table_dirty{true};

    // UI-thread buffers for input_text and collapsible guide
    bool ui_buffers_init{false};
    bool show_guide{false};
    std::array<char, 128> dungeon_kw_buf{};
    std::array<char, 128> filter_kw_buf{};

    // Queued actions from Draw -> GameUpdate
    std::mutex action_mutex;
    std::vector<Action> pending_actions;

    std::mutex display_mutex;
    DisplaySnapshot display;

    // Game-domain state (accessed only inside with_runtime_v2)
    LuaBridge lua;
    bool lua_installed{false};
    bool lua_using_override{false};
    double refresh_timer{0.0};
    double idle_tick_timer{0.0};
    double lua_check_timer{0.0};
    double install_retry_timer{0.0};
    DisplaySnapshot game_disp;
};

CabbirdStatusV1 Status(std::uint32_t code) noexcept { return {code, 0, {}}; }

void Log(Context& c, std::uint32_t level, std::string_view msg) noexcept {
    try {
        if (c.core && c.core->log) {
            c.core->log(c.core->user, level, StringView(msg));
        }
    } catch (...) {}
}

void EnqueueAction(Context& c, Action act) {
    std::scoped_lock lock(c.action_mutex);
    c.pending_actions.push_back(act);
}

std::string LoadLuaScriptSource(Context& c, bool& using_override_out) {
    if (c.storage && c.storage->read) {
        std::size_t size = 0;
        const auto probe = c.storage->read(c.storage->user, StringView(kOverrideScriptPath), {}, &size);
        if ((Succeeded(probe) || probe.code == CABBIRD_STATUS_V1_BUFFER_TOO_SMALL) &&
            size > 0 && size <= kMaxOverrideBytes) {
            std::string raw(size, '\0');
            if (Succeeded(c.storage->read(c.storage->user, StringView(kOverrideScriptPath),
                                          {reinterpret_cast<std::uint8_t*>(raw.data()), raw.size()}, &size)) &&
                size <= raw.size()) {
                raw.resize(size);
                if (raw.find('\0') == std::string::npos) {
                    using_override_out = true;
                    return raw;
                }
            }
        }
    }
    using_override_out = false;
    return std::string(reinterpret_cast<const char*>(kEmbeddedLua), kEmbeddedLuaSize);
}

void PushConfigToLua(Context& c, const CabbirdIl2CppApiV2& api) {
    Settings s;
    {
        std::scoped_lock lock(c.settings_mutex);
        s = c.settings;
    }
    char buf[1024]{};
    const std::string kw = EscapeLuaString(s.dungeonKeyword);
    std::snprintf(
        buf, sizeof(buf),
        "local m=rawget(_G,'KiboSkillAuto'); if not m then return 'missing' end; "
        "m.set_config({farmMode=%d,dungeonKeyword=\"%s\",dungeonIdOverride=%u,enterMode=%d,"
        "excludeWorking=%s,allowDuplicateSpecies=%s,"
        "swapDelay=%.3f,enterWait=%.3f,castDelay=%.3f,exitWait=%.3f,stallLimit=%u}); "
        "return 'ok'",
        s.farmMode ? 1 : 0,
        kw.c_str(),
        static_cast<unsigned>(s.dungeonIdOverride),
        std::clamp(s.enterMode, 0, 3),
        s.excludeWorking ? "true" : "false",
        s.allowDuplicateSpecies ? "true" : "false",
        std::clamp(s.swapDelay, 0.05f, 10.0f),
        std::clamp(s.enterWait, 0.10f, 20.0f),
        std::clamp(s.castDelay, 0.02f, 10.0f),
        std::clamp(s.exitWait, 0.20f, 20.0f),
        static_cast<unsigned>(std::clamp(s.stallLimit, 1u, 20u)));
    static_cast<void>(c.lua.DoString(api, buf, "ksa_cfg"));
}

bool EnsureLuaInstalled(Context& c, const CabbirdIl2CppApiV2& api, bool force_reload, bool verify_alive = true) {
    if (!c.lua.IsLuaStarted(api)) {
        c.game_disp.luaStarted = false;
        c.game_disp.luaInstalled = false;
        c.game_disp.phaseDetail.clear();
        return false;
    }
    c.game_disp.luaStarted = true;

    if (!force_reload && c.lua_installed) {
        if (!verify_alive) {
            return true;
        }
        const auto probe = c.lua.DoString(api, "return rawget(_G,'KiboSkillAuto')~=nil and 'yes' or 'no'", "ksa_chk");
        if (probe.ok && probe.value == "yes") {
            return true;
        }
        c.lua_installed = false;
    }

    bool using_override = false;
    const std::string src = LoadLuaScriptSource(c, using_override);
    const auto res = c.lua.DoString(api, src, "kibo_skill_auto");
    if (!res.ok) {
        c.lua_installed = false;
        c.game_disp.luaInstalled = false;
        c.game_disp.lastError = "Lua install failed: " + res.error;
        Log(c, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, c.game_disp.lastError);
        return false;
    }
    c.lua_installed = true;
    c.lua_using_override = using_override;
    c.game_disp.luaInstalled = true;
    c.game_disp.luaUsingOverride = using_override;
    c.game_disp.lastError.clear();
    c.config_dirty.store(true);
    c.table_dirty.store(true);
    PushConfigToLua(c, api);
    c.config_dirty.store(false);
    Log(c, CABBIRD_CORE_LOG_LEVEL_V1_INFO,
        using_override ? "KiboSkillAuto: Lua module installed (override.lua)"
                       : "KiboSkillAuto: Lua module installed (embedded)");
    return true;
}

void ParseSnapshotJson(Context& c, std::string_view doc, DisplaySnapshot& d) {
    if (!c.json || !c.json->parse || !c.json->release || !c.json->object_find || !c.json->kind) return;
    CabbirdGenerationHandleV1 root_h{};
    if (!Succeeded(c.json->parse(c.json->user, StringView(doc), &root_h)) || !root_h.id) return;
    JsonHandle root(c.json, root_h);

    bool bv = false;
    double dv = 0.0;
    std::string sv;

    if (ReadJsonBool(c.json, root.Raw(), "running", bv)) d.running = bv;
    if (ReadJsonBool(c.json, root.Raw(), "inDungeon", bv)) d.inDungeon = bv;
    if (ReadJsonBool(c.json, root.Raw(), "inAbyss", bv)) d.inAbyss = bv;
    if (ReadJsonBool(c.json, root.Raw(), "abyssUnlocked", bv)) d.abyssUnlocked = bv;
    if (ReadJsonNumber(c.json, root.Raw(), "farmMode", dv)) d.farmMode = static_cast<int>(dv);
    if (ReadJsonBool(c.json, root.Raw(), "loadingDone", bv)) d.loadingDone = bv;
    if (ReadJsonBool(c.json, root.Raw(), "ctrlValid", bv)) d.ctrlValid = bv;

    if (ReadJsonString(c.json, root.Raw(), "phase", sv)) d.phase = std::move(sv);
    if (ReadJsonString(c.json, root.Raw(), "phaseDetail", sv)) d.phaseDetail = std::move(sv);
    if (ReadJsonString(c.json, root.Raw(), "activeBatchDesc", sv)) d.activeBatchDesc = std::move(sv);
    if (ReadJsonString(c.json, root.Raw(), "lastError", sv)) d.lastError = std::move(sv);
    if (ReadJsonString(c.json, root.Raw(), "resolvedDungeonName", sv)) d.resolvedDungeonName = std::move(sv);
    if (ReadJsonString(c.json, root.Raw(), "resolvedDungeonKind", sv)) d.resolvedDungeonKind = std::move(sv);
    if (ReadJsonString(c.json, root.Raw(), "dungeonDiag", sv)) d.dungeonDiag = std::move(sv);

    if (ReadJsonNumber(c.json, root.Raw(), "runsCompleted", dv)) d.runsCompleted = static_cast<int>(dv);
    if (ReadJsonNumber(c.json, root.Raw(), "castsConfirmed", dv)) d.castsConfirmed = static_cast<int>(dv);
    if (ReadJsonNumber(c.json, root.Raw(), "stallCount", dv)) d.stallCount = static_cast<int>(dv);
    if (ReadJsonNumber(c.json, root.Raw(), "resolvedDungeonId", dv)) d.resolvedDungeonId = static_cast<int>(dv);
    if (ReadJsonNumber(c.json, root.Raw(), "resolvedEnterMode", dv)) d.resolvedEnterMode = static_cast<int>(dv);
    if (ReadJsonNumber(c.json, root.Raw(), "catalogTotal", dv)) d.catalogTotal = static_cast<int>(dv);
    if (ReadJsonNumber(c.json, root.Raw(), "doneCount", dv)) d.doneCount = static_cast<int>(dv);
    if (ReadJsonNumber(c.json, root.Raw(), "todoCount", dv)) d.todoCount = static_cast<int>(dv);
    if (ReadJsonNumber(c.json, root.Raw(), "missingCount", dv)) d.missingCount = static_cast<int>(dv);
    if (ReadJsonNumber(c.json, root.Raw(), "totalBatches", dv)) d.totalBatches = static_cast<int>(dv);
    if (ReadJsonNumber(c.json, root.Raw(), "totalRuns", dv)) d.totalRuns = static_cast<int>(dv);
    if (ReadJsonNumber(c.json, root.Raw(), "totalPets", dv)) d.totalPets = static_cast<int>(dv);
    if (ReadJsonNumber(c.json, root.Raw(), "idlePets", dv)) d.idlePets = static_cast<int>(dv);
    if (ReadJsonNumber(c.json, root.Raw(), "workingPets", dv)) d.workingPets = static_cast<int>(dv);
}

void RefreshDisplayFromLua(Context& c, const CabbirdIl2CppApiV2& api, bool refresh_tables) {
    const auto snap = c.lua.DoString(api, "local m=rawget(_G,'KiboSkillAuto'); return m and m.get_snapshot_json() or ''", "ksa_snap");
    if (snap.ok && !snap.value.empty()) {
        ParseSnapshotJson(c, snap.value, c.game_disp);
    }
    const auto logs = c.lua.DoString(api, "local m=rawget(_G,'KiboSkillAuto'); return m and m.get_logs_text() or ''", "ksa_logs");
    if (logs.ok) {
        c.game_disp.logs = SplitLines(logs.value);
    }
    if (refresh_tables) {
        const auto wf = c.lua.DoString(api, "local m=rawget(_G,'KiboSkillAuto'); return m and m.get_workflow_tsv() or ''", "ksa_wf");
        if (wf.ok) ParseWorkflowTsv(wf.value, c.game_disp.workflow);

        int view = 0;
        std::string kw;
        {
            std::scoped_lock lock(c.view_mutex);
            view = c.viewMode;
            kw = c.filterKw;
        }
        const std::string cat_cmd =
            "local m=rawget(_G,'KiboSkillAuto'); return m and m.get_catalog_tsv(" +
            std::to_string(view) + ",\"" + EscapeLuaString(kw) + "\") or ''";
        const auto cat = c.lua.DoString(api, cat_cmd, "ksa_cat");
        if (cat.ok) ParseCatalogTsv(cat.value, c.game_disp.catalog);
    }
}

struct UpdateArgs {
    Context* ctx;
    double dt;
};

CabbirdStatusV1 CABBIRD_CALL GameUpdateWork(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& args = *static_cast<UpdateArgs*>(raw);
    auto& c = *args.ctx;
    try {
        if (!api || api->struct_size < sizeof(*api) || api->api_version != 2) {
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        }
        if (!c.running.load()) return Ok();

        const double dt = std::clamp(args.dt, 0.0, 0.5);
        c.install_retry_timer -= dt;
        if (!c.lua_installed && c.install_retry_timer > 0.0) {
            return Ok();
        }
        c.lua_check_timer += dt;
        const bool verify_alive = !c.lua_installed || c.lua_check_timer >= 1.0;
        if (verify_alive) {
            c.lua_check_timer = 0.0;
        }
        if (!EnsureLuaInstalled(c, *api, false, verify_alive)) {
            c.install_retry_timer = 1.0;
            std::scoped_lock lock(c.display_mutex);
            c.display = c.game_disp;
            return Ok();
        }

        if (c.config_dirty.exchange(false)) {
            PushConfigToLua(c, *api);
            c.table_dirty.store(true);
        }

        std::vector<Action> actions;
        {
            std::scoped_lock lock(c.action_mutex);
            actions.swap(c.pending_actions);
        }

        bool force_refresh = false;
        bool force_tables = false;
        for (Action act : actions) {
            switch (act) {
                case Action::ReloadLua:
                    EnsureLuaInstalled(c, *api, true);
                    force_refresh = true;
                    force_tables = true;
                    break;
                case Action::Scan:
                    static_cast<void>(c.lua.DoString(*api,
                        "local m=rawget(_G,'KiboSkillAuto'); if m then m.scan(false) end; return 'ok'", "ksa_scan"));
                    force_refresh = true;
                    force_tables = true;
                    break;
                case Action::SearchDungeon: {
                    std::string kw;
                    {
                        std::scoped_lock lock(c.settings_mutex);
                        kw = c.settings.dungeonKeyword;
                    }
                    const std::string cmd =
                        "local m=rawget(_G,'KiboSkillAuto'); return m and m.search_dungeons(\"" +
                        EscapeLuaString(kw) + "\",true) or ''";
                    const auto res = c.lua.DoString(*api, cmd, "ksa_sd");
                    if (res.ok && !res.value.empty() && c.storage && c.storage->write_atomic) {
                        const auto wr = c.storage->write_atomic(
                            c.storage->user,
                            StringView(kDungeonDiagPath),
                            {reinterpret_cast<const std::uint8_t*>(res.value.data()), res.value.size()});
                        if (Succeeded(wr)) {
                            Log(c, CABBIRD_CORE_LOG_LEVEL_V1_INFO, "KiboSkillAuto: saved dungeon_scan.txt");
                        } else {
                            Log(c, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, "KiboSkillAuto: failed to save dungeon_scan.txt");
                        }
                    }
                    force_refresh = true;
                    break;
                }
                case Action::Start: {
                    PushConfigToLua(c, *api);
                    auto res = c.lua.DoString(*api,
                        "local m=rawget(_G,'KiboSkillAuto'); return m and m.start() or 'missing'", "ksa_start");
                    if (res.ok && res.value == "missing") {
                        EnsureLuaInstalled(c, *api, true);
                        PushConfigToLua(c, *api);
                        res = c.lua.DoString(*api,
                            "local m=rawget(_G,'KiboSkillAuto'); return m and m.start() or 'missing'", "ksa_start_retry");
                    }
                    if (!res.ok) {
                        c.game_disp.lastError = "Start failed: " + res.error;
                        Log(c, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, c.game_disp.lastError);
                    }
                    force_refresh = true;
                    force_tables = true;
                    break;
                }
                case Action::Stop:
                    static_cast<void>(c.lua.DoString(*api,
                        "local m=rawget(_G,'KiboSkillAuto'); return m and m.stop('Stopped by user') or 'missing'", "ksa_stop"));
                    force_refresh = true;
                    break;
                case Action::StepSwap:
                    PushConfigToLua(c, *api);
                    static_cast<void>(c.lua.DoString(*api,
                        "local m=rawget(_G,'KiboSkillAuto'); return m and m.step_swap_first() or 'missing'", "ksa_ss"));
                    force_refresh = true;
                    force_tables = true;
                    break;
                case Action::StepEnter:
                    PushConfigToLua(c, *api);
                    static_cast<void>(c.lua.DoString(*api,
                        "local m=rawget(_G,'KiboSkillAuto'); return m and m.step_enter() or 'missing'", "ksa_se"));
                    force_refresh = true;
                    break;
                case Action::StepCast:
                    PushConfigToLua(c, *api);
                    static_cast<void>(c.lua.DoString(*api,
                        "local m=rawget(_G,'KiboSkillAuto'); return m and m.step_cast() or 'missing'", "ksa_sc"));
                    force_refresh = true;
                    break;
                case Action::StepExit:
                    static_cast<void>(c.lua.DoString(*api,
                        "local m=rawget(_G,'KiboSkillAuto'); return m and m.step_exit() or 'missing'", "ksa_sx"));
                    force_refresh = true;
                    break;
                case Action::StepActivate:
                    PushConfigToLua(c, *api);
                    static_cast<void>(c.lua.DoString(*api,
                        "local m=rawget(_G,'KiboSkillAuto'); return m and m.step_abyss_activate() or 'missing'", "ksa_sa"));
                    force_refresh = true;
                    break;
                case Action::StepRetry:
                    PushConfigToLua(c, *api);
                    static_cast<void>(c.lua.DoString(*api,
                        "local m=rawget(_G,'KiboSkillAuto'); return m and m.step_abyss_retry() or 'missing'", "ksa_sr"));
                    force_refresh = true;
                    break;
                case Action::RefreshTables:
                    force_refresh = true;
                    force_tables = true;
                    break;
                default:
                    break;
            }
        }

        // Tick every frame when active; throttle Lua tick when idle to protect frame budget.
        bool should_tick = c.game_disp.running || force_refresh;
        if (!should_tick) {
            c.idle_tick_timer += dt;
            if (c.idle_tick_timer >= 0.45) {
                c.idle_tick_timer = 0.0;
                should_tick = true;
            }
        }
        if (should_tick) {
            char tbuf[128]{};
            std::snprintf(tbuf, sizeof(tbuf),
                          "local m=rawget(_G,'KiboSkillAuto'); return m and m.tick(%.4f) or 'missing'", dt);
            const auto tres = c.lua.DoString(*api, tbuf, "ksa_tick");
            if (tres.ok && tres.value == "missing") {
                c.lua_installed = false;
            }
        }

        c.refresh_timer += dt;
        const bool dirty_tbl = c.table_dirty.exchange(false);
        if (force_refresh || dirty_tbl || c.refresh_timer >= (c.game_disp.running ? 0.25 : 0.60)) {
            c.refresh_timer = 0.0;
            const bool do_tables = force_tables || dirty_tbl;
            RefreshDisplayFromLua(c, *api, do_tables);
            std::scoped_lock lock(c.display_mutex);
            c.display = c.game_disp;
        }
        return Ok();
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

CabbirdStatusV1 CABBIRD_CALL CleanupWork(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        if (api && api->struct_size >= sizeof(*api) && api->api_version == 2 && c.lua_installed) {
            static_cast<void>(c.lua.DoString(*api,
                "local m=rawget(_G,'KiboSkillAuto'); if m then m.stop('Stopped on plugin unload') end; return 'ok'", "ksa_clean"));
        }
        c.lua.Reset();
        c.lua_installed = false;
        return Ok();
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

CabbirdStatusV1 CABBIRD_CALL Cleanup(void* raw) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        c.running.store(false);
        if (!c.il2cppV2 || !c.il2cppV2->with_runtime_v2) return Ok();
        return c.il2cppV2->with_runtime_v2(c.il2cppV2->user, CleanupWork, &c);
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

void CABBIRD_CALL Update(void* raw, double dt) noexcept {
    auto& c = *static_cast<Context*>(raw);
    if (!c.running.load() || !c.il2cppV2 || !c.il2cppV2->with_runtime_v2) return;
    UpdateArgs args{&c, dt};
    static_cast<void>(c.il2cppV2->with_runtime_v2(c.il2cppV2->user, GameUpdateWork, &args));
}

std::string EnterModeLabel(const Localizer& text, int mode) {
    switch (mode) {
        case 1: return text.Text("mode.multi", "MultiCampaign");
        case 2: return text.Text("mode.entrust", "EnterEntrust");
        case 3: return text.Text("mode.campaign", "CampaignCreate");
        default: return text.Text("mode.auto", "Auto");
    }
}

std::string ViewModeLabel(const Localizer& text, int mode) {
    switch (mode) {
        case 0: return text.Label("view.todo", "Todo", "vm0");
        case 1: return text.Label("view.missing", "Missing Idle", "vm1");
        case 2: return text.Label("view.done", "Done (50)", "vm2");
        default: return text.Label("view.all", "All", "vm3");
    }
}

void CopyToBuf(char* dst, std::size_t cap, std::string_view src) noexcept {
    if (!dst || cap == 0) return;
    const std::size_t n = (std::min)(src.size(), cap - 1);
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

void DrawControlTab(Context& c, const CabbirdUiServiceV1* ui, const DisplaySnapshot& d) {
    Settings cfg;
    {
        std::scoped_lock lock(c.settings_mutex);
        cfg = c.settings;
    }
    if (!c.ui_buffers_init) {
        CopyToBuf(c.dungeon_kw_buf.data(), c.dungeon_kw_buf.size(), cfg.dungeonKeyword);
        c.ui_buffers_init = true;
    }

    // Collapsible quick-start guide at the top of the first tab.
    {
        const std::string guide_btn = c.text.Label("guide.title", "Quick Start", "ksa_guide");
        bool toggled = false;
        if (ui->button_selected) {
            toggled = ui->button_selected(ui->user, StringView(guide_btn), 0, 0, c.show_guide ? 1 : 0, 1) != 0;
        } else {
            toggled = ui->button_enabled(ui->user, StringView(guide_btn), 0, 0, 1) != 0;
        }
        if (toggled) {
            c.show_guide = !c.show_guide;
        }
        if (c.show_guide) {
            ui->text_wrapped(ui->user, StringView(c.text.Text("guide.step1",
                "1. Click 'Scan Catalog & Kibo' to read unfinished active-skill tasks (< 50 casts) and idle Kibos")));
            ui->text_wrapped(ui->user, StringView(c.text.Text("guide.step2",
                "2. Choose a farming mode below: Daily Entrust Lv1 (earliest unlock, temporarily swaps overworld Kibos) or Abyss Suliu I (story unlock, independent formation, 1-click fast retry)")));
            ui->text_wrapped(ui->user, StringView(c.text.Text("guide.step3",
                "3. Click 'Start Auto': Daily mode loops swap -> enter -> cast 3 -> exit; Abyss mode loops enter -> activate -> cast 3 -> fast retry, quitting only to rotate batches")));
            ui->text_wrapped(ui->user, StringView(c.text.Text("guide.note",
                "Tip: Homestead working Kibos are excluded by default; duplicate species are allowed for faster runs; click 'Stop' anytime")));
        }
    }
    ui->separator(ui->user);

    const std::string lua_vm = d.luaStarted
        ? c.text.Text("status.ready", "Ready")
        : c.text.Text("status.not_started", "Not started");
    const std::string mod_state = d.luaInstalled
        ? c.text.Text("status.installed", "Installed")
        : c.text.Text("status.not_installed", "Not installed");
    const std::string scene_state = d.inAbyss
        ? c.text.Text("status.in_abyss", "Abyss")
        : (d.inDungeon
            ? c.text.Text("status.in_dungeon", "Dungeon")
            : c.text.Text("status.in_world", "Overworld"));
    const std::string detail = d.phaseDetail.empty()
        ? (d.luaStarted ? c.text.Text("status.idle", "Idle")
                        : c.text.Text("status.lua_not_started", "Game Lua VM not started"))
        : d.phaseDetail;
    const std::array<std::string_view, 5> status_args{lua_vm, mod_state, scene_state, d.phase, detail};
    ui->text_wrapped(ui->user, StringView(c.text.Format(
        "status.line1", "Lua VM: {0} | Module: {1} | Scene: {2} | Phase: {3} ({4})", status_args)));

    const std::string runs_s = std::to_string(d.runsCompleted);
    const std::string casts_s = std::to_string(d.castsConfirmed);
    const std::string stall_s = std::to_string(d.stallCount);
    const std::string stall_lim_s = std::to_string(cfg.stallLimit);
    const std::string batch_s = d.activeBatchDesc.empty()
        ? c.text.Text("status.none", "None")
        : d.activeBatchDesc;
    const std::array<std::string_view, 5> metric_args{runs_s, casts_s, stall_s, stall_lim_s, batch_s};
    ui->text_wrapped(ui->user, StringView(c.text.Format(
        "status.line2", "Runs: {0} | Casts: {1} | Stalls: {2}/{3} | Batch: {4}", metric_args)));

    if (!d.lastError.empty()) {
        const std::array<std::string_view, 1> err_args{d.lastError};
        ui->text_wrapped(ui->user, StringView(c.text.Format("status.error", "Error: {0}", err_args)));
    }

    ui->separator(ui->user);

    const int can_act = d.luaInstalled ? 1 : 0;
    if (ui->button_enabled(ui->user, StringView(c.text.Text("action.scan", "Scan Catalog & Kibo")), 0, 0, can_act)) {
        EnqueueAction(c, Action::Scan);
    }
    if (ui->same_line) ui->same_line(ui->user, 0.0f, 8.0f);
    if (!d.running) {
        if (ui->button_enabled(ui->user, StringView(c.text.Text("action.start", "Start Auto")), 0, 0, can_act)) {
            EnqueueAction(c, Action::Start);
        }
    } else {
        if (ui->button_enabled(ui->user, StringView(c.text.Text("action.stop", "Stop")), 0, 0, 1)) {
            EnqueueAction(c, Action::Stop);
        }
    }

    ui->separator(ui->user);

    bool changed = false;
    ui->text(ui->user, StringView(c.text.Text("farm.title", "Farming Mode:")));
    {
        const int mode_enabled = d.running ? 0 : 1;
        const std::string daily_lbl = c.text.Label("farm.daily", "Daily Entrust (Lv1)", "fm0");
        bool clicked0 = false;
        if (ui->button_selected) {
            clicked0 = ui->button_selected(ui->user, StringView(daily_lbl), 0, 0, cfg.farmMode == 0 ? 1 : 0, mode_enabled) != 0;
        } else {
            clicked0 = ui->button_enabled(ui->user, StringView(daily_lbl), 0, 0, mode_enabled) != 0;
        }
        if (clicked0 && cfg.farmMode != 0) {
            cfg.farmMode = 0;
            changed = true;
        }
        if (ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
        const std::string abyss_lbl = c.text.Label("farm.abyss", "Abyss: Suliu I (Fast Retry)", "fm1");
        bool clicked1 = false;
        if (ui->button_selected) {
            clicked1 = ui->button_selected(ui->user, StringView(abyss_lbl), 0, 0, cfg.farmMode == 1 ? 1 : 0, mode_enabled) != 0;
        } else {
            clicked1 = ui->button_enabled(ui->user, StringView(abyss_lbl), 0, 0, mode_enabled) != 0;
        }
        if (clicked1 && cfg.farmMode != 1) {
            cfg.farmMode = 1;
            changed = true;
        }
    }

    if (cfg.farmMode == 0) {
        if (ui->input_text) {
            if (ui->input_text(ui->user, StringView(c.text.Text("cfg.dungeon_kw", "Target Dungeon Keyword")),
                               c.dungeon_kw_buf.data(), c.dungeon_kw_buf.size(), 0)) {
                cfg.dungeonKeyword = c.dungeon_kw_buf.data();
                changed = true;
            }
        }
        if (ui->input_uint32) {
            if (ui->input_uint32(ui->user, StringView(c.text.Text("cfg.dungeon_id", "Override dungeonId (0=Auto)")),
                                 &cfg.dungeonIdOverride, 1, 10)) {
                changed = true;
            }
        }

        const std::string did_s = std::to_string(d.resolvedDungeonId);
        const std::string dkind_s = d.resolvedDungeonKind.empty() ? "-" : d.resolvedDungeonKind;
        const std::string dname_s = d.resolvedDungeonName.empty()
            ? c.text.Text("status.not_searched", "(not searched)")
            : d.resolvedDungeonName;
        const std::string mode_s = EnterModeLabel(c.text, cfg.enterMode);
        const std::array<std::string_view, 4> dgn_args{did_s, dkind_s, dname_s, mode_s};
        ui->text_wrapped(ui->user, StringView(c.text.Format(
            "status.dungeon", "Resolved Dungeon: id={0} [{1}] {2} | Enter Mode: {3}", dgn_args)));

        for (int m = 0; m < 4; ++m) {
            if (m > 0 && ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
            const std::string lbl = EnterModeLabel(c.text, m) + "##em" + std::to_string(m);
            bool clicked = false;
            if (ui->button_selected) {
                clicked = ui->button_selected(ui->user, StringView(lbl), 0, 0, cfg.enterMode == m ? 1 : 0, 1) != 0;
            } else {
                clicked = ui->button_enabled(ui->user, StringView(lbl), 0, 0, 1) != 0;
            }
            if (clicked && cfg.enterMode != m) {
                cfg.enterMode = m;
                changed = true;
            }
        }
    } else {
        const std::string unlock_s = d.abyssUnlocked
            ? c.text.Text("status.unlocked", "Unlocked")
            : c.text.Text("status.locked", "Locked (requires main story progress)");
        const std::array<std::string_view, 1> abyss_args{unlock_s};
        ui->text_wrapped(ui->user, StringView(c.text.Format(
            "status.abyss_info", "Abyss Stage: Suliu I (levelId=10001, dungeonId=34760) | Status: {0}", abyss_args)));
    }

    ui->separator(ui->user);

    if (ui->checkbox(ui->user, StringView(c.text.Text("cfg.exclude_working", "Exclude working/dispatched Kibos")),
                     &cfg.excludeWorking)) {
        changed = true;
    }
    if (ui->checkbox(ui->user, StringView(c.text.Text("cfg.allow_dup", "Allow duplicate species in team (up to 3)")),
                     &cfg.allowDuplicateSpecies)) {
        changed = true;
    }
    if (ui->slider_float) {
        if (cfg.farmMode == 0) {
            if (ui->slider_float(ui->user, StringView(c.text.Text("cfg.swap_delay", "Swap Delay (s)")),
                                 &cfg.swapDelay, 0.05f, 3.0f)) {
                changed = true;
            }
        }
        if (ui->slider_float(ui->user, StringView(c.text.Text("cfg.enter_wait", "Enter Ready Wait (s)")),
                             &cfg.enterWait, 0.10f, 5.0f)) {
            changed = true;
        }
        if (ui->slider_float(ui->user, StringView(c.text.Text("cfg.cast_delay", "Post-Cast Delay (s)")),
                             &cfg.castDelay, 0.02f, 2.0f)) {
            changed = true;
        }
        if (ui->slider_float(ui->user, StringView(c.text.Text("cfg.exit_wait", "Post-Exit Wait (s)")),
                             &cfg.exitWait, 0.20f, 5.0f)) {
            changed = true;
        }
    }
    if (ui->input_uint32) {
        if (ui->input_uint32(ui->user, StringView(c.text.Text("cfg.stall_limit", "Stall Stop Threshold (runs)")),
                             &cfg.stallLimit, 1, 1)) {
            cfg.stallLimit = std::clamp(cfg.stallLimit, 1u, 20u);
            changed = true;
        }
    }
    if (ui->checkbox(ui->user, StringView(c.text.Text("cfg.show_debug_tab", "Show Single-Step Test & Script Tab")),
                     &cfg.showDebugTab)) {
        changed = true;
    }

    if (changed) {
        {
            std::scoped_lock lock(c.settings_mutex);
            c.settings = cfg;
        }
        c.config_dirty.store(true);
        c.saves.Queue(SerializeSettings(cfg));
    }

    ui->separator(ui->user);
    ui->text(ui->user, StringView(c.text.Text("log.title", "Recent Logs:")));
    if (ui->begin_child && ui->end_child) {
        const int child_open = ui->begin_child(ui->user, StringView("##ksa_logs"), 0.0f, 160.0f, 0);
        auto end_child_guard = MakeScopeExit([ui]() noexcept { ui->end_child(ui->user); });
        if (child_open != 0) {
            const std::size_t start = d.logs.size() > 40 ? d.logs.size() - 40 : 0;
            for (std::size_t i = start; i < d.logs.size(); ++i) {
                ui->text_wrapped(ui->user, StringView(d.logs[i]));
            }
        }
    }
}

void DrawWorkflowTab(Context& c, const CabbirdUiServiceV1* ui, const DisplaySnapshot& d) {
    const std::string total_s = std::to_string(d.catalogTotal);
    const std::string done_s = std::to_string(d.doneCount);
    const std::string todo_s = std::to_string(d.todoCount);
    const std::string miss_s = std::to_string(d.missingCount);
    const std::string batch_s = std::to_string(d.totalBatches);
    const std::string runs_s = std::to_string(d.totalRuns);
    const std::array<std::string_view, 6> cat_args{total_s, done_s, todo_s, miss_s, batch_s, runs_s};
    ui->text_wrapped(ui->user, StringView(c.text.Format(
        "wf.summary1", "Catalog: {0} | Done(50): {1} | Todo: {2} | Missing Idle: {3} | Plan: {4} batches / {5} runs",
        cat_args)));

    const std::string pets_s = std::to_string(d.totalPets);
    const std::string idle_s = std::to_string(d.idlePets);
    const std::string work_s = std::to_string(d.workingPets);
    const std::array<std::string_view, 3> pet_args{pets_s, idle_s, work_s};
    ui->text_wrapped(ui->user, StringView(c.text.Format(
        "wf.summary2", "Cottage Storage: Total {0} | Idle {1} | Working {2}", pet_args)));

    if (ui->button_enabled(ui->user, StringView(c.text.Label("wf.refresh", "Refresh Plan & Lists", "wf_ref")),
                           0, 0, d.luaInstalled ? 1 : 0)) {
        EnqueueAction(c, Action::Scan);
    }

    ui->separator(ui->user);
    ui->text(ui->user, StringView(c.text.Text("wf.preview_title", "Workflow Preview (first 60 batches):")));
    if (ui->begin_table && ui->table_next_row && ui->table_next_column && ui->end_table) {
        if (ui->begin_table(ui->user, StringView("##ksa_wf_tbl"), 5, CABBIRD_UI_TABLE_V1_SIZING_STRETCH_PROP, 0.0f, 180.0f)) {
            auto end_table_guard = MakeScopeExit([ui]() noexcept { ui->end_table(ui->user); });
            ui->table_next_row(ui->user);
            if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(c.text.Text("col.batch", "Batch")));
            if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(c.text.Text("col.slot1", "Slot 1")));
            if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(c.text.Text("col.slot2", "Slot 2")));
            if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(c.text.Text("col.slot3", "Slot 3")));
            if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(c.text.Text("col.runs", "Runs")));

            for (const auto& r : d.workflow) {
                ui->table_next_row(ui->user);
                if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(r.batch));
                if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(r.slot1));
                if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(r.slot2));
                if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(r.slot3));
                if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(r.runs));
            }
        }
    }

    ui->separator(ui->user);

    int view = 0;
    {
        std::scoped_lock lock(c.view_mutex);
        view = c.viewMode;
    }
    bool view_changed = false;
    for (int i = 0; i < 4; ++i) {
        if (i > 0 && ui->same_line) ui->same_line(ui->user, 0.0f, 6.0f);
        const std::string lbl = ViewModeLabel(c.text, i);
        bool clicked = false;
        if (ui->button_selected) {
            clicked = ui->button_selected(ui->user, StringView(lbl), 0, 0, view == i ? 1 : 0, 1) != 0;
        } else {
            clicked = ui->button_enabled(ui->user, StringView(lbl), 0, 0, 1) != 0;
        }
        if (clicked && view != i) {
            view = i;
            view_changed = true;
        }
    }
    if (ui->input_text) {
        if (ui->input_text(ui->user, StringView(c.text.Text("wf.filter", "Filter by Name/ID")),
                           c.filter_kw_buf.data(), c.filter_kw_buf.size(), 0)) {
            view_changed = true;
        }
    }
    if (view_changed) {
        std::scoped_lock lock(c.view_mutex);
        c.viewMode = view;
        c.filterKw = c.filter_kw_buf.data();
        c.table_dirty.store(true);
    }

    if (ui->begin_table && ui->table_next_row && ui->table_next_column && ui->end_table) {
        if (ui->begin_table(ui->user, StringView("##ksa_cat_tbl"), 6, CABBIRD_UI_TABLE_V1_SIZING_STRETCH_PROP, 0.0f, 220.0f)) {
            auto end_table_guard = MakeScopeExit([ui]() noexcept { ui->end_table(ui->user); });
            ui->table_next_row(ui->user);
            if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(c.text.Text("col.kibo", "Kibo")));
            if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(c.text.Text("col.id", "ID")));
            if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(c.text.Text("col.progress", "Progress")));
            if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(c.text.Text("col.remaining", "Left")));
            if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(c.text.Text("col.idle", "Idle")));
            if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(c.text.Text("col.working", "Working")));

            for (const auto& r : d.catalog) {
                ui->table_next_row(ui->user);
                if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(r.name));
                if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(r.petId));
                if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(r.progress));
                if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(r.remaining));
                if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(r.idle));
                if (ui->table_next_column(ui->user)) ui->text(ui->user, StringView(r.working));
            }
        }
    }
}

void DrawDebugTab(Context& c, const CabbirdUiServiceV1* ui, const DisplaySnapshot& d) {
    const int can_act = d.luaInstalled ? 1 : 0;
    const int can_step = (d.luaInstalled && !d.running) ? 1 : 0;
    int farm_mode = 0;
    {
        std::scoped_lock lock(c.settings_mutex);
        farm_mode = c.settings.farmMode;
    }

    if (farm_mode == 0) {
        if (ui->button_enabled(ui->user, StringView(c.text.Text("action.search_dungeon", "Search & Export Dungeon Report")), 0, 0, can_act)) {
            EnqueueAction(c, Action::SearchDungeon);
        }
        if (ui->same_line) ui->same_line(ui->user, 0.0f, 8.0f);
    }
    if (ui->button_enabled(ui->user, StringView(c.text.Text("action.reload_lua", "Reload Lua Script")), 0, 0, d.luaStarted ? 1 : 0)) {
        EnqueueAction(c, Action::ReloadLua);
    }

    ui->separator(ui->user);

    if (farm_mode == 0) {
        if (ui->button_enabled(ui->user, StringView(c.text.Text("action.step_swap", "Step: Swap First Batch")), 0, 0, can_step)) {
            EnqueueAction(c, Action::StepSwap);
        }
        if (ui->same_line) ui->same_line(ui->user, 0.0f, 8.0f);
        if (ui->button_enabled(ui->user, StringView(c.text.Text("action.step_enter", "Step: Enter Dungeon")), 0, 0, can_step)) {
            EnqueueAction(c, Action::StepEnter);
        }

        if (ui->button_enabled(ui->user, StringView(c.text.Text("action.step_cast", "Step: Cast 3 Kibo Skills")), 0, 0, can_step)) {
            EnqueueAction(c, Action::StepCast);
        }
        if (ui->same_line) ui->same_line(ui->user, 0.0f, 8.0f);
        if (ui->button_enabled(ui->user, StringView(c.text.Text("action.step_exit", "Step: Exit Dungeon")), 0, 0, can_step)) {
            EnqueueAction(c, Action::StepExit);
        }
    } else {
        if (ui->button_enabled(ui->user, StringView(c.text.Text("action.step_abyss_enter", "Step: Enter Abyss")), 0, 0, can_step)) {
            EnqueueAction(c, Action::StepEnter);
        }
        if (ui->same_line) ui->same_line(ui->user, 0.0f, 8.0f);
        if (ui->button_enabled(ui->user, StringView(c.text.Text("action.step_abyss_activate", "Step: Activate Combat")), 0, 0, can_step)) {
            EnqueueAction(c, Action::StepActivate);
        }

        if (ui->button_enabled(ui->user, StringView(c.text.Text("action.step_cast", "Step: Cast 3 Kibo Skills")), 0, 0, can_step)) {
            EnqueueAction(c, Action::StepCast);
        }
        if (ui->same_line) ui->same_line(ui->user, 0.0f, 8.0f);
        if (ui->button_enabled(ui->user, StringView(c.text.Text("action.step_abyss_retry", "Step: Retry Abyss")), 0, 0, can_step)) {
            EnqueueAction(c, Action::StepRetry);
        }

        if (ui->button_enabled(ui->user, StringView(c.text.Text("action.step_abyss_exit", "Step: Exit Abyss")), 0, 0, can_step)) {
            EnqueueAction(c, Action::StepExit);
        }
    }

    ui->separator(ui->user);
    const std::string src_label = d.luaUsingOverride
        ? c.text.Text("script.src_override", "External override (override.lua)")
        : c.text.Text("script.src_builtin", "Embedded script (kibo_skill_auto.lua)");
    const std::array<std::string_view, 1> src_args{src_label};
    ui->text_wrapped(ui->user, StringView(c.text.Format("script.source", "Script Source: {0}", src_args)));
    ui->text_wrapped(ui->user, StringView(c.text.Text(
        "script.override_hint", "Override path (plugin storage): override.lua")));
    const std::string diag_s = d.dungeonDiag.empty()
        ? c.text.Text("status.not_searched", "(not searched)")
        : d.dungeonDiag;
    const std::array<std::string_view, 1> diag_args{diag_s};
    ui->text_wrapped(ui->user, StringView(c.text.Format("script.dungeon_diag", "Dungeon Scan: {0}", diag_args)));
    ui->text_wrapped(ui->user, StringView(c.text.Text(
        "script.export_hint", "Exported report (plugin storage): dungeon_scan.txt")));
}

void CABBIRD_CALL Draw(void* raw, const CabbirdUiServiceV1* ui) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        if (!ui || ui->struct_size < sizeof(*ui) || !c.windows || !c.window.id) return;
        CabbirdWindowStateV1 wst{sizeof(wst)};
        if (!Succeeded(c.windows->state(c.windows->user, c.window, &wst)) || wst.open == 0) return;

        int visible = 0;
        if (!Succeeded(c.windows->begin(c.windows->user, c.window, 0, &visible))) return;
        auto end_win_guard = MakeScopeExit([&c]() noexcept { c.windows->end(c.windows->user, c.window); });
        if (visible != 0) {
            DisplaySnapshot d;
            {
                std::scoped_lock lock(c.display_mutex);
                d = c.display;
            }
            int show_debug = 0;
            {
                std::scoped_lock lock(c.settings_mutex);
                show_debug = c.settings.showDebugTab;
            }

            if (ui->begin_tab_bar && ui->begin_tab_item && ui->end_tab_item && ui->end_tab_bar) {
                if (ui->begin_tab_bar(ui->user, StringView("##ksa_tabs"), 0)) {
                    auto end_bar_guard = MakeScopeExit([ui]() noexcept { ui->end_tab_bar(ui->user); });
                    if (ui->begin_tab_item(ui->user, StringView(c.text.Text("tab.control", "Overview & Control")), nullptr, 0, 1)) {
                        auto end_item_guard = MakeScopeExit([ui]() noexcept { ui->end_tab_item(ui->user); });
                        DrawControlTab(c, ui, d);
                    }
                    if (ui->begin_tab_item(ui->user, StringView(c.text.Text("tab.workflow", "Catalog & Workflow")), nullptr, 0, 1)) {
                        auto end_item_guard = MakeScopeExit([ui]() noexcept { ui->end_tab_item(ui->user); });
                        DrawWorkflowTab(c, ui, d);
                    }
                    if (show_debug != 0 &&
                        ui->begin_tab_item(ui->user, StringView(c.text.Text("tab.debug", "Step Test & Script")), nullptr, 0, 1)) {
                        auto end_item_guard = MakeScopeExit([ui]() noexcept { ui->end_tab_item(ui->user); });
                        DrawDebugTab(c, ui, d);
                    }
                }
            } else {
                DrawControlTab(c, ui, d);
            }
        }
    } catch (...) {}
}

CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output) return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        c->core = Host(host).Query<CabbirdCoreServiceV1>(CABBIRD_CORE_SERVICE_V1_ID).get();
        c->ui = Host(host).Query<CabbirdUiServiceV1>(CABBIRD_UI_SERVICE_V1_ID).get();
        c->windows = Host(host).Query<CabbirdWindowServiceV1>(CABBIRD_WINDOW_SERVICE_V1_ID).get();
        c->config = Host(host).Query<CabbirdConfigServiceV1>(CABBIRD_CONFIG_SERVICE_V1_ID).get();
        c->json = Host(host).Query<CabbirdJsonServiceV1>(CABBIRD_JSON_SERVICE_V1_ID).get();
        c->storage = Host(host).Query<CabbirdStorageServiceV1>(CABBIRD_STORAGE_SERVICE_V1_ID).get();
        c->il2cpp = Host(host).Query<CabbirdIl2CppServiceV1>(CABBIRD_IL2CPP_SERVICE_V1_ID).get();
        c->il2cppV2 = Host(host).Query<CabbirdIl2CppServiceV2>(CABBIRD_IL2CPP_SERVICE_V2_ID,
                                                                 CABBIRD_IL2CPP_SERVICE_V2_VERSION).get();
        c->lifecycle = Host(host).Query<CabbirdGameLifecycleServiceV1>(
            CABBIRD_GAME_LIFECYCLE_SERVICE_V1_ID, CABBIRD_GAME_LIFECYCLE_SERVICE_V1_VERSION).get();

        if (!c->ui || !c->ui->checkbox || !c->ui->button_enabled || !c->ui->text || !c->ui->text_wrapped ||
            !c->ui->separator || !c->windows || !c->windows->register_window || !c->windows->release_window ||
            !c->windows->state || !c->windows->begin || !c->windows->end ||
            !c->config || !c->config->register_schema || !c->config->read || !c->config->write_atomic ||
            !c->json || !c->il2cpp || !c->il2cpp->release_handles ||
            !c->il2cppV2 || !c->il2cppV2->with_runtime_v2 ||
            !c->lifecycle || !c->lifecycle->register_stop_cleanup || !c->lifecycle->unregister_stop_cleanup) {
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        }

        CabbirdGenerationHandleV1 schema_handle{};
        const auto reg = c->config->register_schema(
            c->config->user, StringView(kConfigId), kConfigVersion,
            {reinterpret_cast<const std::uint8_t*>(kSchema), std::strlen(kSchema)}, &schema_handle);
        if (!Succeeded(reg)) return reg;

        std::size_t size = 0;
        std::uint32_t ver = 0;
        const auto probe = c->config->read(c->config->user, StringView(kConfigId), &ver, {}, &size);
        if ((Succeeded(probe) || probe.code == CABBIRD_STATUS_V1_BUFFER_TOO_SMALL) &&
            size > 0 && size <= 8192 && ver == kConfigVersion) {
            std::string raw(size, '\0');
            if (Succeeded(c->config->read(c->config->user, StringView(kConfigId), &ver,
                                          {reinterpret_cast<std::uint8_t*>(raw.data()), raw.size()}, &size)) &&
                ver == kConfigVersion && size <= raw.size()) {
                raw.resize(size);
                ParseSettings(c->json, raw, c->settings);
            }
        }
        c->saves.Bind(host, c->config, kConfigId, kConfigVersion);

        *output = c.release();
        return Ok();
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

CabbirdStatusV1 CABBIRD_CALL Start(void* raw) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        const auto title = c.text.Text("window.title", "Kibo Skill Auto");
        CabbirdWindowSpecV1 spec{sizeof(spec)};
        spec.id = StringView("kibo-skill-auto");
        spec.title = StringView(title);
        spec.initial_width = 640.0f;
        spec.initial_height = 560.0f;
        spec.minimum_width = 420.0f;
        spec.minimum_height = 360.0f;
        spec.maximum_width = 8192.0f;
        spec.maximum_height = 8192.0f;
        spec.default_open = 1;
        const auto win_res = c.windows->register_window(c.windows->user, &spec, &c.window);
        if (!Succeeded(win_res)) return win_res;

        const auto clean_res = c.lifecycle->register_stop_cleanup(c.lifecycle->user, Cleanup, &c, &c.cleanup);
        if (!Succeeded(clean_res)) {
            if (c.window.id && c.windows && c.windows->release_window) {
                static_cast<void>(c.windows->release_window(c.windows->user, c.window));
                c.window = {};
            }
            return clean_res;
        }

        c.running.store(true);
        return Ok();
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

CabbirdStatusV1 CABBIRD_CALL Stop(void* raw, std::uint32_t) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        c.running.store(false);
        if (c.cleanup.id && c.lifecycle && c.lifecycle->unregister_stop_cleanup) {
            static_cast<void>(c.lifecycle->unregister_stop_cleanup(c.lifecycle->user, c.cleanup));
            c.cleanup = {};
        }
        static_cast<void>(c.saves.Flush());
        if (c.window.id && c.windows && c.windows->release_window) {
            static_cast<void>(c.windows->release_window(c.windows->user, c.window));
            c.window = {};
        }
        return Ok();
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

void CABBIRD_CALL Unload(void* raw) noexcept {
    try {
        delete static_cast<Context*>(raw);
    } catch (...) {}
}

}  // namespace

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1* descriptor) {
    if (!descriptor || descriptor->struct_size < sizeof(*descriptor) ||
        descriptor->api_major != CABBIRD_PLUGIN_API_V1_MAJOR) {
        return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    }
    *descriptor = {
        sizeof(*descriptor),
        CABBIRD_PLUGIN_API_V1_MAJOR,
        CABBIRD_PLUGIN_API_V1_MINOR,
        StringView(kPluginId),
        StringView(kPluginName),
        StringView(kPluginAuthor),
        StringView(kPluginVersion),
        Load,
        Start,
        Stop,
        Unload,
        Update,
        Draw,
    };
    return Ok();
}
