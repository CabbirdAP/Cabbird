#include "math_gizmo.hpp"
#include "unity_runtime.hpp"
#include "hook_monitor.hpp"
#include "inspector_mcp.hpp"

#include "cabbird/sdk/config_save_queue.hpp"
#include "cabbird/sdk/cpp.hpp"
#include "cabbird/sdk/localization.hpp"
#include "cabbird/sdk/services/core.h"
#include "cabbird/sdk/services/game_lifecycle.h"
#include "cabbird/sdk/services/il2cpp.h"
#include "cabbird/sdk/services/platform.h"
#include "cabbird/sdk/services/ui.h"
#include "cabbird/sdk/services/ui_resources.h"
#include "cabbird/sdk/services/unity.h"
#include "cabbird/sdk/services/web.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

using namespace cabbird::sdk;
using namespace object_inspector;

#define HAS_UI(ui, field) \
    ((ui) != nullptr && (ui)->struct_size >= offsetof(CabbirdUiServiceV1, field) + sizeof((ui)->field) && (ui)->field != nullptr)

constexpr const char* kSchemaId = "object-inspector-settings";
constexpr const char* kSettingsSchema = R"({
  "type":"object",
  "properties":{
    "windowWidth":{"type":"number","minimum":420,"maximum":8192},
    "windowHeight":{"type":"number","minimum":320,"maximum":8192},
    "showGizmo":{"type":"boolean"},
    "showMove":{"type":"boolean"},
    "showRotate":{"type":"boolean"},
    "showScale":{"type":"boolean"},
    "localSpace":{"type":"boolean"},
    "showBounds":{"type":"boolean"},
    "includeColliders":{"type":"boolean"},
    "pickFilterJunk":{"type":"boolean"},
    "mcpAllowWrite":{"type":"boolean"},
    "gridStep":{"type":"number","minimum":0.01,"maximum":100},
    "angleStep":{"type":"number","minimum":1,"maximum":90},
    "evalProperties":{"type":"boolean"},
    "showInherited":{"type":"boolean"},
    "showStatic":{"type":"boolean"},
    "showNonPublic":{"type":"boolean"},
    "showSpecialMethods":{"type":"boolean"},
    "transformExpanded":{"type":"boolean"},
    "hookIgnoreTick":{"type":"boolean"},
    "liveRefresh":{"type":"boolean"},
    "pickUiMode":{"type":"boolean"},
    "hierActiveOnly":{"type":"boolean"},
    "searchActiveOnly":{"type":"boolean"},
    "pinnedMembers":{"type":"array","maxItems":64,"items":{"type":"string","maxLength":128}}
  },
  "additionalProperties":false
})";

struct Settings {
    float windowWidth{860.f};
    float windowHeight{640.f};
    int showGizmo{1};
    int showMove{1};
    int showRotate{0};
    int showScale{0};
    int localSpace{0};
    int showBounds{1};
    int includeColliders{1};
    int pickFilterJunk{1};
    int mcpAllowWrite{0};
    double gridStep{0.25};
    double angleStep{15.0};
    int evalProperties{1};
    int showInherited{1};
    int showStatic{0};
    int showNonPublic{1};
    int showSpecialMethods{0};
    int transformExpanded{0};
    int hookIgnoreTick{1};
    int liveRefresh{1};
    int pickUiMode{0};
    int hierActiveOnly{0};
    int searchActiveOnly{0};
    std::vector<std::string> pinnedMembers;
};

// RAII UI container guards matching Cabbird ABI pairing rules.
struct ChildScope final {
    const CabbirdUiServiceV1* ui{};
    bool active{};
    ChildScope(const CabbirdUiServiceV1* u, std::string_view id, float w = 0.f, float h = 0.f, uint32_t flags = 0) : ui(u) {
        if (HAS_UI(ui, begin_child) && HAS_UI(ui, end_child)) {
            active = ui->begin_child(ui->user, StringView(id), w, h, flags) != 0;
        }
    }
    ~ChildScope() {
        if (ui && HAS_UI(ui, end_child)) ui->end_child(ui->user);
    }
    explicit operator bool() const noexcept { return active; }
};

struct TableScope final {
    const CabbirdUiServiceV1* ui{};
    bool active{};
    TableScope(const CabbirdUiServiceV1* u, std::string_view id, int32_t cols, uint32_t flags = 0) : ui(u) {
        if (HAS_UI(ui, begin_table) && HAS_UI(ui, end_table)) {
            active = ui->begin_table(ui->user, StringView(id), cols, flags, 0.f, 0.f) != 0;
        }
    }
    ~TableScope() {
        if (active && ui && HAS_UI(ui, end_table)) ui->end_table(ui->user);
    }
    explicit operator bool() const noexcept { return active; }
};

enum class CommandKind : uint8_t {
    RefreshHierarchy,
    SearchObjects,
    SearchTypes,
    PickAtScreen,
    HoverPickAtScreen,
    OpenObjectTab,
    OpenStaticTab,
    RefreshTab,
    CloseTab,
    SetGizmoTarget,
    SetGameObjectActive,
    SetComponentEnabled,
    WriteTransform,
    RestoreTransform,
    MoveObjectToPlayer,
    WriteMember,
    RestoreMember,
    RestoreAllEdits,
    EvalMember,
    WriteArrayElement,
    InvokeMethod,
    OpenQuickTarget
};

struct Command {
    CommandKind kind{};
    uint64_t tabId{};
    uint64_t objId{};
    uint64_t tabObjId{};
    uint64_t auxObjId{};
    uintptr_t classPtr{};
    uintptr_t methodPtr{};
    int32_t sceneIndex{0};
    size_t page{};
    bool flagA{};
    bool flagB{};
    bool flagC{};
    float screenX{};
    float screenY{};
    float vpW{};
    float vpH{};
    std::string textA;
    std::string textB;
    TransformPose pose{};
    MemberEntry member{};
    MethodEntry methodMeta{};
    ExpectedArrayElement expectedElem{};
    std::vector<std::string> invokeArgs;
    std::vector<std::string> genericArgs;
    std::vector<uint64_t> unpinIds;
    std::unordered_set<uint64_t> expandedIds;
};

struct NavTarget {
    uint64_t objId{};
    uintptr_t staticClassPtr{};
    bool isStatic{};
    std::string label;
};

struct OpenTabUiState {
    uint64_t tabId{};
    uint64_t objId{};
    uintptr_t staticClassPtr{};
    bool isStatic{};
    bool isPickTab{};
    std::vector<NavTarget> history;
    size_t historyIndex{0};
    int openFlag{1};
    int subTab{0}; // 0=Members, 1=Components, 2=Children, 3=Methods, 4=Elements
    char memberFilter[128]{};
    char methodFilter[128]{};
    int methodZeroArgOnly{0};
    std::unordered_map<std::string, std::string> editDrafts;
    std::string editingRefMemberId;
    std::string editingEnumMemberId;
    int64_t enumFlagDraft{};
    size_t arrayPage{0};
    std::unordered_map<int32_t, std::string> arrayEditDrafts;
    int32_t editingRefArrayIdx{-1};
    std::string selectedMethodId;
    uintptr_t selectedMethodPtr{};
    std::array<std::array<char, 256>, 10> methodArgBufs{};
    std::array<std::array<char, 160>, 6> genericArgBufs{};
    std::string lastInvokedLabel;
    // Transform numeric edit buffers (synced from snapshot when not editing)
    bool tfBufInit{};
    double tfPos[3]{};
    double tfEuler[3]{};
    double tfScale[3]{1.0, 1.0, 1.0};
    // Property/member change watcher & pin filter
    struct MemberChangeRecord {
        std::string previous;
        std::chrono::steady_clock::time_point highlightUntil{};
    };
    int pinnedOnly{0};
    int changedOnly{0};
    uint64_t watchObjId{0};
    uintptr_t watchClassPtr{0};
    std::shared_ptr<InspectorTabSnapshot> watchLastSnap;
    std::unordered_map<std::string, std::string> watchValues;
    std::unordered_map<std::string, MemberChangeRecord> changedMembers;
    std::shared_ptr<InspectorTabSnapshot> snap;
};

enum class MainView : uint8_t {
    Hierarchy = 0,
    Search,
    Types,
    Pick,
    Inspector
};

enum class McpCallState : uint8_t {
    Pending = 0,
    Running,
    Completed,
    Cancelled
};

struct McpPendingCall {
    std::string toolName;
    nlohmann::json arguments;
    std::mutex mutex;
    std::condition_variable cv;
    McpCallState state{McpCallState::Pending};
    std::chrono::steady_clock::time_point deadline{};
    mcp::ToolOutcome outcome{};
};

struct UiTabSummary {
    uint64_t tabId{};
    uint64_t objId{};
    bool isStatic{};
    bool isPickTab{};
    bool isActive{};
    std::string title;
    std::string fullTypeName;
};

constexpr uint64_t kPickSlotTabId = 1;

struct Context {
    explicit Context(const CabbirdHostApiV1* h) : host(h), text(h) {}

    const CabbirdHostApiV1* host{};
    Localizer text;
    const CabbirdCoreServiceV1* core{};
    const CabbirdUiServiceV1* ui{};
    const CabbirdWindowServiceV1* windows{};
    const CabbirdInputServiceV1* input{};
    const CabbirdConfigServiceV1* config{};
    const CabbirdIl2CppServiceV2* il2cpp{};
    const CabbirdUnityPlayerServiceV1* player{};
    const CabbirdUnityPlayerTeleportServiceV1* playerTeleport{};
    const CabbirdWebServiceV1* web{};
    const CabbirdGameLifecycleServiceV1* gameLifecycle{};
    CabbirdGenerationHandleV1 windowHandle{};
    CabbirdGenerationHandleV1 webAppHandle{};
    CabbirdGenerationHandleV1 stopCleanupHandle{};
    std::string mcpUrl;
    ConfigSaveQueue saves;

    std::atomic_bool running{false};
    Settings settings{};
    std::mutex settingsMutex;

    // MCP request queue (Worker -> Game)
    std::mutex mcpMutex;
    std::deque<std::shared_ptr<McpPendingCall>> mcpQueue;

    // Game-thread-only runtime state
    UnityInspectorRuntime runtime;
    HookMonitor hookMonitor;
    uint64_t hookSnapPublishedRev{0};
    uint64_t gameGizmoTargetId{};
    bool gameAutoInspectPicked{true};
    uint64_t revCounter{1};
    std::chrono::steady_clock::time_point lastCacheMaintenanceTime{};
    struct PendingGizmoWrite {
        bool valid{};
        uint64_t objId{};
        TransformPose pose{};
        bool writePos{};
        bool writeRot{};
        bool writeScale{};
    };
    std::mutex gizmoWriteMutex;
    PendingGizmoWrite pendingGizmoWrite{};

    // Command queue (Render -> Game)
    std::mutex cmdMutex;
    std::deque<Command> cmdQueue;

    // Snapshots (Game -> Render)
    mutable std::mutex snapMutex;
    std::shared_ptr<GizmoRenderSnapshot> gizmoSnap{std::make_shared<GizmoRenderSnapshot>()};
    std::shared_ptr<HierarchySnapshot> hierarchySnap;
    std::shared_ptr<SearchSnapshot> searchSnap;
    std::shared_ptr<TypesSnapshot> typesSnap;
    std::shared_ptr<PickSnapshot> pickSnap;
    std::shared_ptr<PickSnapshot> hoverPickSnap;
    std::shared_ptr<HookMonitorSnapshot> hookSnap{std::make_shared<HookMonitorSnapshot>()};
    struct McpActionEntry {
        uint64_t id{};
        std::string kind; // "write" | "restore" | "invoke" | "active" | "transform"
        uint64_t objId{};
        uintptr_t classPtr{};
        std::string targetLabel;
        std::string summary;
    };
    std::deque<McpActionEntry> mcpActions;
    uint64_t nextMcpActionId{1};
    size_t sharedBackupCount{0};
    std::unordered_map<uint64_t, std::shared_ptr<InspectorTabSnapshot>> tabSnaps;
    std::vector<uint64_t> pendingNewTabIds;
    std::unordered_map<uint64_t, std::pair<uint64_t, uintptr_t>> pendingTabTargets; // tabId -> (objId, staticClassPtr)
    std::vector<UiTabSummary> openTabSummaries;
    std::atomic<uint64_t> nextSharedTabId{100000};
    std::atomic<float> sharedViewportW{1920.f};
    std::atomic<float> sharedViewportH{1080.f};

    // Render-thread UI state
    MainView activeView{MainView::Hierarchy};
    uint64_t activeTabId{0};
    uint64_t nextTabId{2};
    std::deque<OpenTabUiState> tabs;
    bool pickActive{false};
    bool pickUiMode{false};
    bool pickFrozen{false};
    char pickFilter[128]{};
    std::atomic_bool hoverPickInFlight{false};
    std::chrono::steady_clock::time_point lastHoverPickTime{};
    Vec2 lastHoverMouse{-9999.f, -9999.f};
    bool mcpHistoryOpen{false};
    int32_t hierSceneIdx{0};
    int hierActiveOnly{0};
    char hierFilter[128]{};
    std::unordered_set<uint64_t> hierExpanded;
    uint64_t hierSyncedRevision{0};
    uint64_t hierPinnedTargetObjId{0};
    uint64_t hierLastAutoRevealedId{0};
    uint64_t hierScrollResetGen{0};
    bool hierRequestedOnce{false};

    char searchTypeBuf[160]{"UnityEngine.GameObject"};
    char searchNameBuf[160]{};
    int searchActiveOnly{0};
    size_t searchPage{0};

    char typesAsmBuf[128]{};
    char typesClsBuf[160]{};
    size_t typesPage{0};

    std::atomic_bool liveRefreshInFlight{false};
    std::chrono::steady_clock::time_point lastLiveRefreshTime{};

    // Object clipboard (Render thread, UnityExplorer-style Copy / Paste across members & params)
    uint64_t clipObjId{};
    std::string clipText;
    std::string clipLabel;

    // Gizmo viewport interaction state (Render thread)
    struct TransformUndoEntry {
        uint64_t objId{};
        TransformPose before{};
        TransformPose after{};
    };
    std::vector<TransformUndoEntry> tfUndoStack;
    std::vector<TransformUndoEntry> tfRedoStack;
    TransformPose gizmoDragLastPose{};
    bool gizmoDragMoved{};
    GizmoFrame currentGizmoFrame{};
    GizmoPick hoveredGizmo{};
    GizmoDragState gizmoDrag{};
    std::vector<CabbirdUiScreenPrimitiveV1> drawPrims;
    bool prevLeftDown{};
    bool prevRightDown{};
    bool prevMidDown{};
    bool prevKeyW{}, prevKeyE{}, prevKeyR{}, prevKeyG{}, prevKeyEsc{}, prevKeyZ{}, prevKeyY{}, prevKeyF8{};
    float lastViewportW{1920.f};
    float lastViewportH{1080.f};
};

// ---------- Logging & Config Persistence ----------

void LogMsg(Context& c, uint32_t level, std::string_view msg) noexcept {
    try {
        if (c.core && c.core->log) {
            const std::string line = "ObjectInspector: " + std::string(msg);
            c.core->log(c.core->user, level, StringView(line));
        }
    } catch (...) {}
}

std::string SerializeSettings(const Settings& s) {
    return nlohmann::json{
        {"windowWidth", s.windowWidth},
        {"windowHeight", s.windowHeight},
        {"showGizmo", s.showGizmo != 0},
        {"showMove", s.showMove != 0},
        {"showRotate", s.showRotate != 0},
        {"showScale", s.showScale != 0},
        {"localSpace", s.localSpace != 0},
        {"showBounds", s.showBounds != 0},
        {"includeColliders", s.includeColliders != 0},
        {"pickFilterJunk", s.pickFilterJunk != 0},
        {"mcpAllowWrite", s.mcpAllowWrite != 0},
        {"gridStep", s.gridStep},
        {"angleStep", s.angleStep},
        {"evalProperties", s.evalProperties != 0},
        {"showInherited", s.showInherited != 0},
        {"showStatic", s.showStatic != 0},
        {"showNonPublic", s.showNonPublic != 0},
        {"showSpecialMethods", s.showSpecialMethods != 0},
        {"transformExpanded", s.transformExpanded != 0},
        {"hookIgnoreTick", s.hookIgnoreTick != 0},
        {"liveRefresh", s.liveRefresh != 0},
        {"pickUiMode", s.pickUiMode != 0},
        {"hierActiveOnly", s.hierActiveOnly != 0},
        {"searchActiveOnly", s.searchActiveOnly != 0},
        {"pinnedMembers", s.pinnedMembers}
    }.dump();
}

void QueueSaveSettings(Context& c) {
    Settings copy{};
    {
        std::scoped_lock lock(c.settingsMutex);
        copy = c.settings;
    }
    static_cast<void>(c.saves.Queue(SerializeSettings(copy)));
}

void LoadSettings(Context& c) {
    if (!c.config || !c.config->register_schema || !c.config->read) return;
    CabbirdGenerationHandleV1 schemaHandle{};
    if (!Succeeded(c.config->register_schema(
            c.config->user, StringView(kSchemaId), 1,
            {reinterpret_cast<const uint8_t*>(kSettingsSchema), std::strlen(kSettingsSchema)},
            &schemaHandle))) {
        return;
    }
    uint32_t ver = 0;
    size_t sz = 0;
    const auto probe = c.config->read(c.config->user, StringView(kSchemaId), &ver, {nullptr, 0}, &sz);
    if (probe.code == CABBIRD_STATUS_V1_NOT_FOUND || !Succeeded(probe) || ver != 1 || sz == 0 || sz > 32768) {
        return;
    }
    std::vector<uint8_t> buf(sz);
    if (!Succeeded(c.config->read(c.config->user, StringView(kSchemaId), &ver, {buf.data(), buf.size()}, &sz)) || sz > buf.size()) {
        return;
    }
    try {
        const auto j = nlohmann::json::parse(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(sz));
        Settings s{};
        s.windowWidth = std::clamp(j.value("windowWidth", 860.f), 420.f, 8192.f);
        s.windowHeight = std::clamp(j.value("windowHeight", 640.f), 320.f, 8192.f);
        s.showGizmo = j.value("showGizmo", true) ? 1 : 0;
        s.showMove = j.value("showMove", true) ? 1 : 0;
        s.showRotate = j.value("showRotate", false) ? 1 : 0;
        s.showScale = j.value("showScale", false) ? 1 : 0;
        s.localSpace = j.value("localSpace", false) ? 1 : 0;
        s.showBounds = j.value("showBounds", true) ? 1 : 0;
        s.includeColliders = j.value("includeColliders", true) ? 1 : 0;
        s.pickFilterJunk = j.value("pickFilterJunk", true) ? 1 : 0;
        s.mcpAllowWrite = j.value("mcpAllowWrite", false) ? 1 : 0;
        s.gridStep = std::clamp(j.value("gridStep", 0.25), 0.01, 100.0);
        s.angleStep = std::clamp(j.value("angleStep", 15.0), 1.0, 90.0);
        s.evalProperties = j.value("evalProperties", true) ? 1 : 0;
        s.showInherited = j.value("showInherited", true) ? 1 : 0;
        s.showStatic = j.value("showStatic", false) ? 1 : 0;
        s.showNonPublic = j.value("showNonPublic", true) ? 1 : 0;
        s.showSpecialMethods = j.value("showSpecialMethods", false) ? 1 : 0;
        s.transformExpanded = j.value("transformExpanded", false) ? 1 : 0;
        s.hookIgnoreTick = j.value("hookIgnoreTick", true) ? 1 : 0;
        s.liveRefresh = j.value("liveRefresh", true) ? 1 : 0;
        s.pickUiMode = j.value("pickUiMode", false) ? 1 : 0;
        s.hierActiveOnly = j.value("hierActiveOnly", false) ? 1 : 0;
        s.searchActiveOnly = j.value("searchActiveOnly", false) ? 1 : 0;
        s.pinnedMembers.clear();
        if (j.contains("pinnedMembers") && j["pinnedMembers"].is_array()) {
            for (const auto& pm : j["pinnedMembers"]) {
                if (pm.is_string() && s.pinnedMembers.size() < 64) {
                    const std::string p = pm.get<std::string>();
                    if (!p.empty() && p.size() <= 128 &&
                        std::find(s.pinnedMembers.begin(), s.pinnedMembers.end(), p) == s.pinnedMembers.end()) {
                        s.pinnedMembers.push_back(p);
                    }
                }
            }
        }
        std::scoped_lock lock(c.settingsMutex);
        c.settings = s;
    } catch (...) {}
}

void CopyToClipboard(std::string_view text) noexcept {
    try {
        if (text.empty()) return;
        const int wlen = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
        if (wlen <= 0) return;
        if (!OpenClipboard(nullptr)) return;
        struct Guard { ~Guard() { CloseClipboard(); } } guard;
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, static_cast<size_t>(wlen + 1) * sizeof(wchar_t));
        if (!mem) return;
        auto* dst = static_cast<wchar_t*>(GlobalLock(mem));
        if (!dst) { GlobalFree(mem); return; }
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), dst, wlen);
        dst[wlen] = L'\0';
        GlobalUnlock(mem);
        if (!EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, mem)) {
            GlobalFree(mem);
        }
    } catch (...) {}
}

void PushCommand(Context& c, Command cmd) {
    std::scoped_lock lock(c.cmdMutex);
    if (c.cmdQueue.size() > 64) c.cmdQueue.pop_front();
    c.cmdQueue.push_back(std::move(cmd));
}

void QueueGizmoPoseWrite(Context& c, uint64_t objId, const TransformPose& pose,
                         bool writePos, bool writeRot, bool writeScale) {
    std::scoped_lock lock(c.gizmoWriteMutex);
    c.pendingGizmoWrite = {true, objId, pose, writePos, writeRot, writeScale};
}

// ---------- MCP Game-Thread Execution & Worker HTTP Server ----------

void CancelPendingMcpCalls(Context& c) {
    std::deque<std::shared_ptr<McpPendingCall>> pending;
    {
        std::scoped_lock lk(c.mcpMutex);
        pending.swap(c.mcpQueue);
    }
    for (auto& call : pending) {
        std::scoped_lock clk(call->mutex);
        if (call->state == McpCallState::Pending) {
            call->outcome = {nlohmann::json{{"error", "ObjectInspector is stopping"}}, true};
            call->state = McpCallState::Cancelled;
            call->cv.notify_all();
        }
    }
}

mcp::ToolOutcome ExecuteMcpOnGameThread(Context& c, const CabbirdIl2CppApiV2& api,
                                        const CameraProjection& cam,
                                        std::string_view name, const nlohmann::json& args,
                                        std::chrono::steady_clock::time_point frameDeadline) {
    using json = nlohmann::json;
    auto& rt = c.runtime;

    if (name == "inspector_hierarchy") {
        const int32_t scIdx = args.value("sceneIndex", 0);
        const std::string flt = args.value("filter", std::string{});
        const bool actOnly = args.value("activeOnly", false);
        const uint64_t revId = args.value("revealObjId", uint64_t{0});
        const size_t lim = std::clamp<size_t>(args.value("limit", size_t{200}), 1, 600);
        std::unordered_set<uint64_t> emptyExp;
        auto snap = rt.BuildHierarchy(api, scIdx, flt, actOnly, emptyExp, ++c.revCounter, revId, revId != 0,
                                      SnapshotConsumer::Mcp, frameDeadline);
        json scenes = json::array();
        for (const auto& sc : snap->scenes) {
            scenes.push_back({{"index", sc.index}, {"name", sc.name}, {"rootCount", sc.rootCount}});
        }
        json nodes = json::array();
        const size_t n = std::min(snap->nodes.size(), lim);
        for (size_t i = 0; i < n; ++i) {
            const auto& nd = snap->nodes[i];
            nodes.push_back({
                {"objId", nd.objId}, {"name", nd.name}, {"activeSelf", nd.activeSelf},
                {"activeInHierarchy", nd.activeInHierarchy}, {"childCount", nd.childCount},
                {"depth", nd.depth}, {"selected", nd.isSelected}
            });
        }
        json hierOut = {{"activeSceneIndex", snap->activeSceneIndex}, {"scenes", std::move(scenes)},
                        {"totalNodes", snap->nodes.size()}, {"truncated", snap->truncated},
                        {"nodes", std::move(nodes)}};
        if (snap->ddolUnverified) hierOut["ddolUnverified"] = true;
        return {std::move(hierOut), false};
    }

    if (name == "inspector_search") {
        const std::string typeQ = args.value("type", std::string("UnityEngine.GameObject"));
        const std::string nameQ = args.value("query", std::string{});
        const bool actOnly = args.value("activeOnly", false);
        const size_t page = args.value("page", size_t{0});
        const bool forceFresh = args.value("forceFresh", false);
        auto snap = rt.SearchUnityObjects(api, typeQ, nameQ, actOnly, page, ++c.revCounter,
                                          SnapshotConsumer::Mcp, forceFresh, frameDeadline);
        if (!snap->error.empty()) return {json{{"error", snap->error}}, true};
        json items = json::array();
        for (const auto& it : snap->items) {
            items.push_back({
                {"objId", it.objId}, {"name", it.name}, {"type", it.typeName},
                {"active", it.active}, {"rawPtr", FormatHexPtr(it.rawPtr)}, {"owner", it.extra}
            });
        }
        return {json{{"page", snap->page}, {"totalMatched", snap->totalMatched},
                     {"scannedCount", snap->scannedCount}, {"rawTotal", snap->rawTotal},
                     {"scanComplete", snap->scanComplete}, {"truncated", snap->truncated},
                     {"hasNextPage", snap->hasNextPage}, {"canContinueScan", snap->canContinueScan},
                     {"hasMore", snap->hasMore}, {"items", std::move(items)}}, false};
    }

    if (name == "inspector_types") {
        const std::string asmQ = args.value("assembly", std::string{});
        const std::string clsQ = args.value("query", std::string{});
        const size_t page = args.value("page", size_t{0});
        auto snap = rt.SearchIl2CppTypes(api, asmQ, clsQ, page, ++c.revCounter, frameDeadline);
        json items = json::array();
        for (const auto& it : snap->items) {
            items.push_back({
                {"classPtr", FormatHexPtr(it.classPtr)}, {"assembly", it.assembly},
                {"fullName", it.fullName}, {"isValueType", it.isValueType}, {"isEnum", it.isEnum}
            });
        }
        return {json{{"page", snap->page}, {"totalMatched", snap->totalMatched},
                     {"truncated", snap->truncated}, {"hasNextPage", snap->hasNextPage},
                     {"canContinueScan", snap->canContinueScan},
                     {"hasMore", snap->hasMore}, {"items", std::move(items)}}, false};
    }

    auto requireMcpWrite = [&]() -> bool {
        std::scoped_lock lk(c.settingsMutex);
        return c.settings.mcpAllowWrite != 0;
    };
    auto recordMcpAction = [&](std::string kind, uint64_t objId, uintptr_t clsPtr,
                               std::string targetLabel, std::string summary) {
        std::scoped_lock lk(c.snapMutex);
        if (c.mcpActions.size() >= 32) c.mcpActions.pop_front();
        c.mcpActions.push_back({
            c.nextMcpActionId++, std::move(kind), objId, clsPtr,
            std::move(targetLabel), std::move(summary)
        });
    };

    if (name == "inspector_inspect") {
        uint64_t objId = args.value("objId", uint64_t{0});
        uintptr_t clsPtr = 0;
        if (objId == 0 && args.contains("quick") && args["quick"].is_string()) {
            objId = rt.ResolveQuickTarget(api, args["quick"].get<std::string>(), c.player);
            if (!objId) return {json{{"error", "quick target unavailable"}}, true};
        } else if (objId == 0 && args.contains("staticClass") && args["staticClass"].is_string()) {
            const std::string sc = args["staticClass"].get<std::string>();
            if (auto* cls = rt.ResolveClassByFullName(api, sc, frameDeadline)) {
                clsPtr = reinterpret_cast<uintptr_t>(cls);
            } else {
                return {json{{"error", "class not found: " + sc}}, true};
            }
        }
        if (objId == 0 && clsPtr == 0) {
            return {json{{"error", "provide objId, quick, or staticClass"}}, true};
        }

        // H5: default read-only inspect avoids evaluating property getters unless requested;
        // forcing evaluation of skipped/blacklisted getters requires write/invoke permission.
        const bool evalProps = args.value("evalProperties", false);
        const bool incInh = args.value("includeInherited", true);
        const bool incStat = args.value("includeStatic", clsPtr != 0);
        const bool incNonPub = args.value("includeNonPublic", true);
        const bool incSpec = args.value("includeSpecialMethods", false);
        const std::string memFlt = args.value("memberFilter", std::string{});
        const std::string methFlt = args.value("methodFilter", std::string{});
        const size_t arrayPage = args.value("arrayPage", size_t{0});
        const bool continuePage = args.value("continuePage", false);
        std::unordered_set<std::string> forceEval;
        if (args.contains("forceEvalMembers") && args["forceEvalMembers"].is_array()) {
            for (const auto& fe : args["forceEvalMembers"]) {
                if (fe.is_string() && !fe.get<std::string>().empty()) forceEval.insert(fe.get<std::string>());
            }
        }
        if (!forceEval.empty() && !requireMcpWrite()) {
            return {json{{"error", "forceEvalMembers requires 'Allow MCP Write/Invoke' in Object Inspector"}}, true};
        }
        const bool openTab = args.value("openTab", false);

        // O-M1: Always key MCP collection pagination cache under tabId=0 so continuePage=true works
        // consistently whether openTab is true or false, without colliding with UI tab IDs.
        auto snap = rt.InspectObject(api, 0, objId, clsPtr, evalProps, arrayPage,
                                     forceEval.empty() ? nullptr : &forceEval, frameDeadline, continuePage);
        if (!snap->alive) return {json{{"error", "object destroyed or invalid"}}, true};

        if (openTab) {
            const uint64_t uiTabId = c.nextSharedTabId.fetch_add(1);
            if (objId) {
                rt.PinObject(objId);
                c.gameGizmoTargetId = objId;
            }
            auto uiSnap = std::make_shared<InspectorTabSnapshot>(*snap);
            uiSnap->tabId = uiTabId;
            std::scoped_lock lk(c.snapMutex);
            c.tabSnaps[uiTabId] = std::move(uiSnap);
            c.pendingNewTabIds.push_back(uiTabId);
            c.pendingTabTargets[uiTabId] = {objId, clsPtr};
        }

        json out = {
            {"objId", snap->objId}, {"isStaticClass", snap->isStaticClass},
            {"title", snap->title}, {"fullTypeName", snap->fullTypeName},
            {"rawPtr", FormatHexPtr(snap->rawPtr)}, {"hierarchyPath", snap->hierarchyPath},
            {"scene", snap->sceneName}, {"tag", snap->tag}, {"layer", snap->layer},
            {"isGameObject", snap->isGameObject}, {"isComponent", snap->isComponent},
            {"ownerGameObjectId", snap->ownerGameObjectId}, {"parentGameObjectId", snap->parentGameObjectId},
            {"activeSelf", snap->activeSelf}, {"activeInHierarchy", snap->activeInHierarchy}
        };
        if (snap->hasEnabled) out["enabled"] = snap->enabled;
        if (snap->modifiedMemberCount > 0) out["modifiedMemberCount"] = snap->modifiedMemberCount;
        out["totalBackupCount"] = snap->totalBackupCount;
        if (!snap->superChain.empty()) {
            json sc = json::array();
            for (const auto& bc : snap->superChain) {
                sc.push_back({{"shortName", bc.shortName}, {"fullName", bc.fullName}});
            }
            out["superChain"] = std::move(sc);
        }
        if (snap->hasStructParent) {
            out["structParent"] = {{"objId", snap->structParentObjId}, {"label", snap->structParentLabel}};
        }
        if (snap->hasTransform) {
            out["transform"] = {
                {"position", {snap->worldPose.position.x, snap->worldPose.position.y, snap->worldPose.position.z}},
                {"euler", {snap->worldEuler.x, snap->worldEuler.y, snap->worldEuler.z}},
                {"scale", {snap->localScale.x, snap->localScale.y, snap->localScale.z}},
                {"localPosition", {snap->localPos.x, snap->localPos.y, snap->localPos.z}},
                {"localEuler", {snap->localEuler.x, snap->localEuler.y, snap->localEuler.z}},
                {"hasOriginalBackup", snap->hasOriginalTransform}
            };
        }
        if (!snap->components.empty()) {
            json comps = json::array();
            for (const auto& cp : snap->components) {
                json cj = {{"objId", cp.objId}, {"type", cp.typeName}};
                if (cp.hasEnabled) cj["enabled"] = cp.enabled;
                comps.push_back(std::move(cj));
            }
            out["components"] = std::move(comps);
        }
        if (!snap->children.empty()) {
            json ch = json::array();
            for (const auto& ce : snap->children) {
                ch.push_back({{"objId", ce.objId}, {"name", ce.name}, {"activeSelf", ce.activeSelf}, {"childCount", ce.childCount}});
            }
            out["children"] = std::move(ch);
        }
        json mems = json::array();
        for (const auto& m : snap->members) {
            if (m.isInherited && !incInh) continue;
            if (m.isStatic && !incStat && !snap->isStaticClass) continue;
            if (!m.isPublic && !incNonPub) continue;
            if (!memFlt.empty() && !ContainsCaseInsensitive(m.name, memFlt) && !ContainsCaseInsensitive(m.typeName, memFlt)) continue;
            json mj = {
                {"id", m.id}, {"name", m.name}, {"type", m.typeName},
                {"isProperty", m.isProperty}, {"isStatic", m.isStatic},
                {"canWrite", m.canWrite}, {"value", m.displayValue}
            };
            if (m.isLazy) mj["isLazy"] = true;
            if (m.isBlacklisted) mj["isBlacklisted"] = true;
            if (m.isBoxedValueType) mj["isBoxedStruct"] = true;
            if (m.refObjId) mj["refObjId"] = m.refObjId;
            if (m.arrayCount >= 0) mj["arrayCount"] = m.arrayCount;
            if (m.kind == ValueKind::Enum) {
                if (auto eit = snap->enumCatalog.find(m.typeName); eit != snap->enumCatalog.end() && !eit->second.options.empty()) {
                    mj["enumIsFlags"] = eit->second.isFlags;
                }
            }
            mems.push_back(std::move(mj));
            if (mems.size() >= 250) break;
        }
        out["members"] = std::move(mems);
        if (snap->membersTruncated) out["membersTruncated"] = true;
        if (snap->membersHitHardLimit) out["membersHitHardLimit"] = true;

        if (!snap->enumCatalog.empty()) {
            json ecat = json::object();
            for (const auto& [ename, einfo] : snap->enumCatalog) {
                if (einfo.options.empty()) continue;
                json opts = json::array();
                for (const auto& opt : einfo.options) {
                    opts.push_back({{"name", opt.name}, {"value", opt.value}});
                }
                ecat[ename] = {{"isFlags", einfo.isFlags}, {"options", std::move(opts)}};
            }
            if (!ecat.empty()) out["enumCatalog"] = std::move(ecat);
        }

        json meths = json::array();
        for (const auto& m : snap->methods) {
            if (m.isInherited && !incInh) continue;
            if (m.isStatic && !incStat && !snap->isStaticClass && !m.isConstructor) continue;
            if (m.isSpecial && !incSpec) continue;
            if (!methFlt.empty() && !ContainsCaseInsensitive(m.signature, methFlt)) continue;
            json ps = json::array();
            json pdet = json::array();
            for (const auto& p : m.params) {
                ps.push_back(p.typeName);
                json pd = {{"name", p.name}, {"type", p.typeName}};
                if (p.isByRef) pd["isByRef"] = true;
                if (p.isOut) pd["isOut"] = true;
                if (p.isOptional) {
                    pd["isOptional"] = true;
                    if (!p.defaultValue.empty()) pd["defaultValue"] = p.defaultValue;
                }
                pdet.push_back(std::move(pd));
            }
            json mj = {
                {"name", m.name}, {"signature", m.signature}, {"isStatic", m.isStatic},
                {"canInvoke", m.canInvoke}, {"paramTypes", std::move(ps)}, {"params", std::move(pdet)}
            };
            if (m.isConstructor) mj["isConstructor"] = true;
            if (m.isIndexer) mj["isIndexer"] = true;
            if (m.isGeneric) {
                mj["isGeneric"] = true;
                mj["genericParams"] = m.genericParamNames;
            }
            meths.push_back(std::move(mj));
            if (meths.size() >= 200) break;
        }
        out["methods"] = std::move(meths);

        if (snap->isArrayLike) {
            json elems = json::array();
            for (const auto& ae : snap->arrayElements) {
                json ej = {{"index", ae.index}, {"value", ae.displayValue}, {"canWrite", ae.canWrite}};
                if (ae.refObjId) ej["refObjId"] = ae.refObjId;
                if (ae.valueObjId) ej["valueObjId"] = ae.valueObjId;
                if (snap->isDictionary) {
                    ej["key"] = ae.keyDisplay;
                    if (ae.keyRefObjId) ej["keyRefObjId"] = ae.keyRefObjId;
                }
                elems.push_back(std::move(ej));
            }
            out["collectionKind"] = snap->collectionKind;
            out["isDictionary"] = snap->isDictionary;
            out["arrayLength"] = snap->arrayLength;
            out["arrayPage"] = snap->arrayPage;
            out["arrayHasMore"] = snap->arrayHasMore;
            out["arrayHasNextPage"] = snap->arrayHasNextPage;
            out["arrayCanContinue"] = snap->arrayCanContinue;
            out["arrayInvalidated"] = snap->arrayInvalidated;
            out["arrayTruncated"] = snap->arrayTruncated;
            out["arrayCanWrite"] = snap->arrayCanWrite;
            out["elements"] = std::move(elems);
        }
        return {std::move(out), false};
    }

    if (name == "inspector_set_active") {
        if (!requireMcpWrite()) {
            return {json{{"error", "MCP write/invoke is disabled; enable 'Allow MCP Write/Invoke' in Object Inspector"}}, true};
        }
        const uint64_t objId = args.value("objId", uint64_t{0});
        const bool active = args.value("active", true);
        std::string err;
        if (!rt.SetActiveOrEnabled(api, objId, active, err)) {
            return {json{{"error", err.empty() ? "failed to change active/enabled state" : err}}, true};
        }
        Il2CppObject* obj = rt.ResolveObject(api, objId);
        std::string lbl = obj ? rt.UnityObjectName(api, obj) : std::string{};
        if (lbl.empty()) lbl = "#" + std::to_string(objId);
        recordMcpAction("active", objId, 0, lbl, active ? "active=true" : "active=false");
        return {json{{"ok", true}, {"objId", objId}, {"active", active}}, false};
    }

    if (name == "inspector_set_transform") {
        if (!requireMcpWrite()) {
            return {json{{"error", "MCP write/invoke is disabled; enable 'Allow MCP Write/Invoke' in Object Inspector"}}, true};
        }
        const uint64_t objId = args.value("objId", uint64_t{0});
        Il2CppObject* obj = rt.ResolveObject(api, objId);
        Il2CppObject* tf = rt.GetTransformOf(api, obj);
        if (!tf) return {json{{"error", "target has no Transform or is destroyed"}}, true};
        if (args.value("bindGizmo", false)) {
            rt.PinObject(objId);
            c.gameGizmoTargetId = objId;
        }
        const bool isRestore = args.value("restore", false);
        if (isRestore) {
            if (!rt.RestoreTransformBackup(api, objId)) {
                return {json{{"error", "no transform backup stored or restore failed"}}, true};
            }
        } else {
            TransformPose p{};
            rt.ReadTransformPose(api, tf, p);
            bool wp = false, wr = false, ws = false;
            if (args.contains("position") && args["position"].is_array() && args["position"].size() == 3) {
                p.position = {args["position"][0].get<double>(), args["position"][1].get<double>(), args["position"][2].get<double>()};
                wp = true;
            }
            if (args.contains("euler") && args["euler"].is_array() && args["euler"].size() == 3) {
                p.rotation = Quat::FromUnityEuler({args["euler"][0].get<double>(), args["euler"][1].get<double>(), args["euler"][2].get<double>()});
                wr = true;
            }
            if (args.contains("scale") && args["scale"].is_array() && args["scale"].size() == 3) {
                p.scale = {args["scale"][0].get<double>(), args["scale"][1].get<double>(), args["scale"][2].get<double>()};
                ws = true;
            }
            if ((wp || wr || ws) && !rt.WriteTransformWorldPose(api, objId, p, wp, wr, ws)) {
                return {json{{"error", "failed to write Transform"}}, true};
            }
        }
        TransformPose after{};
        rt.ReadTransformPose(api, tf, after);
        const Vec3 eu = after.rotation.ToUnityEuler();
        std::string lbl = rt.UnityObjectName(api, obj);
        if (lbl.empty()) lbl = "#" + std::to_string(objId);
        recordMcpAction(isRestore ? "restore" : "transform", objId, 0, lbl,
                        isRestore ? "Transform restored" : ("pos=(" + FormatDouble(after.position.x, 1) + "," +
                                                            FormatDouble(after.position.y, 1) + "," +
                                                            FormatDouble(after.position.z, 1) + ")"));
        return {json{
            {"ok", true}, {"objId", objId},
            {"position", {after.position.x, after.position.y, after.position.z}},
            {"euler", {eu.x, eu.y, eu.z}},
            {"scale", {after.scale.x, after.scale.y, after.scale.z}}
        }, false};
    }

    if (name == "inspector_set_member") {
        if (!requireMcpWrite()) {
            return {json{{"error", "MCP write/invoke is disabled; enable 'Allow MCP Write/Invoke' in Object Inspector"}}, true};
        }
        const uint64_t objId = args.value("objId", uint64_t{0});
        uintptr_t clsPtr = 0;
        std::string scName;
        if (objId == 0 && args.contains("staticClass") && args["staticClass"].is_string()) {
            scName = args["staticClass"].get<std::string>();
            if (auto* cls = rt.ResolveClassByFullName(api, scName, frameDeadline)) clsPtr = reinterpret_cast<uintptr_t>(cls);
            else return {json{{"error", "class not found: " + scName}}, true};
        }
        const bool hasExpObjId = args.contains("expectedObjId");
        const bool hasExpNull = args.contains("expectedNull");
        const bool hasExpValue = args.contains("expectedValue");
        const bool hasExpCount = args.contains("expectedCount");
        const bool hasAnyExpected = hasExpObjId || hasExpNull || hasExpValue || hasExpCount;
        if (args.value("restoreAll", false)) {
            if (hasAnyExpected) {
                return {json{{"error", "expectedObjId/expectedNull/expectedValue/expectedCount cannot be combined with restoreAll"}}, true};
            }
            size_t restoredCount = 0;
            size_t failedCount = 0;
            size_t skippedExternalCount = 0;
            std::string err;
            const bool allOk = rt.RestoreAllEdits(api, objId, clsPtr, restoredCount, err,
                                                  &failedCount, &skippedExternalCount, frameDeadline);
            const size_t remainingBackups = rt.TotalEditBackupCount();
            std::string lbl = !scName.empty() ? scName : (objId ? ("#" + std::to_string(objId)) : "Global");
            if (objId) {
                if (Il2CppObject* o = rt.ResolveObject(api, objId)) {
                    const std::string un = rt.UnityObjectName(api, o);
                    if (!un.empty()) lbl = un;
                }
            }
            if (restoredCount > 0) {
                recordMcpAction("restore", objId, clsPtr, lbl, "restoreAll (" + std::to_string(restoredCount) + ")");
            }
            if (!allOk || failedCount > 0) {
                return {json{
                    {"ok", false},
                    {"restoredCount", restoredCount},
                    {"failedCount", failedCount},
                    {"skippedExternalCount", skippedExternalCount},
                    {"remainingBackups", remainingBackups},
                    {"error", err.empty() ? "one or more backups failed to restore" : err}
                }, true};
            }
            return {json{
                {"ok", true},
                {"restoredCount", restoredCount},
                {"failedCount", size_t{0}},
                {"skippedExternalCount", skippedExternalCount},
                {"remainingBackups", remainingBackups}
            }, false};
        }
        const uint64_t dictKeyObjId = args.value("keyObjId", uint64_t{0});
        const std::string targetName = args.value("memberName", std::string{});
        if (targetName.empty() && dictKeyObjId == 0) {
            return {json{{"error", "memberName (or keyObjId) is required unless restoreAll=true"}}, true};
        }
        if (objId != 0 && dictKeyObjId != 0 && (targetName.empty() || targetName.rfind("key:", 0) == 0)) {
            if (!args.contains("value") || !args["value"].is_string()) {
                return {json{{"error", "value string is required"}}, true};
            }
            std::string err;
            const std::string keyStr = (targetName.size() >= 4) ? targetName.substr(4) : std::string{};
            const std::string valStr = args["value"].get<std::string>();
            if (!rt.WriteDictionaryEntry(api, objId, -1, keyStr, valStr, err, dictKeyObjId, true, true, frameDeadline)) {
                return {json{{"error", err}}, true};
            }
            recordMcpAction("write", objId, 0, "#" + std::to_string(objId), "key#" + std::to_string(dictKeyObjId) + " = " + valStr);
            return {json{{"ok", true}, {"keyObjId", dictKeyObjId}, {"value", valStr}}, false};
        }
        const bool isArrayIndexTarget = (objId != 0 && dictKeyObjId == 0 &&
            targetName.size() >= 3 && targetName.front() == '[' && targetName.back() == ']');
        if (hasAnyExpected && !isArrayIndexTarget) {
            return {json{{"error", "expectedObjId/expectedNull/expectedValue/expectedCount are only supported for Array/IList index writes (memberName='[<index>]' with objId)"}}, true};
        }
        // Support writing Array/IList elements via memberName="[<index>]" or IDictionary via "key:<k>" / keyObjId
        if (isArrayIndexTarget) {
            if (!args.contains("value") || !args["value"].is_string()) {
                return {json{{"error", "value string is required"}}, true};
            }
            int32_t idx = -1;
            const char* idxBegin = targetName.data() + 1;
            const char* idxEnd = targetName.data() + targetName.size() - 1;
            const auto r = std::from_chars(idxBegin, idxEnd, idx);
            if (r.ec != std::errc{} || r.ptr != idxEnd || idx < 0) {
                return {json{{"error", "invalid array index: " + targetName}}, true};
            }
            std::string err;
            const std::string valStr = args["value"].get<std::string>();
            ExpectedArrayElement exp{};
            int valueGuardCount = 0;
            if (hasExpObjId) {
                const auto& v = args["expectedObjId"];
                if (!(v.is_number_unsigned() || v.is_number_integer()) || v.is_boolean()) {
                    return {json{{"error", "expectedObjId must be a positive integer"}}, true};
                }
                const int64_t signedId = v.is_number_unsigned()
                    ? static_cast<int64_t>(std::min<uint64_t>(v.get<uint64_t>(), static_cast<uint64_t>(INT64_MAX)))
                    : v.get<int64_t>();
                if (signedId <= 0) {
                    return {json{{"error", "expectedObjId must be >= 1"}}, true};
                }
                exp.enabled = true;
                exp.expectedRefObjId = v.get<uint64_t>();
                ++valueGuardCount;
            }
            if (hasExpNull) {
                const auto& v = args["expectedNull"];
                if (!v.is_boolean()) {
                    return {json{{"error", "expectedNull must be a boolean"}}, true};
                }
                if (v.get<bool>()) {
                    exp.enabled = true;
                    exp.expectNullRef = true;
                    ++valueGuardCount;
                }
            }
            if (hasExpValue) {
                const auto& v = args["expectedValue"];
                if (!v.is_string()) {
                    return {json{{"error", "expectedValue must be a string"}}, true};
                }
                exp.enabled = true;
                exp.hasExpectedValue = true;
                exp.expectedEditText = v.get<std::string>();
                ++valueGuardCount;
            }
            if (valueGuardCount > 1) {
                return {json{{"error", "expectedObjId, expectedNull=true, and expectedValue are mutually exclusive"}}, true};
            }
            if (hasExpCount) {
                const auto& v = args["expectedCount"];
                if (!(v.is_number_integer() || v.is_number_unsigned()) || v.is_boolean()) {
                    return {json{{"error", "expectedCount must be a non-negative integer"}}, true};
                }
                if (v.is_number_unsigned()) {
                    const uint64_t cntU = v.get<uint64_t>();
                    if (cntU > static_cast<uint64_t>(INT32_MAX)) {
                        return {json{{"error", "expectedCount exceeds maximum supported collection length"}}, true};
                    }
                    exp.expectedListCount = static_cast<int32_t>(cntU);
                } else {
                    const int64_t cntS = v.get<int64_t>();
                    if (cntS < 0 || cntS > static_cast<int64_t>(INT32_MAX)) {
                        return {json{{"error", "expectedCount must be a non-negative integer"}}, true};
                    }
                    exp.expectedListCount = static_cast<int32_t>(cntS);
                }
                exp.enabled = true;
            }
            if (!rt.WriteArrayElement(api, objId, idx, valStr, err, true, exp.enabled ? &exp : nullptr)) {
                return {json{{"error", err}}, true};
            }
            recordMcpAction("write", objId, 0, "#" + std::to_string(objId), targetName + " = " + valStr);
            return {json{{"ok", true}, {"index", idx}, {"value", valStr}}, false};
        }
        if (objId != 0 && targetName.size() >= 4 && targetName.substr(0, 4) == "key:") {
            if (!args.contains("value") || !args["value"].is_string()) {
                return {json{{"error", "value string is required"}}, true};
            }
            std::string err;
            const std::string keyStr = targetName.substr(4);
            const std::string valStr = args["value"].get<std::string>();
            if (!rt.WriteDictionaryEntry(api, objId, -1, keyStr, valStr, err, 0, true, true, frameDeadline)) {
                return {json{{"error", err}}, true};
            }
            recordMcpAction("write", objId, 0, "#" + std::to_string(objId), targetName + " = " + valStr);
            return {json{{"ok", true}, {"key", keyStr}, {"value", valStr}}, false};
        }
        auto insp = rt.InspectObject(api, 0, objId, clsPtr, false, 0, nullptr, frameDeadline, false, /*skipCollections=*/true);
        if (!insp->alive) return {json{{"error", "object destroyed or invalid"}}, true};

        // O-H5: Exact id match first; reject unqualified name match or not-found when reflection was truncated.
        const MemberEntry* match = nullptr;
        bool matchedByExactId = false;
        size_t nameMatchCount = 0;
        for (const auto& m : insp->members) {
            if (m.id == targetName) {
                match = &m;
                matchedByExactId = true;
                break;
            }
            if (m.name == targetName) {
                if (!match) match = &m;
                ++nameMatchCount;
            }
        }
        if (insp->membersTruncated && (!match || !matchedByExactId)) {
            return {json{{"error", insp->membersHitHardLimit
                ? "member reflection reached hard limit; specify full member id"
                : "member reflection truncated by frame budget; specify full member id or retry"}}, true};
        }
        if (!match) return {json{{"error", "member not found: " + targetName}}, true};
        if (!matchedByExactId && nameMatchCount > 1) {
            return {json{{"error", "ambiguous member name '" + targetName + "'; specify full member id"}}, true};
        }

        std::string err;
        if (args.value("restore", false)) {
            std::string origText;
            if (!rt.RestoreMemberBackup(api, objId, clsPtr, *match, origText, err)) {
                return {json{{"error", err}}, true};
            }
            recordMcpAction("restore", objId, clsPtr, insp->title, match->name + " -> " + origText);
            return {json{{"ok", true}, {"member", match->id}, {"restored", origText}}, false};
        }
        if (!args.contains("value") || !args["value"].is_string()) {
            return {json{{"error", "value string is required unless restore=true"}}, true};
        }
        const std::string valStr = args["value"].get<std::string>();
        if (!rt.WriteMember(api, objId, clsPtr, *match, valStr, err)) {
            return {json{{"error", err}}, true};
        }
        recordMcpAction("write", objId, clsPtr, insp->title, match->name + " = " + valStr);
        return {json{{"ok", true}, {"member", match->id}, {"value", valStr}}, false};
    }

    if (name == "inspector_invoke") {
        if (!requireMcpWrite()) {
            return {json{{"error", "MCP write/invoke is disabled; enable 'Allow MCP Write/Invoke' in Object Inspector"}}, true};
        }
        const uint64_t objId = args.value("objId", uint64_t{0});
        uintptr_t clsPtr = 0;
        if (objId == 0 && args.contains("staticClass") && args["staticClass"].is_string()) {
            const std::string sc = args["staticClass"].get<std::string>();
            if (auto* cls = rt.ResolveClassByFullName(api, sc, frameDeadline)) clsPtr = reinterpret_cast<uintptr_t>(cls);
            else return {json{{"error", "class not found: " + sc}}, true};
        }
        const std::string mName = args.value("methodName", std::string{});
        std::vector<std::string> callArgs;
        if (args.contains("args") && args["args"].is_array()) {
            for (const auto& a : args["args"]) callArgs.push_back(a.is_string() ? a.get<std::string>() : a.dump());
        }
        std::vector<std::string> wantedParamTypes;
        if (args.contains("paramTypes") && args["paramTypes"].is_array()) {
            for (const auto& pt : args["paramTypes"]) if (pt.is_string()) wantedParamTypes.push_back(pt.get<std::string>());
        }
        std::vector<std::string> genericArgs;
        if (args.contains("genericArgs") && args["genericArgs"].is_array()) {
            for (const auto& ga : args["genericArgs"]) if (ga.is_string()) genericArgs.push_back(ga.get<std::string>());
        }

        auto insp = rt.InspectObject(api, 0, objId, clsPtr, false, 0, nullptr, frameDeadline, false, /*skipCollections=*/true);
        if (!insp->alive) return {json{{"error", "object destroyed or invalid"}}, true};
        // O-H5: Never perform overload uniqueness matching on a truncated method list.
        if (insp->membersTruncated) {
            return {json{{"error", insp->membersHitHardLimit
                ? "method reflection reached hard limit; overload set is incomplete"
                : "method reflection truncated by frame budget; retry to resolve complete overload set"}}, true};
        }
        const bool wantCtor = (mName == ".ctor" || mName == "new");
        std::vector<const MethodEntry*> matches;
        for (int pass = 0; pass < 2 && matches.empty(); ++pass) {
            // Pass 0: exact arg count; Pass 1: allow omitting trailing optional params
            for (const auto& m : insp->methods) {
                if (!m.canInvoke) continue;
                const bool nameOk = wantCtor ? m.isConstructor : (m.name == mName);
                if (!nameOk) continue;
                if (!genericArgs.empty() && (!m.isGeneric || m.genericParamNames.size() != genericArgs.size())) continue;
                if (genericArgs.empty() && m.isGeneric) continue;
                if (pass == 0) {
                    if (m.params.size() != callArgs.size()) continue;
                } else {
                    if (callArgs.size() > m.params.size()) continue;
                    bool trailingOpt = true;
                    for (size_t i = callArgs.size(); i < m.params.size(); ++i) {
                        if (!m.params[i].isOptional) { trailingOpt = false; break; }
                    }
                    if (!trailingOpt) continue;
                }
                if (!wantedParamTypes.empty()) {
                    if (wantedParamTypes.size() != m.params.size()) continue;
                    bool ok = true;
                    for (size_t i = 0; i < wantedParamTypes.size(); ++i) {
                        if (m.params[i].typeName != wantedParamTypes[i]) { ok = false; break; }
                    }
                    if (!ok) continue;
                }
                matches.push_back(&m);
            }
        }
        if (matches.empty()) return {json{{"error", "matching method overload not found: " + mName}}, true};
        if (matches.size() > 1) {
            std::string cands;
            for (size_t i = 0; i < matches.size() && i < 6; ++i) {
                if (i > 0) cands += "; ";
                cands += matches[i]->declaringType + "." + matches[i]->signature;
            }
            return {json{{"error", "ambiguous method overload for " + mName +
                                   "; specify paramTypes. Candidates: " + cands}}, true};
        }
        const MethodEntry* match = matches.front();

        std::string disp, objLabel, err;
        uint64_t retObjId = 0;
        if (!rt.InvokeMethod(api, objId, match->methodPtr, callArgs, disp, retObjId, objLabel, err, match, genericArgs)) {
            return {json{{"error", err}}, true};
        }
        json out = {{"ok", true}, {"method", match->signature}, {"result", disp}};
        if (retObjId) {
            out["returnObjId"] = retObjId;
            out["returnLabel"] = objLabel;
        }
        recordMcpAction("invoke", objId, clsPtr, insp->title, match->name + "() -> " + disp);
        return {std::move(out), false};
    }

    if (name == "inspector_pick") {
        const std::string mode = args.value("mode", std::string("3d"));
        const bool uiMode = (mode == "ui");
        const float vpW = c.sharedViewportW.load();
        const float vpH = c.sharedViewportH.load();
        const float px = args.contains("x") && args["x"].is_number() ? args["x"].get<float>() : (vpW * 0.5f);
        const float py = args.contains("y") && args["y"].is_number() ? args["y"].get<float>() : (vpH * 0.5f);
        const bool incCol = args.value("includeColliders", true);
        const bool filterJunk = args.value("filterJunk", true);
        const bool allVisible = args.value("allVisible", false);
        const std::string flt = args.value("filter", std::string{});
        const size_t lim = std::clamp<size_t>(args.value("limit", allVisible ? size_t{64} : size_t{32}), 1, 256);
        const bool openTop = args.value("openTopHit", false);

        CameraProjection pickCam = cam;
        if (vpW > 1.f && vpH > 1.f) {
            pickCam.viewportW = vpW;
            pickCam.viewportH = vpH;
        }
        auto snap = uiMode
            ? rt.PerformPickUI(api, pickCam, px, py, vpW, vpH, ++c.revCounter, allVisible, flt, lim, false,
                               SnapshotConsumer::Mcp, frameDeadline)
            : rt.PerformPick3D(api, pickCam, px, py, ++c.revCounter, incCol, filterJunk, false,
                               SnapshotConsumer::Mcp, frameDeadline);

        if (!uiMode && !flt.empty()) {
            std::vector<PickCandidate> filtered;
            for (auto& h : snap->hits) {
                if (ContainsCaseInsensitive(h.name, flt) || ContainsCaseInsensitive(h.detail, flt)) {
                    filtered.push_back(std::move(h));
                    if (filtered.size() >= lim) break;
                }
            }
            snap->hits = std::move(filtered);
            snap->selectedIndex = snap->hits.empty() ? -1 : 0;
        } else if (snap->hits.size() > lim) {
            snap->hits.resize(lim);
        }

        json hits = json::array();
        for (const auto& h : snap->hits) {
            hits.push_back({{"objId", h.objId}, {"name", h.name}, {"detail", h.detail}, {"distance", h.distance}});
        }
        if (openTop && !snap->hits.empty()) {
            const uint64_t topId = snap->hits[0].objId;
            rt.PinObject(topId);
            if (!uiMode) c.gameGizmoTargetId = topId;
            const uint64_t tabId = kPickSlotTabId;
            auto insp = rt.InspectObject(api, tabId, topId, 0, true, 0, nullptr, frameDeadline);
            std::scoped_lock lk(c.snapMutex);
            c.pickSnap = snap;
            c.tabSnaps[tabId] = std::move(insp);
            c.pendingNewTabIds.push_back(tabId);
            c.pendingTabTargets[tabId] = {topId, 0};
        } else {
            std::scoped_lock lk(c.snapMutex);
            c.pickSnap = snap;
        }
        json out = {{"mode", mode}, {"x", px}, {"y", py}, {"allVisible", allVisible},
                    {"truncated", snap->truncated}, {"canContinue", snap->canContinue},
                    {"hits", std::move(hits)}};
        if (!snap->status.empty()) out["status"] = snap->status;
        return {std::move(out), false};
    }

    if (mcp::IsHookTool(name)) {
        return {json{{"available", false}, {"error", HookMonitor::kUnavailableMessage}}, true};
    }

    return {json{{"error", "unsupported tool"}}, true};
}

std::string_view WebView(CabbirdStringViewV1 v) noexcept {
    return v.data ? std::string_view(v.data, v.size) : std::string_view{};
}

CabbirdStatusV1 WebReply(CabbirdWebResponseV1* res, uint32_t status, std::string_view body) noexcept {
    if (!res) return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {}};
    if (!body.empty() && !res->body.data) return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {}};
    if (body.size() > res->body.size) return {CABBIRD_STATUS_V1_BUFFER_TOO_SMALL, 0, {}};
    if (!body.empty()) std::memcpy(res->body.data, body.data(), body.size());
    res->http_status = status;
    res->content_type = CABBIRD_WEB_CONTENT_TYPE_V1_JSON;
    res->body_size = body.size();
    return Ok();
}

CabbirdStatusV1 CABBIRD_CALL ServeMcp(void* raw, const CabbirdWebRequestV1* req,
                                      CabbirdWebResponseV1* res) noexcept {
    auto* c = static_cast<Context*>(raw);
    if (!c || !req) return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {}};
    try {
        const std::string_view path = WebView(req->path);
        if (path == "/api/i18n") {
            if (WebView(req->method) != "GET") return WebReply(res, 405, "{\"error\":\"method_not_allowed\"}");
            const auto& tr = c->text;
            const nlohmann::json body = {
                {"locale", tr.Locale()},
                {"title", tr.Text("web.title", "Object Inspector MCP")},
                {"copy", tr.Text("web.copy", "Copy configuration")},
                {"copied", tr.Text("web.copied", "Copied")},
                {"failed", tr.Text("web.failed", "Copy failed")},
                {"noToken", tr.Text("web.no_token", "Session token missing; reopen this page from Object Inspector")}
            };
            return WebReply(res, 200, mcp::DumpJson(body));
        }
        if (path != "/api/mcp") return WebReply(res, 404, "{\"error\":\"not_found\"}");
        if (WebView(req->method) != "POST") return WebReply(res, 405, "{\"error\":\"method_not_allowed\"}");

        const std::string replyBody = mcp::HandleRequest(WebView(req->body), [&](std::string_view tool, const nlohmann::json& args) -> mcp::ToolOutcome {
            using json = nlohmann::json;
            if (tool == "inspector_status") {
                std::shared_ptr<GizmoRenderSnapshot> gSnap;
                std::shared_ptr<PickSnapshot> pSnap;
                std::shared_ptr<HookMonitorSnapshot> hSnap;
                std::vector<UiTabSummary> tabs;
                size_t backupCnt = 0;
                bool allowWr = false;
                {
                    std::scoped_lock lk(c->snapMutex);
                    gSnap = c->gizmoSnap;
                    pSnap = c->pickSnap;
                    hSnap = c->hookSnap;
                    tabs = c->openTabSummaries;
                    backupCnt = c->sharedBackupCount;
                }
                {
                    std::scoped_lock lk(c->settingsMutex);
                    allowWr = c->settings.mcpAllowWrite != 0;
                }
                json out = {
                    {"runtimeReady", gSnap && gSnap->runtimeReady},
                    {"allowWrite", allowWr},
                    {"totalBackupCount", backupCnt}
                };
                out["hooks"] = {
                    {"available", c->hookMonitor.IsAvailable()},
                    {"activeRules", size_t{0}},
                    {"degradedRules", size_t{0}},
                    {"totalRules", size_t{0}},
                    {"paused", hSnap ? hSnap->paused : false},
                    {"ignoreTick", hSnap ? hSnap->ignoreTick : true},
                    {"eventCount", size_t{0}}
                };
                if (!c->hookMonitor.IsAvailable()) {
                    out["hooks"]["reason"] = "Method call monitor is unavailable on stock host SDK";
                }
                if (gSnap && gSnap->camera.valid) {
                    out["camera"] = {
                        {"position", {gSnap->camera.cameraPos.x, gSnap->camera.cameraPos.y, gSnap->camera.cameraPos.z}},
                        {"viewport", {c->sharedViewportW.load(), c->sharedViewportH.load()}}
                    };
                }
                if (gSnap && gSnap->hasPlayerPos) {
                    out["playerPosition"] = {gSnap->playerPos.x, gSnap->playerPos.y, gSnap->playerPos.z};
                }
                if (gSnap && gSnap->hasTarget) {
                    const Vec3 eu = gSnap->pose.rotation.ToUnityEuler();
                    out["gizmoTarget"] = {
                        {"objId", gSnap->targetObjId}, {"name", gSnap->targetName},
                        {"position", {gSnap->pose.position.x, gSnap->pose.position.y, gSnap->pose.position.z}},
                        {"euler", {eu.x, eu.y, eu.z}},
                        {"scale", {gSnap->pose.scale.x, gSnap->pose.scale.y, gSnap->pose.scale.z}}
                    };
                }
                json jTabs = json::array();
                for (const auto& t : tabs) {
                    jTabs.push_back({
                        {"tabId", t.tabId}, {"objId", t.objId}, {"title", t.title},
                        {"type", t.fullTypeName}, {"isStatic", t.isStatic},
                        {"isPickTab", t.isPickTab}, {"active", t.isActive}
                    });
                }
                out["openTabs"] = std::move(jTabs);
                if (pSnap && !pSnap->hits.empty()) {
                    json hits = json::array();
                    for (const auto& h : pSnap->hits) {
                        hits.push_back({{"objId", h.objId}, {"name", h.name}, {"detail", h.detail}, {"distance", h.distance}});
                    }
                    out["lastPick"] = {{"mode", pSnap->isUiMode ? "ui" : "3d"}, {"selectedIndex", pSnap->selectedIndex}, {"hits", std::move(hits)}};
                }
                return {std::move(out), false};
            }

            if (!c->running.load()) return {json{{"error", "ObjectInspector is not running"}}, true};
            auto call = std::make_shared<McpPendingCall>();
            call->toolName = std::string(tool);
            call->arguments = args;
            // H4: uniform deadline safely inside host's 5s HTTP request timeout
            call->deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(4000);
            {
                std::scoped_lock lk(c->mcpMutex);
                if (c->mcpQueue.size() > 32) return {json{{"error", "MCP queue full"}}, true};
                c->mcpQueue.push_back(call);
            }
            std::unique_lock lk(call->mutex);
            call->cv.wait_until(lk, call->deadline, [&]() {
                return call->state == McpCallState::Completed ||
                       call->state == McpCallState::Cancelled ||
                       !c->running.load();
            });
            if (call->state == McpCallState::Completed) {
                return call->outcome;
            }
            if (call->state == McpCallState::Pending) {
                call->state = McpCallState::Cancelled;
                return {json{{"error", "timed out waiting for game tick (cancelled before execution)"}}, true};
            }
            if (call->state == McpCallState::Running) {
                return {json{{"error", "timed out while request was already executing on game thread"}}, true};
            }
            return call->outcome.payload.is_null()
                ? mcp::ToolOutcome{json{{"error", "MCP request cancelled"}}, true}
                : call->outcome;
        }, c->hookMonitor.IsAvailable());
        return replyBody.empty() ? WebReply(res, 202, {}) : WebReply(res, 200, replyBody);
    } catch (...) {
        return WebReply(res, 500, "{\"error\":\"internal\"}");
    }
}

void RegisterMcp(Context& c) {
    if (!c.web || !c.web->register_application) return;
    CabbirdGenerationHandleV1 app{};
    if (!Succeeded(c.web->register_application(c.web->user, StringView("assets/mcp"), ServeMcp, &c, &app))) {
        return;
    }
    c.webAppHandle = app;
    if (!c.web->application_url) return;
    size_t sz = 0;
    if (!Succeeded(c.web->application_url(c.web->user, app, nullptr, &sz)) || sz < 2) return;
    std::string url(sz, '\0');
    if (!Succeeded(c.web->application_url(c.web->user, app, url.data(), &sz)) || sz < 2 || sz > url.size()) return;
    url.resize(sz - 1);
    c.mcpUrl = std::move(url);
}

// ---------- Game-Thread Callback (Strictly inside with_runtime_v2) ----------

CabbirdStatusV1 CABBIRD_CALL RunGameTick(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        if (!api || api->struct_size < sizeof(CabbirdIl2CppApiV2) || !c.running.load()) {
            return Ok();
        }
        auto& rt = c.runtime;
        if (!rt.EnsureMeta(*api)) {
            c.hoverPickInFlight.store(false);
            return Ok();
        }
        const auto tickNow = std::chrono::steady_clock::now();
        if (tickNow - c.lastCacheMaintenanceTime >= std::chrono::seconds(1)) {
            c.lastCacheMaintenanceTime = tickNow;
            rt.MaintainRuntimeCaches(*api);
        }

        // 1. Apply any live coalesced 3D gizmo drag immediately
        Context::PendingGizmoWrite gw{};
        {
            std::scoped_lock lock(c.gizmoWriteMutex);
            if (c.pendingGizmoWrite.valid) {
                gw = c.pendingGizmoWrite;
                c.pendingGizmoWrite.valid = false;
            }
        }
        if (gw.valid && gw.objId) {
            rt.WriteTransformWorldPose(*api, gw.objId, gw.pose, gw.writePos, gw.writeRot, gw.writeScale);
        }

        // 2. Capture live camera projection + player position
        CameraProjection cam{};
        rt.ReadCameraProjection(*api, cam);
        Vec3 playerPos{};
        bool hasPlayerPos = false;
        if (c.player && c.player->snapshot) {
            CabbirdUnityPlayerSnapshotV1 ps{sizeof(ps)};
            if (Succeeded(c.player->snapshot(c.player->user, &ps)) &&
                (ps.flags & CABBIRD_UNITY_PLAYER_V1_VALID) != 0) {
                playerPos = {ps.position[0], ps.position[1], ps.position[2]};
                hasPlayerPos = true;
            }
        }

        Settings curSettings{};
        {
            std::scoped_lock lock(c.settingsMutex);
            curSettings = c.settings;
        }

        // 3. Drain queued commands from Render thread within a unified single-frame budget (M4)
        const auto frameDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(14);
        size_t executedUiCmds = 0;
        for (;;) {
            if (executedUiCmds > 0 && std::chrono::steady_clock::now() >= frameDeadline) break;
            Command cmd{};
            {
                std::scoped_lock lock(c.cmdMutex);
                if (c.cmdQueue.empty()) break;
                cmd = std::move(c.cmdQueue.front());
                c.cmdQueue.pop_front();
            }
            ++executedUiCmds;
            switch (cmd.kind) {
                case CommandKind::RefreshHierarchy: {
                    const uint64_t hlObj = cmd.objId ? cmd.objId : c.gameGizmoTargetId;
                    auto snap = rt.BuildHierarchy(*api, cmd.sceneIndex, cmd.textA, cmd.flagA, cmd.expandedIds,
                                                  ++c.revCounter, hlObj, cmd.flagB, SnapshotConsumer::Ui, frameDeadline);
                    std::scoped_lock lock(c.snapMutex);
                    c.hierarchySnap = std::move(snap);
                    break;
                }
                case CommandKind::SearchObjects: {
                    auto snap = rt.SearchUnityObjects(*api, cmd.textA, cmd.textB, cmd.flagA, cmd.page, ++c.revCounter,
                                                      SnapshotConsumer::Ui, cmd.flagB, frameDeadline);
                    std::scoped_lock lock(c.snapMutex);
                    c.searchSnap = std::move(snap);
                    break;
                }
                case CommandKind::SearchTypes: {
                    auto snap = rt.SearchIl2CppTypes(*api, cmd.textA, cmd.textB, cmd.page, ++c.revCounter, frameDeadline);
                    std::scoped_lock lock(c.snapMutex);
                    c.typesSnap = std::move(snap);
                    break;
                }
                case CommandKind::PickAtScreen: {
                    CameraProjection pickCam = cam;
                    if (cmd.vpW > 1.f && cmd.vpH > 1.f) {
                        pickCam.viewportW = cmd.vpW;
                        pickCam.viewportH = cmd.vpH;
                    }
                    auto snap = cmd.flagA
                        ? rt.PerformPickUI(*api, pickCam, cmd.screenX, cmd.screenY, cmd.vpW, cmd.vpH, ++c.revCounter,
                                           false, {}, 32, false, SnapshotConsumer::Ui, frameDeadline)
                        : rt.PerformPick3D(*api, pickCam, cmd.screenX, cmd.screenY, ++c.revCounter,
                                           curSettings.includeColliders != 0, curSettings.pickFilterJunk != 0, false,
                                           SnapshotConsumer::Ui, frameDeadline);
                    uint64_t autoTabObj = 0;
                    if (!snap->hits.empty() && snap->selectedIndex >= 0 &&
                        static_cast<size_t>(snap->selectedIndex) < snap->hits.size()) {
                        autoTabObj = snap->hits[static_cast<size_t>(snap->selectedIndex)].objId;
                        rt.PinObject(autoTabObj);
                        if (!snap->isUiMode) {
                            c.gameGizmoTargetId = autoTabObj;
                        }
                    }
                    std::shared_ptr<InspectorTabSnapshot> autoInspect;
                    if (autoTabObj && cmd.tabId) {
                        autoInspect = rt.InspectObject(*api, cmd.tabId, autoTabObj, 0, curSettings.evalProperties != 0,
                                                       0, nullptr, frameDeadline);
                    }
                    std::scoped_lock lock(c.snapMutex);
                    c.pickSnap = std::move(snap);
                    if (autoInspect) {
                        c.tabSnaps[cmd.tabId] = autoInspect;
                        c.pendingNewTabIds.push_back(cmd.tabId);
                        c.pendingTabTargets[cmd.tabId] = {autoTabObj, 0};
                    }
                    break;
                }
                case CommandKind::HoverPickAtScreen: {
                    CameraProjection pickCam = cam;
                    if (cmd.vpW > 1.f && cmd.vpH > 1.f) {
                        pickCam.viewportW = cmd.vpW;
                        pickCam.viewportH = cmd.vpH;
                    }
                    auto snap = cmd.flagA
                        ? rt.PerformPickUI(*api, pickCam, cmd.screenX, cmd.screenY, cmd.vpW, cmd.vpH, ++c.revCounter,
                                           false, {}, 16, true, SnapshotConsumer::Ui, frameDeadline)
                        : rt.PerformPick3D(*api, pickCam, cmd.screenX, cmd.screenY, ++c.revCounter,
                                           curSettings.includeColliders != 0, curSettings.pickFilterJunk != 0, true,
                                           SnapshotConsumer::Ui, frameDeadline);
                    {
                        std::scoped_lock lock(c.snapMutex);
                        c.hoverPickSnap = std::move(snap);
                    }
                    c.hoverPickInFlight.store(false);
                    break;
                }
                case CommandKind::OpenQuickTarget: {
                    const uint64_t objId = rt.ResolveQuickTarget(*api, cmd.textA, c.player);
                    if (objId && cmd.tabId) {
                        rt.PinObject(objId);
                        c.gameGizmoTargetId = objId;
                        auto insp = rt.InspectObject(*api, cmd.tabId, objId, 0, curSettings.evalProperties != 0,
                                                     0, nullptr, frameDeadline);
                        std::scoped_lock lock(c.snapMutex);
                        c.tabSnaps[cmd.tabId] = std::move(insp);
                        c.pendingNewTabIds.push_back(cmd.tabId);
                        c.pendingTabTargets[cmd.tabId] = {objId, 0};
                    }
                    break;
                }
                case CommandKind::OpenObjectTab:
                case CommandKind::RefreshTab: {
                    if (cmd.objId) rt.PinObject(cmd.objId);
                    if (cmd.flagA && cmd.objId) c.gameGizmoTargetId = cmd.objId;
                    auto insp = rt.InspectObject(*api, cmd.tabId, cmd.objId, cmd.classPtr, curSettings.evalProperties != 0,
                                                 cmd.page, nullptr, frameDeadline, cmd.flagB);
                    {
                        std::scoped_lock lock(c.snapMutex);
                        c.tabSnaps[cmd.tabId] = std::move(insp);
                    }
                    if (cmd.flagC) c.liveRefreshInFlight.store(false);
                    break;
                }
                case CommandKind::OpenStaticTab: {
                    auto insp = rt.InspectObject(*api, cmd.tabId, 0, cmd.classPtr, curSettings.evalProperties != 0,
                                                 0, nullptr, frameDeadline);
                    {
                        std::scoped_lock lock(c.snapMutex);
                        c.tabSnaps[cmd.tabId] = std::move(insp);
                    }
                    if (cmd.flagC) c.liveRefreshInFlight.store(false);
                    break;
                }
                case CommandKind::CloseTab: {
                    for (uint64_t uid : cmd.unpinIds) {
                        if (uid && uid != c.gameGizmoTargetId) rt.UnpinObject(uid);
                    }
                    if (cmd.unpinIds.empty() && cmd.objId && cmd.objId != c.gameGizmoTargetId) {
                        rt.UnpinObject(cmd.objId);
                    }
                    if (cmd.tabId != 0) {
                        rt.ClearCollectionPageCache(cmd.tabId);
                        std::scoped_lock lock(c.snapMutex);
                        c.tabSnaps.erase(cmd.tabId);
                    }
                    break;
                }
                case CommandKind::SetGizmoTarget: {
                    if (c.gameGizmoTargetId && c.gameGizmoTargetId != cmd.objId && !cmd.flagB) {
                        rt.UnpinObject(c.gameGizmoTargetId);
                    }
                    c.gameGizmoTargetId = cmd.objId;
                    if (cmd.objId) rt.PinObject(cmd.objId);
                    break;
                }
                case CommandKind::SetGameObjectActive: {
                    std::string err;
                    if (Il2CppObject* obj = rt.ResolveObject(*api, cmd.objId)) {
                        if (Il2CppObject* go = rt.GetGameObjectOf(*api, obj)) {
                            const uint64_t goId = (go == obj) ? cmd.objId : rt.TrackObject(*api, go);
                            if (goId) static_cast<void>(rt.SetActiveOrEnabled(*api, goId, cmd.flagA, err));
                        }
                    }
                    if (cmd.tabId) {
                        auto insp = rt.InspectObject(*api, cmd.tabId, cmd.objId, 0, curSettings.evalProperties != 0,
                                                     0, nullptr, frameDeadline);
                        std::scoped_lock lock(c.snapMutex);
                        c.tabSnaps[cmd.tabId] = std::move(insp);
                    }
                    break;
                }
                case CommandKind::SetComponentEnabled: {
                    std::string err;
                    static_cast<void>(rt.SetActiveOrEnabled(*api, cmd.objId, cmd.flagA, err));
                    if (cmd.tabId) {
                        auto insp = rt.InspectObject(*api, cmd.tabId, cmd.classPtr ? 0 : cmd.objId, cmd.classPtr,
                                                     curSettings.evalProperties != 0, 0, nullptr, frameDeadline);
                        std::scoped_lock lock(c.snapMutex);
                        c.tabSnaps[cmd.tabId] = std::move(insp);
                    }
                    break;
                }
                case CommandKind::WriteTransform: {
                    rt.WriteTransformWorldPose(*api, cmd.objId, cmd.pose, cmd.flagA, cmd.flagB, cmd.flagC);
                    if (cmd.tabId) {
                        const uint64_t refObj = cmd.tabObjId ? cmd.tabObjId : cmd.objId;
                        auto insp = rt.InspectObject(*api, cmd.tabId, refObj, 0, curSettings.evalProperties != 0,
                                                     0, nullptr, frameDeadline);
                        std::scoped_lock lock(c.snapMutex);
                        c.tabSnaps[cmd.tabId] = std::move(insp);
                    }
                    break;
                }
                case CommandKind::RestoreTransform: {
                    const bool ok = rt.RestoreTransformBackup(*api, cmd.objId);
                    if (cmd.tabId) {
                        const uint64_t refObj = cmd.tabObjId ? cmd.tabObjId : cmd.objId;
                        auto insp = rt.InspectObject(*api, cmd.tabId, refObj, 0, curSettings.evalProperties != 0,
                                                     0, nullptr, frameDeadline);
                        if (!ok) insp->lastError = c.text.Text("err.restore_transform", "No transform backup stored or restore failed");
                        std::scoped_lock lock(c.snapMutex);
                        c.tabSnaps[cmd.tabId] = std::move(insp);
                    }
                    break;
                }
                case CommandKind::MoveObjectToPlayer: {
                    if (hasPlayerPos && cmd.objId) {
                        TransformPose p{};
                        p.position = playerPos + Vec3{0.0, 0.5, 0.0};
                        rt.WriteTransformWorldPose(*api, cmd.objId, p, true, false, false);
                    }
                    if (cmd.tabId) {
                        const uint64_t refObj = cmd.tabObjId ? cmd.tabObjId : cmd.objId;
                        auto insp = rt.InspectObject(*api, cmd.tabId, refObj, 0, curSettings.evalProperties != 0,
                                                     0, nullptr, frameDeadline);
                        std::scoped_lock lock(c.snapMutex);
                        c.tabSnaps[cmd.tabId] = std::move(insp);
                    }
                    break;
                }
                case CommandKind::WriteMember: {
                    std::string err;
                    const bool ok = rt.WriteMember(*api, cmd.objId, cmd.classPtr, cmd.member, cmd.textA, err);
                    const auto errCode = ok ? InspectorErrorCode::None : rt.lastErrorCode;
                    auto insp = rt.InspectObject(*api, cmd.tabId, cmd.objId, cmd.classPtr, curSettings.evalProperties != 0,
                                                 0, nullptr, frameDeadline);
                    insp->lastError = ok ? std::string{} : std::move(err);
                    insp->lastErrorCode = errCode;
                    std::scoped_lock lock(c.snapMutex);
                    c.tabSnaps[cmd.tabId] = std::move(insp);
                    break;
                }
                case CommandKind::RestoreMember: {
                    std::string restoredText;
                    std::string err;
                    const bool ok = rt.RestoreMemberBackup(*api, cmd.objId, cmd.classPtr, cmd.member, restoredText, err);
                    const auto errCode = ok ? InspectorErrorCode::None : rt.lastErrorCode;
                    auto insp = rt.InspectObject(*api, cmd.tabId, cmd.objId, cmd.classPtr, curSettings.evalProperties != 0,
                                                 0, nullptr, frameDeadline);
                    insp->lastError = ok ? std::string{} : std::move(err);
                    insp->lastErrorCode = errCode;
                    std::scoped_lock lock(c.snapMutex);
                    c.tabSnaps[cmd.tabId] = std::move(insp);
                    break;
                }
                case CommandKind::RestoreAllEdits: {
                    size_t restoredCount = 0;
                    size_t failedCount = 0;
                    size_t skippedExternalCount = 0;
                    std::string err;
                    const bool ok = rt.RestoreAllEdits(*api, cmd.objId, cmd.classPtr, restoredCount, err,
                                                       &failedCount, &skippedExternalCount, frameDeadline);
                    auto errCode = ok ? InspectorErrorCode::None : rt.lastErrorCode;
                    if (cmd.tabId) {
                        auto insp = rt.InspectObject(*api, cmd.tabId, cmd.objId, cmd.classPtr, curSettings.evalProperties != 0,
                                                     cmd.page, nullptr, frameDeadline);
                        if (!ok && err.empty() && failedCount > 0) {
                            const std::string cntStr = std::to_string(failedCount);
                            const std::array<std::string_view, 1> eArgs{cntStr};
                            err = c.text.Format("err.restore_partial_failed", "Failed to restore {0} edit(s)", eArgs);
                            errCode = InspectorErrorCode::None;
                        }
                        if (skippedExternalCount > 0) {
                            const std::string skStr = std::to_string(skippedExternalCount);
                            if (restoredCount > 0) {
                                const std::string rsStr = std::to_string(restoredCount);
                                const std::array<std::string_view, 2> nArgs{rsStr, skStr};
                                insp->lastNotice = c.text.Format(
                                    "msg.restore_restored_and_skipped",
                                    "Restored {0} edit(s); skipped {1} externally modified entry(s) to avoid overwriting game state",
                                    nArgs);
                            } else {
                                const std::array<std::string_view, 1> nArgs{skStr};
                                insp->lastNotice = c.text.Format(
                                    "msg.restore_skipped_external",
                                    "Skipped {0} externally modified entry(s) to avoid overwriting game state",
                                    nArgs);
                            }
                        }
                        insp->lastError = ok ? std::string{} : std::move(err);
                        insp->lastErrorCode = errCode;
                        std::scoped_lock lock(c.snapMutex);
                        c.tabSnaps[cmd.tabId] = std::move(insp);
                    }
                    break;
                }
                case CommandKind::EvalMember: {
                    std::string err;
                    bool ok = true;
                    std::shared_ptr<InspectorTabSnapshot> existing;
                    {
                        std::scoped_lock lk(c.snapMutex);
                        auto it = c.tabSnaps.find(cmd.tabId);
                        if (it != c.tabSnaps.end()) existing = it->second;
                    }
                    auto updated = existing
                        ? std::make_shared<InspectorTabSnapshot>(*existing)
                        : rt.InspectObject(*api, cmd.tabId, cmd.objId, cmd.classPtr, curSettings.evalProperties != 0,
                                           0, nullptr, frameDeadline);
                    for (auto& m : updated->members) {
                        if (m.id == cmd.member.id) {
                            ok = rt.EvalLazyProperty(*api, cmd.objId, cmd.classPtr, updated->title, m, err);
                            break;
                        }
                    }
                    updated->lastError = ok ? std::string{} : std::move(err);
                    updated->lastErrorCode = ok ? InspectorErrorCode::None : rt.lastErrorCode;
                    std::scoped_lock lock(c.snapMutex);
                    c.tabSnaps[cmd.tabId] = std::move(updated);
                    break;
                }
                case CommandKind::WriteArrayElement: {
                    std::string err;
                    const bool ok = cmd.flagA
                        ? rt.WriteDictionaryEntry(*api, cmd.objId, cmd.sceneIndex, cmd.textB, cmd.textA, err,
                                                  cmd.auxObjId, true, true, frameDeadline)
                        : rt.WriteArrayElement(*api, cmd.objId, cmd.sceneIndex, cmd.textA, err, true,
                                               cmd.expectedElem.enabled ? &cmd.expectedElem : nullptr);
                    const auto errCode = ok ? InspectorErrorCode::None : rt.lastErrorCode;
                    auto insp = rt.InspectObject(*api, cmd.tabId, cmd.objId, cmd.classPtr, curSettings.evalProperties != 0,
                                                 cmd.page, nullptr, frameDeadline);
                    insp->lastError = ok ? std::string{} : std::move(err);
                    insp->lastErrorCode = errCode;
                    std::scoped_lock lock(c.snapMutex);
                    c.tabSnaps[cmd.tabId] = std::move(insp);
                    break;
                }
                case CommandKind::InvokeMethod: {
                    std::string disp, objLabel, err;
                    uint64_t retObjId = 0;
                    const MethodEntry* hint = (!cmd.methodMeta.id.empty() || cmd.methodMeta.isSyntheticDefaultCtor) ? &cmd.methodMeta : nullptr;
                    const bool ok = rt.InvokeMethod(*api, cmd.objId, cmd.methodPtr, cmd.invokeArgs, disp, retObjId, objLabel, err, hint, cmd.genericArgs);
                    const auto errCode = ok ? InspectorErrorCode::None : rt.lastErrorCode;
                    auto insp = rt.InspectObject(*api, cmd.tabId, cmd.objId, cmd.classPtr, curSettings.evalProperties != 0,
                                                 0, nullptr, frameDeadline);
                    insp->lastInvokeResult = std::move(disp);
                    insp->lastInvokeResultObjId = retObjId;
                    insp->lastInvokeResultObjLabel = std::move(objLabel);
                    insp->lastError = ok ? std::string{} : std::move(err);
                    insp->lastErrorCode = errCode;
                    std::scoped_lock lock(c.snapMutex);
                    c.tabSnaps[cmd.tabId] = std::move(insp);
                    break;
                }
            }
        }

        // 3b. Drain synchronous MCP tool calls from Worker thread within the same frame budget (M4)
        size_t executedMcpCalls = 0;
        for (;;) {
            std::shared_ptr<McpPendingCall> call;
            const bool allowWork = (executedUiCmds == 0 && executedMcpCalls == 0) ||
                                   (std::chrono::steady_clock::now() < frameDeadline);
            {
                std::scoped_lock lk(c.mcpMutex);
                if (c.mcpQueue.empty()) break;
                const auto& front = c.mcpQueue.front();
                bool expired = false;
                {
                    std::scoped_lock clk(front->mutex);
                    expired = (front->state != McpCallState::Pending ||
                               std::chrono::steady_clock::now() >= front->deadline);
                }
                if (!allowWork && !expired) break;
                call = std::move(c.mcpQueue.front());
                c.mcpQueue.pop_front();
            }
            {
                std::scoped_lock clk(call->mutex);
                if (call->state != McpCallState::Pending ||
                    std::chrono::steady_clock::now() >= call->deadline) {
                    if (call->state == McpCallState::Pending) {
                        call->outcome = {nlohmann::json{{"error", "MCP request expired before execution"}}, true};
                        call->state = McpCallState::Cancelled;
                        call->cv.notify_all();
                    }
                    continue;
                }
                call->state = McpCallState::Running;
            }
            ++executedMcpCalls;
            mcp::ToolOutcome res{};
            try {
                res = ExecuteMcpOnGameThread(c, *api, cam, call->toolName, call->arguments, frameDeadline);
            } catch (const std::exception& e) {
                res = {nlohmann::json{{"error", std::string("invalid argument or runtime error: ") + e.what()}}, true};
            } catch (...) {
                res = {nlohmann::json{{"error", "unexpected exception on game thread"}}, true};
            }
            std::scoped_lock clk(call->mutex);
            call->outcome = std::move(res);
            call->state = McpCallState::Completed;
            call->cv.notify_all();
        }

        // 4. Publish live Gizmo + Camera snapshot every game tick
        auto gSnap = std::make_shared<GizmoRenderSnapshot>();
        gSnap->runtimeReady = true;
        gSnap->camera = cam;
        gSnap->hasPlayerPos = hasPlayerPos;
        gSnap->playerPos = playerPos;

        if (c.gameGizmoTargetId) {
            if (Il2CppObject* targetObj = rt.ResolveObject(*api, c.gameGizmoTargetId)) {
                Il2CppObject* tf = rt.GetTransformOf(*api, targetObj);
                if (tf && rt.ReadTransformPose(*api, tf, gSnap->pose)) {
                    gSnap->hasTarget = true;
                    gSnap->targetObjId = c.gameGizmoTargetId;
                    Il2CppObject* go = rt.GetGameObjectOf(*api, targetObj);
                    gSnap->targetName = rt.UnityObjectName(*api, go ? go : targetObj);
                    gSnap->anchor = gSnap->pose.position;
                    Vec3 bCenter{};
                    if (go && rt.ComputeObjectBounds(*api, go, gSnap->boundsCorners, bCenter)) {
                        gSnap->hasBounds = true;
                        gSnap->anchor = bCenter;
                    }
                }
            } else {
                c.gameGizmoTargetId = 0;
            }
        }
        {
            std::scoped_lock lock(c.snapMutex);
            c.gizmoSnap = std::move(gSnap);
            c.sharedBackupCount = rt.TotalEditBackupCount();
        }

        // 5. Publish degraded hook monitor availability snapshot when changed
        const uint64_t hRev = c.hookMonitor.Revision();
        if (hRev != c.hookSnapPublishedRev) {
            auto hSnap = c.hookMonitor.BuildSnapshot();
            c.hookSnapPublishedRev = hSnap->revision;
            std::scoped_lock lock(c.snapMutex);
            c.hookSnap = std::move(hSnap);
        }
    } catch (...) {}
    return Ok();
}

// ---------- Render-Thread Viewport Interaction & 3D Gizmo Drawing ----------

bool KeyDown(const CabbirdInputSnapshotV1& in, uint32_t vk) noexcept {
    if (vk >= 256) return false;
    return (in.keys[vk >> 3u] & (1u << (vk & 7u))) != 0;
}

bool TransformPoseChanged(const TransformPose& a, const TransformPose& b) noexcept {
    const Vec3 dp = a.position - b.position;
    const Vec3 ds = a.scale - b.scale;
    const double qDot = std::fabs(a.rotation.w * b.rotation.w + a.rotation.x * b.rotation.x +
                                  a.rotation.y * b.rotation.y + a.rotation.z * b.rotation.z);
    return dp.LengthSq() > 1e-10 || ds.LengthSq() > 1e-10 || qDot < 0.999999;
}

void RecordTransformUndo(Context& c, uint64_t objId, const TransformPose& before, const TransformPose& after) {
    if (!objId || !TransformPoseChanged(before, after)) return;
    if (c.tfUndoStack.size() >= 64) c.tfUndoStack.erase(c.tfUndoStack.begin());
    c.tfUndoStack.push_back({objId, before, after});
    c.tfRedoStack.clear();
}

bool IsObjIdReferencedInUi(const Context& c, uint64_t objId, uint64_t excludingTabId = 0) {
    if (!objId) return false;
    if (c.clipObjId == objId) return true;
    for (const auto& e : c.tfUndoStack) if (e.objId == objId) return true;
    for (const auto& e : c.tfRedoStack) if (e.objId == objId) return true;
    for (const auto& t : c.tabs) {
        if (t.tabId == excludingTabId) continue;
        if (!t.isStatic && t.objId == objId) return true;
        for (const auto& h : t.history) {
            if (!h.isStatic && h.objId == objId) return true;
        }
    }
    return false;
}

void ApplyTransformUndoRedoPose(Context& c, uint64_t objId, const TransformPose& pose) {
    if (!objId) return;
    Command cmd{};
    cmd.kind = CommandKind::WriteTransform;
    cmd.objId = objId;
    cmd.pose = pose;
    cmd.flagA = true;
    cmd.flagB = true;
    cmd.flagC = true;
    std::vector<std::pair<uint64_t, uint64_t>> extraTabs;
    for (auto& t : c.tabs) {
        if (!t.isStatic && (t.objId == objId || (t.snap && t.snap->ownerGameObjectId == objId))) {
            t.tfBufInit = false;
            if (cmd.tabId == 0) {
                cmd.tabId = t.tabId;
                cmd.tabObjId = t.objId;
            } else {
                extraTabs.push_back({t.tabId, t.objId});
            }
        }
    }
    PushCommand(c, std::move(cmd));
    for (const auto& [tid, oid] : extraTabs) {
        Command ref{};
        ref.kind = CommandKind::RefreshTab;
        ref.tabId = tid;
        ref.objId = oid;
        PushCommand(c, std::move(ref));
    }
}

void PerformTransformUndo(Context& c) {
    if (c.tfUndoStack.empty()) return;
    const auto entry = c.tfUndoStack.back();
    c.tfUndoStack.pop_back();
    if (c.tfRedoStack.size() >= 64) c.tfRedoStack.erase(c.tfRedoStack.begin());
    c.tfRedoStack.push_back(entry);
    ApplyTransformUndoRedoPose(c, entry.objId, entry.before);
}

void PerformTransformRedo(Context& c) {
    if (c.tfRedoStack.empty()) return;
    const auto entry = c.tfRedoStack.back();
    c.tfRedoStack.pop_back();
    if (c.tfUndoStack.size() >= 64) c.tfUndoStack.erase(c.tfUndoStack.begin());
    c.tfUndoStack.push_back(entry);
    ApplyTransformUndoRedoPose(c, entry.objId, entry.after);
}

void HandleViewportInteraction(Context& c, Settings& s, const GizmoRenderSnapshot& gSnap,
                               const CabbirdInputSnapshotV1& in, bool menuOwnsMouse,
                               bool overUi, bool uiWantsKeyboard, bool uiWantsTextInput) {
    const Vec2 mouse{in.mouse_x, in.mouse_y};
    const bool leftDown = (in.mouse_buttons & 0x01u) != 0;
    const bool rightDown = (in.mouse_buttons & 0x02u) != 0;
    const bool midDown = (in.mouse_buttons & 0x04u) != 0;
    const bool leftPressed = leftDown && !c.prevLeftDown;
    const bool leftReleased = !leftDown && c.prevLeftDown;
    const bool rightPressed = rightDown && !c.prevRightDown;
    const bool midPressed = midDown && !c.prevMidDown;
    const bool shiftDown = (in.modifiers & CABBIRD_INPUT_MODIFIER_V1_SHIFT) != 0;
    const bool ctrlDown = (in.modifiers & CABBIRD_INPUT_MODIFIER_V1_CONTROL) != 0;

    const bool keyW = KeyDown(in, 'W');
    const bool keyE = KeyDown(in, 'E');
    const bool keyR = KeyDown(in, 'R');
    const bool keyG = KeyDown(in, 'G');
    const bool keyEsc = KeyDown(in, VK_ESCAPE);
    const bool keyZ = KeyDown(in, 'Z');
    const bool keyY = KeyDown(in, 'Y');
    const bool keyF8 = KeyDown(in, VK_F8);
    const bool f8Pressed = keyF8 && !c.prevKeyF8;

    // Undo / Redo hotkeys (Ctrl+Z / Ctrl+Y / Ctrl+Shift+Z) whenever overlay is active and not typing in a text box
    if (menuOwnsMouse && !uiWantsTextInput && !c.gizmoDrag.active && ctrlDown) {
        if (keyZ && !c.prevKeyZ) {
            if (shiftDown) PerformTransformRedo(c);
            else PerformTransformUndo(c);
        } else if (keyY && !c.prevKeyY) {
            PerformTransformRedo(c);
        }
    }

    // Gizmo mode hotkeys when overlay cursor active and user is not typing or holding Ctrl
    if (menuOwnsMouse && !uiWantsKeyboard && !ctrlDown && gSnap.hasTarget) {
        if (keyW && !c.prevKeyW) {
            s.showMove = 1; s.showRotate = 0; s.showScale = 0; s.showGizmo = 1;
            { std::scoped_lock lk(c.settingsMutex); c.settings = s; }
            QueueSaveSettings(c);
        } else if (keyE && !c.prevKeyE) {
            s.showMove = 0; s.showRotate = 1; s.showScale = 0; s.showGizmo = 1;
            { std::scoped_lock lk(c.settingsMutex); c.settings = s; }
            QueueSaveSettings(c);
        } else if (keyR && !c.prevKeyR) {
            s.showMove = 0; s.showRotate = 0; s.showScale = 1; s.showGizmo = 1;
            { std::scoped_lock lk(c.settingsMutex); c.settings = s; }
            QueueSaveSettings(c);
        } else if (keyG && !c.prevKeyG) {
            s.localSpace = s.localSpace ? 0 : 1;
            { std::scoped_lock lk(c.settingsMutex); c.settings = s; }
            QueueSaveSettings(c);
        }
    }

    auto savePrevKeys = [&]() {
        c.prevLeftDown = leftDown; c.prevRightDown = rightDown; c.prevMidDown = midDown;
        c.prevKeyW = keyW; c.prevKeyE = keyE; c.prevKeyR = keyR; c.prevKeyG = keyG;
        c.prevKeyEsc = keyEsc; c.prevKeyZ = keyZ; c.prevKeyY = keyY; c.prevKeyF8 = keyF8;
    };

    if (!menuOwnsMouse || (!gSnap.camera.valid && !(c.pickActive && c.pickUiMode))) {
        c.gizmoDrag.Clear();
        c.gizmoDragMoved = false;
        c.hoveredGizmo = {};
        savePrevKeys();
        return;
    }

    // Active drag update (continues smoothly even if cursor sweeps over a window)
    if (c.gizmoDrag.active) {
        const uint64_t dragObjId = c.gizmoDrag.targetObjId;
        const bool targetStillMatches = gSnap.hasTarget && dragObjId != 0 && gSnap.targetObjId == dragObjId;
        if (!targetStillMatches) {
            // H7: target disappeared or switched mid-drag; cancel cleanly without writing startPose to a different object.
            c.gizmoDrag.Clear();
            c.gizmoDragMoved = false;
        } else if (rightPressed || (keyEsc && !c.prevKeyEsc)) {
            QueueGizmoPoseWrite(c, dragObjId, c.gizmoDrag.startPose, true, true, true);
            c.gizmoDrag.Clear();
            c.gizmoDragMoved = false;
        } else if (!leftDown || leftReleased) {
            if (c.gizmoDragMoved) {
                RecordTransformUndo(c, dragObjId, c.gizmoDrag.startPose, c.gizmoDragLastPose);
            }
            c.gizmoDrag.Clear();
            c.gizmoDragMoved = false;
            // Refresh any open tab matching the dragged object so numbers sync
            for (const auto& t : c.tabs) {
                if (!t.isStatic && (t.objId == dragObjId || (t.snap && t.snap->ownerGameObjectId == dragObjId))) {
                    Command cmd{};
                    cmd.kind = CommandKind::RefreshTab;
                    cmd.tabId = t.tabId;
                    cmd.objId = t.objId;
                    PushCommand(c, std::move(cmd));
                }
            }
        } else {
            const TransformPose next = c.gizmoDrag.Update(mouse, shiftDown, ctrlDown, s.gridStep, s.angleStep);
            c.gizmoDragLastPose = next;
            c.gizmoDragMoved = true;
            const bool wp = (c.gizmoDrag.mode == GizmoMode::Move || c.gizmoDrag.mode == GizmoMode::Rotate);
            const bool wr = (c.gizmoDrag.mode == GizmoMode::Rotate);
            const bool ws = (c.gizmoDrag.mode == GizmoMode::Scale);
            QueueGizmoPoseWrite(c, dragObjId, next, wp, wr, ws);
        }
        savePrevKeys();
        return;
    }

    // Pick mode exit (Right-click outside UI or ESC) and freeze toggle (F8 or Middle-click outside UI)
    if (c.pickActive) {
        if ((rightPressed && !overUi) || (keyEsc && !c.prevKeyEsc && !uiWantsTextInput)) {
            c.pickActive = false;
            c.pickFrozen = false;
            {
                std::scoped_lock lk(c.snapMutex);
                c.hoverPickSnap.reset();
            }
            savePrevKeys();
            return;
        }
        if ((f8Pressed && !uiWantsTextInput) || (midPressed && !overUi)) {
            c.pickFrozen = !c.pickFrozen;
            if (c.pickFrozen) {
                std::scoped_lock lk(c.snapMutex);
                if (c.hoverPickSnap && !c.hoverPickSnap->hits.empty()) {
                    c.pickSnap = c.hoverPickSnap;
                }
                c.activeView = MainView::Pick;
            }
        }
    }

    c.hoveredGizmo = {};
    if (!overUi) {
        if (s.showGizmo && gSnap.hasTarget && c.currentGizmoFrame.visible) {
            c.hoveredGizmo = PickGizmoHandle(gSnap.camera, c.currentGizmoFrame, mouse);
        }
        if (leftPressed) {
            if (c.hoveredGizmo.hit && gSnap.hasTarget) {
                c.gizmoDrag.Begin(gSnap.targetObjId, c.hoveredGizmo, c.currentGizmoFrame, gSnap.pose, mouse);
                c.gizmoDragLastPose = gSnap.pose;
                c.gizmoDragMoved = false;
            } else if (c.pickActive) {
                c.pickFrozen = false;
                Command cmd{};
                cmd.kind = CommandKind::PickAtScreen;
                cmd.flagA = c.pickUiMode;
                cmd.screenX = mouse.x;
                cmd.screenY = mouse.y;
                cmd.vpW = c.lastViewportW;
                cmd.vpH = c.lastViewportH;
                cmd.tabId = kPickSlotTabId;
                PushCommand(c, std::move(cmd));
            }
        } else if (c.pickActive && !c.pickFrozen && !(c.hoveredGizmo.hit && gSnap.hasTarget)) {
            const auto now = std::chrono::steady_clock::now();
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - c.lastHoverPickTime);
            const float dx = mouse.x - c.lastHoverMouse.x;
            const float dy = mouse.y - c.lastHoverMouse.y;
            const bool moved = (dx * dx + dy * dy) >= 16.f;
            const bool stuck = c.hoverPickInFlight.load() && elapsed >= std::chrono::milliseconds(1500);
            if ((!c.hoverPickInFlight.load() && ((moved && elapsed >= std::chrono::milliseconds(100)) ||
                                                 elapsed >= std::chrono::milliseconds(250))) || stuck) {
                c.hoverPickInFlight.store(true);
                c.lastHoverPickTime = now;
                c.lastHoverMouse = mouse;
                Command cmd{};
                cmd.kind = CommandKind::HoverPickAtScreen;
                cmd.flagA = c.pickUiMode;
                cmd.screenX = mouse.x;
                cmd.screenY = mouse.y;
                cmd.vpW = c.lastViewportW;
                cmd.vpH = c.lastViewportH;
                PushCommand(c, std::move(cmd));
            }
        }
    }

    savePrevKeys();
}

void DrawGizmoAndBoundsOverlay(Context& c, const CabbirdUiServiceV1* ui, const Settings& s,
                               const GizmoRenderSnapshot& gSnap, const PickSnapshot* pickSnap,
                               const PickSnapshot* hoverSnap) {
    if (!HAS_UI(ui, draw_screen_primitives)) return;
    const bool hasUiOverlay = (pickSnap && pickSnap->isUiMode && !pickSnap->hits.empty()) ||
                              (c.pickActive && c.pickUiMode);
    if (!gSnap.camera.valid && !hasUiOverlay) return;
    c.drawPrims.clear();

    auto pushLine = [&](Vec2 a, Vec2 b, uint32_t col, float thick) {
        CabbirdUiScreenPrimitiveV1 p{sizeof(p)};
        p.kind = CABBIRD_UI_SCREEN_PRIMITIVE_V1_LINE;
        p.color_rgba = col;
        p.x = a.x; p.y = a.y;
        p.width = b.x; p.height = b.y;
        p.thickness = thick;
        c.drawPrims.push_back(p);
    };
    auto pushRect = [&](float x, float y, float w, float h, uint32_t col, bool filled, float thick = 1.5f) {
        CabbirdUiScreenPrimitiveV1 p{sizeof(p)};
        p.kind = filled ? CABBIRD_UI_SCREEN_PRIMITIVE_V1_FILLED_RECT : CABBIRD_UI_SCREEN_PRIMITIVE_V1_OUTLINE_RECT;
        p.color_rgba = col;
        p.x = x; p.y = y;
        p.width = w; p.height = h;
        p.thickness = thick;
        c.drawPrims.push_back(p);
    };
    auto pushCircle = [&](Vec2 center, float r, uint32_t col, bool filled, float thick = 1.5f) {
        CabbirdUiScreenPrimitiveV1 p{sizeof(p)};
        p.kind = filled ? CABBIRD_UI_SCREEN_PRIMITIVE_V1_FILLED_CIRCLE : CABBIRD_UI_SCREEN_PRIMITIVE_V1_OUTLINE_CIRCLE;
        p.color_rgba = col;
        p.x = center.x; p.y = center.y;
        p.width = r;
        p.thickness = thick;
        c.drawPrims.push_back(p);
    };

    const uint32_t colShadow = CABBIRD_RGBA_V1(0, 0, 0, 155);
    const uint32_t colBox = CABBIRD_RGBA_V1(82, 232, 255, 215);
    const uint32_t colHi = CABBIRD_RGBA_V1(255, 245, 120, 255);
    const uint32_t axisFront[3]{
        CABBIRD_RGBA_V1(245, 78, 78, 245),
        CABBIRD_RGBA_V1(82, 235, 112, 245),
        CABBIRD_RGBA_V1(88, 165, 255, 245)
    };
    const uint32_t axisBack[3]{
        CABBIRD_RGBA_V1(245, 78, 78, 65),
        CABBIRD_RGBA_V1(82, 235, 112, 65),
        CABBIRD_RGBA_V1(88, 165, 255, 65)
    };

    // Draw UI pick rectangle if last pick was UI mode
    if (pickSnap && pickSnap->isUiMode && pickSnap->selectedIndex >= 0 &&
        static_cast<size_t>(pickSnap->selectedIndex) < pickSnap->hits.size()) {
        const auto& uiHit = pickSnap->hits[static_cast<size_t>(pickSnap->selectedIndex)];
        const uint32_t uiCol = CABBIRD_RGBA_V1(255, 220, 70, 240);
        for (int i = 0; i < 4; ++i) {
            pushLine(uiHit.uiCorners[static_cast<size_t>(i)],
                     uiHit.uiCorners[static_cast<size_t>((i + 1) % 4)], colShadow, 4.0f);
            pushLine(uiHit.uiCorners[static_cast<size_t>(i)],
                     uiHit.uiCorners[static_cast<size_t>((i + 1) % 4)], uiCol, 2.2f);
        }
    }

    // Live hover pick preview outline (vivid green 3D wireframe box or UI rect to distinguish from cyan selected box)
    if (c.pickActive && hoverSnap && !hoverSnap->hits.empty()) {
        const auto& top = hoverSnap->hits[0];
        const uint32_t hovGreen = CABBIRD_RGBA_V1(76, 248, 128, 245);
        if (hoverSnap->isUiMode) {
            for (int i = 0; i < 4; ++i) {
                pushLine(top.uiCorners[static_cast<size_t>(i)],
                         top.uiCorners[static_cast<size_t>((i + 1) % 4)], colShadow, 4.4f);
                pushLine(top.uiCorners[static_cast<size_t>(i)],
                         top.uiCorners[static_cast<size_t>((i + 1) % 4)], hovGreen, 2.4f);
            }
        } else if (top.hasBounds && gSnap.camera.valid) {
            Vec2 pts[8]{};
            bool vis[8]{};
            for (size_t i = 0; i < 8; ++i) {
                vis[i] = gSnap.camera.WorldToScreen(top.boundsCorners[i], pts[i]);
            }
            for (const auto& edge : kBoxEdges) {
                if (!vis[edge[0]] || !vis[edge[1]]) continue;
                pushLine(pts[edge[0]], pts[edge[1]], colShadow, 4.0f);
                pushLine(pts[edge[0]], pts[edge[1]], hovGreen, 2.2f);
            }
        }
    }

    if (gSnap.camera.valid && gSnap.hasTarget) {
        const auto& g = c.currentGizmoFrame;

        // 1. Wireframe 3D bounding box
        if (s.showBounds && g.hasBoundsBox) {
            for (const auto& edge : kBoxEdges) {
                if (!g.boundsBox.vis[edge[0]] || !g.boundsBox.vis[edge[1]]) continue;
                pushLine(g.boundsBox.pts[edge[0]], g.boundsBox.pts[edge[1]], colShadow, 3.0f);
                pushLine(g.boundsBox.pts[edge[0]], g.boundsBox.pts[edge[1]], colBox, 1.5f);
            }
            if (s.showGizmo && s.showScale) {
                const bool uniAct = (c.gizmoDrag.active && c.gizmoDrag.mode == GizmoMode::Scale && c.gizmoDrag.axis == kGizmoAxisUniform) ||
                                    (!c.gizmoDrag.active && c.hoveredGizmo.hit && c.hoveredGizmo.mode == GizmoMode::Scale && c.hoveredGizmo.axis == kGizmoAxisUniform);
                const float cr = uniAct ? 6.0f : 5.0f;
                for (size_t i = 0; i < 8; ++i) {
                    if (!g.boundsBox.vis[i]) continue;
                    pushRect(g.boundsBox.pts[i].x - cr - 1.5f, g.boundsBox.pts[i].y - cr - 1.5f,
                             (cr + 1.5f) * 2.f, (cr + 1.5f) * 2.f, colShadow, true);
                    pushRect(g.boundsBox.pts[i].x - cr, g.boundsBox.pts[i].y - cr,
                             cr * 2.f, cr * 2.f, uniAct ? colHi : colBox, true);
                }
            }
        }

        // 2. 3D Gizmo handles
        if (s.showGizmo && g.visible) {
            // Rotate rings
            if (g.showRotate) {
                for (int axis = 0; axis < 3; ++axis) {
                    const bool active = (c.gizmoDrag.active && c.gizmoDrag.mode == GizmoMode::Rotate && c.gizmoDrag.axis == axis) ||
                                        (!c.gizmoDrag.active && c.hoveredGizmo.hit && c.hoveredGizmo.mode == GizmoMode::Rotate && c.hoveredGizmo.axis == axis);
                    for (const auto& seg : g.rotateRings[static_cast<size_t>(axis)]) {
                        const uint32_t col = (active && seg.frontFacing) ? colHi : (seg.frontFacing ? axisFront[axis] : axisBack[axis]);
                        const float thick = (active && seg.frontFacing) ? 4.4f : (seg.frontFacing ? 3.0f : 1.2f);
                        if (seg.frontFacing) pushLine(seg.a, seg.b, colShadow, thick + 2.2f);
                        pushLine(seg.a, seg.b, col, thick);
                    }
                }
            }

            // Scale shafts (drawn before Move arrows so Move arrowheads stay crisp when both are visible)
            if (g.showScale) {
                for (int axis = 0; axis < 3; ++axis) {
                    const auto& arr = g.scaleArrows[static_cast<size_t>(axis)];
                    if (!arr.visible) continue;
                    const float len = std::hypot(arr.tip.x - arr.base.x, arr.tip.y - arr.base.y);
                    if (len < 10.f) continue;
                    const bool active = (c.gizmoDrag.active && c.gizmoDrag.mode == GizmoMode::Scale && c.gizmoDrag.axis == axis) ||
                                        (!c.gizmoDrag.active && c.hoveredGizmo.hit && c.hoveredGizmo.mode == GizmoMode::Scale && c.hoveredGizmo.axis == axis);
                    const uint32_t col = active ? colHi : axisFront[axis];
                    const float thick = active ? 4.6f : 3.2f;
                    pushLine(arr.base, arr.tip, colShadow, thick + 2.4f);
                    pushLine(arr.base, arr.tip, col, thick);
                }
            }

            // Move arrows
            if (g.showMove) {
                for (int axis = 0; axis < 3; ++axis) {
                    const auto& arr = g.moveArrows[static_cast<size_t>(axis)];
                    if (!arr.visible) continue;
                    const float ax = arr.tip.x - arr.base.x;
                    const float ay = arr.tip.y - arr.base.y;
                    const float len = std::hypot(ax, ay);
                    if (len < 10.f) continue;
                    const float ux = ax / len, uy = ay / len;
                    const bool active = (c.gizmoDrag.active && c.gizmoDrag.mode == GizmoMode::Move && c.gizmoDrag.axis == axis) ||
                                        (!c.gizmoDrag.active && c.hoveredGizmo.hit && c.hoveredGizmo.mode == GizmoMode::Move && c.hoveredGizmo.axis == axis);
                    const uint32_t col = active ? colHi : axisFront[axis];
                    const float thick = active ? 4.8f : 3.6f;
                    pushLine(arr.base, arr.tip, colShadow, thick + 2.6f);
                    pushLine(arr.base, arr.tip, col, thick);
                    const float hLen = active ? 18.f : 15.f;
                    const float hW = active ? 9.f : 7.5f;
                    const Vec2 lw{arr.tip.x - ux * hLen - uy * hW, arr.tip.y - uy * hLen + ux * hW};
                    const Vec2 rw{arr.tip.x - ux * hLen + uy * hW, arr.tip.y - uy * hLen - ux * hW};
                    pushLine(arr.tip, lw, colShadow, thick + 2.0f);
                    pushLine(arr.tip, rw, colShadow, thick + 2.0f);
                    pushLine(lw, rw, colShadow, thick + 1.5f);
                    pushLine(arr.tip, lw, col, thick);
                    pushLine(arr.tip, rw, col, thick);
                    pushLine(lw, rw, col, thick * 0.85f);
                }
            }

            // Scale tip cubes & prominent center uniform-scale cube (always drawn on top)
            if (g.showScale) {
                const uint32_t colOutlineLight = CABBIRD_RGBA_V1(255, 255, 255, 235);
                for (int axis = 0; axis < 3; ++axis) {
                    const auto& arr = g.scaleArrows[static_cast<size_t>(axis)];
                    if (!arr.visible) continue;
                    const float len = std::hypot(arr.tip.x - arr.base.x, arr.tip.y - arr.base.y);
                    if (len < 10.f) continue;
                    const bool active = (c.gizmoDrag.active && c.gizmoDrag.mode == GizmoMode::Scale && c.gizmoDrag.axis == axis) ||
                                        (!c.gizmoDrag.active && c.hoveredGizmo.hit && c.hoveredGizmo.mode == GizmoMode::Scale && c.hoveredGizmo.axis == axis);
                    const uint32_t col = active ? colHi : axisFront[axis];
                    const float boxR = active ? 9.5f : 7.5f;
                    pushRect(arr.tip.x - boxR - 2.f, arr.tip.y - boxR - 2.f, (boxR + 2.f) * 2.f, (boxR + 2.f) * 2.f, colShadow, true);
                    pushRect(arr.tip.x - boxR, arr.tip.y - boxR, boxR * 2.f, boxR * 2.f, col, true);
                    pushRect(arr.tip.x - boxR, arr.tip.y - boxR, boxR * 2.f, boxR * 2.f, colOutlineLight, false, 1.5f);
                }
                const bool uniAct = (c.gizmoDrag.active && c.gizmoDrag.mode == GizmoMode::Scale && c.gizmoDrag.axis == kGizmoAxisUniform) ||
                                    (!c.gizmoDrag.active && c.hoveredGizmo.hit && c.hoveredGizmo.mode == GizmoMode::Scale && c.hoveredGizmo.axis == kGizmoAxisUniform);
                const float cenR = uniAct ? 9.5f : 7.5f;
                pushRect(g.originScreen.x - cenR - 2.f, g.originScreen.y - cenR - 2.f, (cenR + 2.f) * 2.f, (cenR + 2.f) * 2.f, colShadow, true);
                pushRect(g.originScreen.x - cenR, g.originScreen.y - cenR, cenR * 2.f, cenR * 2.f,
                         uniAct ? colHi : CABBIRD_RGBA_V1(235, 245, 255, 250), true);
                pushRect(g.originScreen.x - cenR, g.originScreen.y - cenR, cenR * 2.f, cenR * 2.f, colBox, false, 1.8f);
            } else {
                pushCircle(g.originScreen, 5.5f, colShadow, true);
                pushCircle(g.originScreen, 4.0f, CABBIRD_RGBA_V1(250, 250, 255, 245), true);
            }
        }
    }

    if (!c.drawPrims.empty()) {
        static_cast<void>(ui->draw_screen_primitives(ui->user, c.drawPrims.data(), c.drawPrims.size()));
    }

    // Axis letter badges (X / Y / Z) at outer handle tips so axes and scale handles are unmistakable
    if (gSnap.hasTarget && s.showGizmo && c.currentGizmoFrame.visible &&
        (c.currentGizmoFrame.showMove || c.currentGizmoFrame.showScale) &&
        HAS_UI(ui, overlay_rect_filled) && HAS_UI(ui, overlay_text) && HAS_UI(ui, overlay_measure_text)) {
        const auto& g = c.currentGizmoFrame;
        static constexpr const char* kAxisLbl[3]{"X", "Y", "Z"};
        for (int axis = 0; axis < 3; ++axis) {
            const auto& arr = g.showScale ? g.scaleArrows[static_cast<size_t>(axis)]
                                          : g.moveArrows[static_cast<size_t>(axis)];
            if (!arr.visible) continue;
            const float ax = arr.tip.x - arr.base.x;
            const float ay = arr.tip.y - arr.base.y;
            const float len = std::hypot(ax, ay);
            if (len < 16.f) continue;
            const float offset = g.showScale ? 16.f : 12.f;
            const float lx = arr.tip.x + (ax / len) * offset;
            const float ly = arr.tip.y + (ay / len) * offset;
            const bool active = (c.gizmoDrag.active && c.gizmoDrag.axis == axis) ||
                                (!c.gizmoDrag.active && c.hoveredGizmo.hit && c.hoveredGizmo.axis == axis);
            float tw = 0.f, th = 0.f;
            ui->overlay_measure_text(ui->user, StringView(kAxisLbl[axis]), 0.f, &tw, &th);
            ui->overlay_rect_filled(ui->user, lx - tw * 0.5f - 4.f, ly - th * 0.5f - 2.f,
                                    tw + 8.f, th + 4.f, CABBIRD_RGBA_V1(12, 16, 24, 210), 3.f);
            ui->overlay_text(ui->user, lx - tw * 0.5f, ly - th * 0.5f, StringView(kAxisLbl[axis]),
                             active ? colHi : axisFront[axis], 0.f);
        }
    }

    // Live pick hover HUD banner at top center when pick mode is active
    if (c.pickActive && HAS_UI(ui, overlay_rect_filled) && HAS_UI(ui, overlay_text) && HAS_UI(ui, overlay_measure_text)) {
        const auto& tr = c.text;
        std::string line1;
        if (c.pickFrozen) {
            line1 = tr.Text("pick.hud_frozen", "[Frozen] Pick list locked");
        } else if (hoverSnap && !hoverSnap->hits.empty()) {
            const auto& top = hoverSnap->hits[0];
            line1 = top.name;
            if (!top.detail.empty()) line1 += " [" + top.detail + "]";
            if (!hoverSnap->isUiMode) line1 += "  " + FormatDouble(top.distance, 1) + " m";
            if (hoverSnap->hits.size() > 1) {
                line1 += " (+" + std::to_string(hoverSnap->hits.size() - 1) + ")";
            }
        } else {
            line1 = tr.Text("pick.empty", "No hit candidates");
        }
        const std::string line2 = c.pickUiMode
            ? tr.Text("pick.hud_hint_ui", "Left-click Inspect | Click again Cycle | F8/Middle Freeze | Right-click/ESC Exit")
            : tr.Text("pick.hud_hint_3d", "Left-click Inspect | Click again Cycle | F8/Middle Freeze | Right-click/ESC Exit");
        float w1 = 0.f, h1 = 0.f, w2 = 0.f, h2 = 0.f;
        ui->overlay_measure_text(ui->user, StringView(line1), 0.f, &w1, &h1);
        ui->overlay_measure_text(ui->user, StringView(line2), 0.f, &w2, &h2);
        const float boxW = std::max(w1, w2) + 24.f;
        const float boxH = h1 + h2 + 18.f;
        const float bx = std::max(12.f, (c.lastViewportW - boxW) * 0.5f);
        const float by = 16.f;
        ui->overlay_rect_filled(ui->user, bx, by, boxW, boxH, CABBIRD_RGBA_V1(14, 18, 28, 220), 6.f);
        ui->overlay_text(ui->user, bx + 12.f, by + 6.f, StringView(line1),
                         c.pickFrozen ? CABBIRD_RGBA_V1(255, 215, 95, 255) : CABBIRD_RGBA_V1(105, 255, 148, 255), 0.f);
        ui->overlay_text(ui->user, bx + 12.f, by + 10.f + h1, StringView(line2),
                         CABBIRD_RGBA_V1(210, 220, 235, 225), 0.f);
    }

    // Live drag delta HUD near gizmo origin
    if (c.gizmoDrag.active && c.currentGizmoFrame.visible &&
        HAS_UI(ui, overlay_rect_filled) && HAS_UI(ui, overlay_text) && HAS_UI(ui, overlay_measure_text)) {
        std::string hud;
        if (c.gizmoDrag.mode == GizmoMode::Move) {
            hud = (c.gizmoDrag.lastDelta >= 0.0 ? "+" : "") + FormatDouble(c.gizmoDrag.lastDelta, 2) + " m";
        } else if (c.gizmoDrag.mode == GizmoMode::Rotate) {
            hud = (c.gizmoDrag.lastDelta >= 0.0 ? "+" : "") + FormatDouble(c.gizmoDrag.lastDelta, 1) + " deg";
        } else {
            hud = "x" + FormatDouble(c.gizmoDrag.lastDelta, 2);
        }
        float tw = 0.f, th = 0.f;
        ui->overlay_measure_text(ui->user, StringView(hud), 0.f, &tw, &th);
        const float px = c.currentGizmoFrame.originScreen.x + 14.f;
        const float py = c.currentGizmoFrame.originScreen.y - th - 14.f;
        ui->overlay_rect_filled(ui->user, px - 6.f, py - 4.f, tw + 12.f, th + 8.f, CABBIRD_RGBA_V1(16, 20, 28, 220), 4.f);
        ui->overlay_text(ui->user, px, py, StringView(hud), CABBIRD_RGBA_V1(255, 245, 130, 255), 0.f);
    }
}

// ---------- Inspector Tab Management Helpers ----------

void UnpinUnusedObjects(Context& c, const std::vector<uint64_t>& candidates) {
    if (candidates.empty()) return;
    Command unpinCmd{};
    unpinCmd.kind = CommandKind::CloseTab;
    unpinCmd.tabId = 0; // Unpin only; do not erase any tab snapshot
    std::unordered_set<uint64_t> seen;
    for (uint64_t oid : candidates) {
        if (oid && seen.insert(oid).second && !IsObjIdReferencedInUi(c, oid)) {
            unpinCmd.unpinIds.push_back(oid);
        }
    }
    if (!unpinCmd.unpinIds.empty()) PushCommand(c, std::move(unpinCmd));
}

std::vector<uint64_t> ResetPickTabForObject(OpenTabUiState& tab, uint64_t newObjId,
                                            std::shared_ptr<InspectorTabSnapshot> newSnap = nullptr) {
    std::vector<uint64_t> oldCand;
    if (!tab.isStatic && tab.objId && tab.objId != newObjId) oldCand.push_back(tab.objId);
    for (const auto& h : tab.history) {
        if (!h.isStatic && h.objId && h.objId != newObjId) oldCand.push_back(h.objId);
    }

    tab.tabId = kPickSlotTabId;
    tab.objId = newObjId;
    tab.staticClassPtr = 0;
    tab.isStatic = false;
    tab.isPickTab = true;
    tab.subTab = 0;
    tab.tfBufInit = false;
    tab.editDrafts.clear();
    tab.editingRefMemberId.clear();
    tab.editingEnumMemberId.clear();
    tab.arrayPage = 0;
    tab.arrayEditDrafts.clear();
    tab.editingRefArrayIdx = -1;
    tab.selectedMethodId.clear();
    tab.selectedMethodPtr = 0;
    tab.lastInvokedLabel.clear();
    tab.watchObjId = 0;
    tab.watchClassPtr = 0;
    tab.watchLastSnap.reset();
    tab.watchValues.clear();
    tab.changedMembers.clear();
    tab.snap = std::move(newSnap);
    const std::string initLbl = (tab.snap && !tab.snap->title.empty()) ? tab.snap->title : ("#" + std::to_string(newObjId));
    tab.history.clear();
    tab.history.push_back({newObjId, 0, false, initLbl});
    tab.historyIndex = 0;
    return oldCand;
}

OpenTabUiState* OpenOrFocusPickTab(Context& c, uint64_t objId, bool setGizmo = false) {
    if (!objId) return nullptr;
    OpenTabUiState* pickTab = nullptr;
    for (auto& t : c.tabs) {
        if (t.isPickTab || t.tabId == kPickSlotTabId) {
            pickTab = &t;
            break;
        }
    }
    if (!pickTab) {
        OpenTabUiState tab{};
        tab.tabId = kPickSlotTabId;
        tab.objId = objId;
        tab.isPickTab = true;
        tab.history.push_back({objId, 0, false, "#" + std::to_string(objId)});
        tab.historyIndex = 0;
        c.tabs.push_front(std::move(tab));
        pickTab = &c.tabs.front();
    } else if (pickTab->isStatic || pickTab->objId != objId) {
        const auto oldCand = ResetPickTabForObject(*pickTab, objId);
        UnpinUnusedObjects(c, oldCand);
    }
    c.activeView = MainView::Inspector;
    c.activeTabId = pickTab->tabId;
    Command cmd{};
    cmd.kind = CommandKind::OpenObjectTab;
    cmd.tabId = pickTab->tabId;
    cmd.objId = objId;
    cmd.flagA = setGizmo;
    PushCommand(c, std::move(cmd));
    return pickTab;
}

OpenTabUiState* OpenOrFocusObjectTab(Context& c, uint64_t objId, bool setGizmo = false) {
    if (!objId) return nullptr;
    for (auto& t : c.tabs) {
        if (!t.isStatic && t.objId == objId) {
            c.activeView = MainView::Inspector;
            c.activeTabId = t.tabId;
            Command cmd{};
            cmd.kind = CommandKind::RefreshTab;
            cmd.tabId = t.tabId;
            cmd.objId = objId;
            cmd.flagA = setGizmo;
            PushCommand(c, std::move(cmd));
            return &t;
        }
    }
    OpenTabUiState tab{};
    tab.tabId = c.nextTabId++;
    tab.objId = objId;
    tab.history.push_back({objId, 0, false, "#" + std::to_string(objId)});
    tab.historyIndex = 0;
    c.tabs.push_back(std::move(tab));
    c.activeView = MainView::Inspector;
    c.activeTabId = c.tabs.back().tabId;
    Command cmd{};
    cmd.kind = CommandKind::OpenObjectTab;
    cmd.tabId = c.tabs.back().tabId;
    cmd.objId = objId;
    cmd.flagA = setGizmo;
    PushCommand(c, std::move(cmd));
    return &c.tabs.back();
}

OpenTabUiState* OpenNewSeparateTab(Context& c, uint64_t objId, uintptr_t classPtr, bool isStatic, std::string title = {}) {
    if (!objId && !classPtr) return nullptr;
    OpenTabUiState tab{};
    tab.tabId = c.nextTabId++;
    tab.objId = isStatic ? 0 : objId;
    tab.staticClassPtr = isStatic ? classPtr : 0;
    tab.isStatic = isStatic;
    tab.history.push_back({tab.objId, tab.staticClassPtr, isStatic, title.empty() ? ("#" + std::to_string(tab.objId)) : std::move(title)});
    tab.historyIndex = 0;
    c.tabs.push_back(std::move(tab));
    c.activeView = MainView::Inspector;
    c.activeTabId = c.tabs.back().tabId;
    Command cmd{};
    cmd.kind = isStatic ? CommandKind::OpenStaticTab : CommandKind::OpenObjectTab;
    cmd.tabId = c.tabs.back().tabId;
    cmd.objId = tab.objId;
    cmd.classPtr = tab.staticClassPtr;
    PushCommand(c, std::move(cmd));
    return &c.tabs.back();
}

bool SnapshotMatchesTab(const OpenTabUiState& tab, const InspectorTabSnapshot& snap) noexcept {
    if (snap.isStaticClass != tab.isStatic) return false;
    if (tab.isStatic) {
        return tab.staticClassPtr != 0 &&
               (snap.staticClassPtr == tab.staticClassPtr || snap.classPtr == tab.staticClassPtr);
    }
    return tab.objId != 0 && snap.objId == tab.objId;
}

void NavigateTabToIndex(Context& c, OpenTabUiState& tab, size_t idx, bool setGizmo = false) {
    if (idx >= tab.history.size()) return;
    tab.historyIndex = idx;
    const auto& dst = tab.history[idx];
    const bool targetChanged = (tab.objId != dst.objId || tab.staticClassPtr != dst.staticClassPtr || tab.isStatic != dst.isStatic);
    tab.objId = dst.objId;
    tab.staticClassPtr = dst.staticClassPtr;
    tab.isStatic = dst.isStatic;
    if (targetChanged) {
        // M6: clear stale snapshot immediately so the old object cannot be displayed or edited while loading
        tab.snap.reset();
    }
    tab.subTab = 0;
    tab.tfBufInit = false;
    tab.editDrafts.clear();
    tab.editingRefMemberId.clear();
    tab.editingEnumMemberId.clear();
    tab.arrayPage = 0;
    tab.arrayEditDrafts.clear();
    tab.editingRefArrayIdx = -1;
    tab.selectedMethodId.clear();
    tab.selectedMethodPtr = 0;
    tab.watchObjId = 0;
    tab.watchClassPtr = 0;
    tab.watchLastSnap.reset();
    tab.watchValues.clear();
    tab.changedMembers.clear();
    Command cmd{};
    cmd.kind = dst.isStatic ? CommandKind::OpenStaticTab : CommandKind::RefreshTab;
    cmd.tabId = tab.tabId;
    cmd.objId = dst.objId;
    cmd.classPtr = dst.staticClassPtr;
    cmd.flagA = setGizmo;
    PushCommand(c, std::move(cmd));
}

void NavigateTabInPlace(Context& c, OpenTabUiState& tab, uint64_t newObjId, uintptr_t newClassPtr,
                        bool setGizmo = false, std::string hintLabel = {}) {
    const bool newStatic = (newClassPtr != 0 && newObjId == 0);
    if (!newObjId && !newClassPtr) return;
    if (tab.history.empty()) {
        const std::string curLbl = (tab.snap && !tab.snap->title.empty()) ? tab.snap->title : ("#" + std::to_string(tab.objId));
        tab.history.push_back({tab.objId, tab.staticClassPtr, tab.isStatic, curLbl});
        tab.historyIndex = 0;
    } else if (tab.historyIndex < tab.history.size() && tab.snap && !tab.snap->title.empty()) {
        tab.history[tab.historyIndex].label = tab.snap->title;
    }
    if (tab.objId == newObjId && tab.staticClassPtr == newClassPtr && tab.isStatic == newStatic) {
        NavigateTabToIndex(c, tab, tab.historyIndex, setGizmo);
        return;
    }
    std::vector<uint64_t> evictedIds;
    if (tab.historyIndex + 1 < tab.history.size()) {
        for (size_t i = tab.historyIndex + 1; i < tab.history.size(); ++i) {
            if (!tab.history[i].isStatic && tab.history[i].objId && tab.history[i].objId != newObjId) {
                evictedIds.push_back(tab.history[i].objId);
            }
        }
        tab.history.resize(tab.historyIndex + 1);
    }
    if (tab.history.size() >= 64) {
        if (!tab.history.front().isStatic && tab.history.front().objId && tab.history.front().objId != newObjId) {
            evictedIds.push_back(tab.history.front().objId);
        }
        tab.history.erase(tab.history.begin());
        if (tab.historyIndex > 0) --tab.historyIndex;
    }
    if (hintLabel.empty()) hintLabel = newStatic ? c.text.Text("nav.static_tag", "[Static]") : ("#" + std::to_string(newObjId));
    tab.history.push_back({newObjId, newClassPtr, newStatic, std::move(hintLabel)});
    NavigateTabToIndex(c, tab, tab.history.size() - 1, setGizmo);
    if (!evictedIds.empty()) {
        UnpinUnusedObjects(c, evictedIds);
    }
}

OpenTabUiState* OpenOrFocusStaticTab(Context& c, uintptr_t classPtr) {
    if (!classPtr) return nullptr;
    for (auto& t : c.tabs) {
        if (t.isStatic && t.staticClassPtr == classPtr) {
            c.activeView = MainView::Inspector;
            c.activeTabId = t.tabId;
            Command cmd{};
            cmd.kind = CommandKind::OpenStaticTab;
            cmd.tabId = t.tabId;
            cmd.classPtr = classPtr;
            PushCommand(c, std::move(cmd));
            return &t;
        }
    }
    OpenTabUiState tab{};
    tab.tabId = c.nextTabId++;
    tab.staticClassPtr = classPtr;
    tab.isStatic = true;
    tab.history.push_back({0, classPtr, true, c.text.Text("nav.static_tag", "[Static]")});
    tab.historyIndex = 0;
    c.tabs.push_back(std::move(tab));
    c.activeView = MainView::Inspector;
    c.activeTabId = c.tabs.back().tabId;
    Command cmd{};
    cmd.kind = CommandKind::OpenStaticTab;
    cmd.tabId = c.tabs.back().tabId;
    cmd.classPtr = classPtr;
    PushCommand(c, std::move(cmd));
    return &c.tabs.back();
}

// ---------- UI Drawing Sections ----------

bool SelBtn(const CabbirdUiServiceV1* ui, std::string_view label, bool selected, float w = 0.f, float h = 0.f) {
    if (HAS_UI(ui, button_selected)) {
        return ui->button_selected(ui->user, StringView(label), w, h, selected ? 1 : 0, 1) != 0;
    }
    return ui->button(ui->user, StringView(label), w, h) != 0;
}

bool Btn(const CabbirdUiServiceV1* ui, std::string_view label, float w = 0.f, float h = 0.f) {
    return ui->button(ui->user, StringView(label), w, h) != 0;
}

void TextLine(const CabbirdUiServiceV1* ui, std::string_view s) {
    ui->text(ui->user, StringView(s));
}

void TextOut(const CabbirdUiServiceV1* ui, std::string_view s) {
    if (HAS_UI(ui, text_wrapped)) ui->text_wrapped(ui->user, StringView(s));
    else ui->text(ui->user, StringView(s));
}

std::string LocalizeErrorDetail(const Localizer& tr, InspectorErrorCode code, std::string_view raw) {
    switch (code) {
        case InspectorErrorCode::ObjectDead:
            return tr.Text("err.object_dead", "Object is no longer alive");
        case InspectorErrorCode::BackupCaptureFailed:
            return tr.Text("err.backup_capture_failed", "Cannot read original value; write aborted to preserve restore safety");
        case InspectorErrorCode::BackupVerificationFailed:
            return tr.Text("err.backup_verification_failed", "Cannot verify current collection value; kept backup to avoid overwriting game state");
        case InspectorErrorCode::NoMemberBackup:
            return tr.Text("err.no_member_backup", "No original backup stored for this member");
        case InspectorErrorCode::DictIndexUnsupported:
            return tr.Text("err.dict_index_unsupported", "Index write is not supported for IDictionary; write by key instead");
        case InspectorErrorCode::DictKeyNotFound:
            return tr.Text("err.dict_key_not_found", "Dictionary key not found");
        case InspectorErrorCode::DictKeyAmbiguous:
            return tr.Text("err.dict_key_ambiguous", "Ambiguous dictionary key; refresh or specify exact key object ID");
        case InspectorErrorCode::ArrayRestoreConflict:
            return tr.Text("err.array_restore_conflict", "Array element changed since edit; skipped restore to avoid overwriting");
        case InspectorErrorCode::ListRestoreConflict:
            return tr.Text("err.list_restore_conflict", "List element changed since edit; skipped restore to avoid overwriting");
        case InspectorErrorCode::DictRestoreConflict:
            return tr.Text("err.dict_restore_conflict", "Dictionary entry changed or was deleted; skipped restore");
        case InspectorErrorCode::StructWritebackFailed:
            return tr.Text("err.struct_writeback_failed", "Struct parent write-back failed");
        case InspectorErrorCode::HookUnavailable:
        case InspectorErrorCode::HookRefreshFailed:
            return tr.Text("hook.unavailable", "Method call monitor service is unavailable in this session");
        case InspectorErrorCode::NoActiveCamera:
            return tr.Text("err.no_active_camera", "No active camera");
        case InspectorErrorCode::UguiUnavailable:
            return tr.Text("err.ugui_unavailable", "UGUI metadata unavailable");
        case InspectorErrorCode::UguiEnumFailed:
            return tr.Text("err.ugui_enum_failed", "Failed to enumerate UGUI Graphic objects");
        case InspectorErrorCode::NoPickHits:
            return tr.Text("pick.empty", "No hit candidates");
        case InspectorErrorCode::RestoreBudgetExceeded:
            return tr.Text("err.restore_budget_exceeded", "Frame budget reached during restore; click Restore All again to continue");
        case InspectorErrorCode::TypeNotFound:
            return tr.Text("err.type_not_found", "Type not found");
        case InspectorErrorCode::TypeNotUnityObject:
            return tr.Text("err.type_not_unity_object", "Type does not inherit from UnityEngine.Object");
        case InspectorErrorCode::FindObjectsUnavailable:
            return tr.Text("err.find_objects_unavailable", "Resources.FindObjectsOfTypeAll is unavailable");
        case InspectorErrorCode::FindObjectsFailed:
            return tr.Text("err.find_objects_failed", "Resources.FindObjectsOfTypeAll failed");
        case InspectorErrorCode::InvalidValueFormat:
            return tr.Text("err.invalid_value_format", "Invalid value format");
        case InspectorErrorCode::CollectionInvalidated:
            return tr.Text("err.collection_invalidated", "Collection changed while paging; reload from page 1");
        case InspectorErrorCode::WriteFailed:
            return tr.Text("err.write_failed", "Write operation failed");
        case InspectorErrorCode::PropertyGetterFailed:
            return tr.Text("err.property_getter_failed", "Property getter failed");
        case InspectorErrorCode::InvokeFailed:
            return tr.Text("err.invoke_failed", "Method invocation failed");
        case InspectorErrorCode::PickTruncated:
            return tr.Text("pick.truncated", "Partial results (budget or limit reached); click again to continue");
        case InspectorErrorCode::PickHardLimit:
            return tr.Text("pick.hard_limit", "UI scan reached maximum canvas limit");
        case InspectorErrorCode::UguiSlowFallback:
            return tr.Text("err.ugui_slow_fallback", "UI fallback scan exceeded frame budget without progress");
        case InspectorErrorCode::CollectionReadFailed:
            return tr.Text("err.collection_read_failed", "Failed to read collection entries");
        case InspectorErrorCode::CollectionTargetChanged:
            return tr.Text("err.collection_target_changed", "Target collection element changed since snapshot; refresh before editing");
        case InspectorErrorCode::CollectionUnverifiedSnapshot:
            return tr.Text("col.historical_readonly", "List verification spanned multiple frames; showing read-only snapshot");
        case InspectorErrorCode::DdolUnverified:
            return tr.Text("hier.ddol_unverified", "DontDestroyOnLoad scene identity could not be verified");
        case InspectorErrorCode::RestorePartialFailed:
        case InspectorErrorCode::None:
            break;
    }
    if (raw.empty()) return {};
    if (raw == "Object is no longer alive" || raw == "Target object is no longer alive") {
        return tr.Text("err.object_dead", "Object is no longer alive");
    }
    if (raw == "Cannot capture original value for reversible backup" ||
        raw == "Cannot read original member value; write aborted to preserve restore safety" ||
        raw.rfind("Cannot capture original ", 0) == 0 ||
        raw.rfind("Failed to read original dictionary value", 0) == 0 ||
        raw.rfind("Failed to acquire backup handle", 0) == 0) {
        return tr.Text("err.backup_capture_failed", "Cannot read original value; write aborted to preserve restore safety");
    }
    if (raw.rfind("Cannot verify ", 0) == 0) {
        return tr.Text("err.backup_verification_failed", "Cannot verify current collection value; kept backup to avoid overwriting game state");
    }
    if (raw == "No original backup stored for this member" ||
        raw.rfind("No backup stored for ", 0) == 0) {
        return tr.Text("err.no_member_backup", "No original backup stored for this member");
    }
    if (raw == "Index write is not supported for IDictionary; write by key instead" ||
        raw.rfind("IDictionary requires explicit key identity", 0) == 0) {
        return tr.Text("err.dict_index_unsupported", "Index write is not supported for IDictionary; write by key instead");
    }
    if (raw.rfind("Dictionary key not found", 0) == 0) {
        return tr.Text("err.dict_key_not_found", "Dictionary key not found");
    }
    if (raw.rfind("Ambiguous dictionary key", 0) == 0) {
        return tr.Text("err.dict_key_ambiguous", "Ambiguous dictionary key; refresh or specify exact key object ID");
    }
    if (raw.rfind("Array element ", 0) == 0) {
        return tr.Text("err.array_restore_conflict", "Array element changed since edit; skipped restore to avoid overwriting");
    }
    if (raw.rfind("List element ", 0) == 0 || raw.rfind("List structure changed", 0) == 0) {
        return tr.Text("err.list_restore_conflict", "List element changed since edit; skipped restore to avoid overwriting");
    }
    if (raw.rfind("Dictionary entry ", 0) == 0 ||
        raw.rfind("Dictionary key ", 0) == 0 ||
        raw.rfind("Dictionary value ", 0) == 0) {
        return tr.Text("err.dict_restore_conflict", "Dictionary entry changed or was deleted; skipped restore");
    }
    if (raw.rfind("Struct parent write-back failed", 0) == 0 ||
        raw.rfind("Nested struct write-back exceeded", 0) == 0) {
        return tr.Text("err.struct_writeback_failed", "Struct parent write-back failed");
    }
    if (raw == "Unity method-hook service is unavailable" ||
        raw.rfind("Unity method-hook service is unavailable", 0) == 0 ||
        raw.rfind("Method call monitor is unavailable", 0) == 0) {
        return tr.Text("hook.unavailable", "Method call monitor service is unavailable in this session");
    }
    if (raw == "No active camera") {
        return tr.Text("err.no_active_camera", "No active camera");
    }
    if (raw == "UGUI metadata unavailable") {
        return tr.Text("err.ugui_unavailable", "UGUI metadata unavailable");
    }
    if (raw == "Failed to enumerate UGUI Graphic objects") {
        return tr.Text("err.ugui_enum_failed", "Failed to enumerate UGUI Graphic objects");
    }
    if (raw.rfind("No UI hits", 0) == 0) {
        return tr.Text("pick.empty", "No hit candidates");
    }
    if (raw.rfind("Property getter ", 0) == 0 || raw == "Invalid property getter") {
        return tr.Text("err.property_getter_failed", "Property getter failed");
    }
    if (raw.rfind("Method invocation ", 0) == 0 || raw.rfind("Generic method invocation ", 0) == 0 ||
        raw.rfind("Method is ", 0) == 0 || raw.rfind("Invalid method ", 0) == 0 ||
        raw.rfind("MakeGenericMethod", 0) == 0 || raw.rfind("Invalid argument", 0) == 0 ||
        raw.rfind("Invalid value argument", 0) == 0 || raw.rfind("Invalid ref argument", 0) == 0) {
        return tr.Text("err.invoke_failed", "Method invocation failed");
    }
    if (raw.rfind("IDictionaryEnumerator.", 0) == 0 || raw.rfind("IEnumerator.", 0) == 0 ||
        raw.rfind("IList.get_Item", 0) == 0 || raw == "IDictionary.GetEnumerator failed") {
        return tr.Text("err.collection_read_failed", "Failed to read collection entries");
    }
    if (raw.rfind("Target collection element changed", 0) == 0) {
        return tr.Text("err.collection_target_changed", "Target collection element changed since snapshot; refresh before editing");
    }
    if (raw.rfind("Field write ", 0) == 0 || raw.rfind("Property setter ", 0) == 0 ||
        raw.rfind("Array ", 0) == 0 || raw.rfind("IList.", 0) == 0 || raw.rfind("IDictionary.", 0) == 0 ||
        raw.rfind("GameObject.SetActive", 0) == 0 || raw.rfind("Component.set_enabled", 0) == 0 ||
        raw.rfind("Static FieldInfo.SetValue", 0) == 0 || raw.rfind("Failed to box ", 0) == 0 ||
        raw.rfind("Failed to restore Transform", 0) == 0 || raw == "Object is not a writable Array or IList" ||
        raw == "Object does not support active or enabled toggling") {
        return tr.Text("err.write_failed", "Write operation failed");
    }
    return std::string(raw);
}

std::string LocalizeErrorDetail(const Localizer& tr, std::string_view raw) {
    return LocalizeErrorDetail(tr, InspectorErrorCode::None, raw);
}

std::string FormatErrorBanner(const Localizer& tr, InspectorErrorCode code, std::string_view raw) {
    if (code == InspectorErrorCode::None && raw.empty()) return {};
    const std::string detail = LocalizeErrorDetail(tr, code, raw);
    const std::array<std::string_view, 1> args{detail};
    return tr.Format("err.banner", "Error: {0}", args);
}

std::string FormatErrorBanner(const Localizer& tr, std::string_view raw) {
    return FormatErrorBanner(tr, InspectorErrorCode::None, raw);
}

void DrawTopToolbar(Context& c, const CabbirdUiServiceV1* ui, Settings& s, const GizmoRenderSnapshot& gSnap) {
    const auto& tr = c.text;
    auto same = [&]() { ui->same_line(ui->user, 0.f, -1.f); };
    bool dirty = false;

    if (SelBtn(ui, tr.Label("pick.toggle", "Pick", "tb_pick"), c.pickActive)) {
        c.pickActive = !c.pickActive;
        if (!c.pickActive) {
            c.pickFrozen = false;
            std::scoped_lock lk(c.snapMutex);
            c.hoverPickSnap.reset();
        }
    }
    same();
    if (SelBtn(ui, tr.Label("pick.mode3d", "3D", "tb_3d"), !c.pickUiMode)) {
        if (c.pickUiMode) {
            c.pickUiMode = false;
            s.pickUiMode = 0;
            dirty = true;
        }
    }
    same();
    if (SelBtn(ui, tr.Label("pick.modeui", "UI", "tb_ui"), c.pickUiMode)) {
        if (!c.pickUiMode) {
            c.pickUiMode = true;
            s.pickUiMode = 1;
            dirty = true;
        }
    }
    same();
    if (SelBtn(ui, tr.Label("gizmo.toggle", "Gizmo", "tb_gz"), s.showGizmo != 0)) {
        s.showGizmo = s.showGizmo ? 0 : 1; dirty = true;
    }
    same();
    if (SelBtn(ui, tr.Label("gizmo.move", "Move", "tb_mv"), s.showMove != 0)) {
        s.showMove = s.showMove ? 0 : 1; dirty = true;
    }
    same();
    if (SelBtn(ui, tr.Label("gizmo.rotate", "Rotate", "tb_rt"), s.showRotate != 0)) {
        s.showRotate = s.showRotate ? 0 : 1; dirty = true;
    }
    same();
    if (SelBtn(ui, tr.Label("gizmo.scale", "Scale", "tb_sc"), s.showScale != 0)) {
        s.showScale = s.showScale ? 0 : 1; dirty = true;
    }
    same();
    const std::string spaceLabel = s.localSpace
        ? tr.Label("gizmo.local", "Local", "tb_sp")
        : tr.Label("gizmo.world", "World", "tb_sp");
    if (Btn(ui, spaceLabel)) {
        s.localSpace = s.localSpace ? 0 : 1; dirty = true;
    }
    same();
    if (SelBtn(ui, tr.Label("gizmo.bounds", "Box", "tb_bx"), s.showBounds != 0)) {
        s.showBounds = s.showBounds ? 0 : 1; dirty = true;
    }
    if (gSnap.hasTarget) {
        same();
        if (Btn(ui, tr.Label("gizmo.clear", "Clear Gizmo", "tb_clr"))) {
            Command cmd{};
            cmd.kind = CommandKind::SetGizmoTarget;
            cmd.objId = 0;
            cmd.flagB = IsObjIdReferencedInUi(c, gSnap.targetObjId);
            PushCommand(c, std::move(cmd));
        }
    }
    if (!c.tfUndoStack.empty() || !c.tfRedoStack.empty()) {
        auto actBtn = [&](std::string_view lbl, bool en) -> bool {
            if (HAS_UI(ui, button_enabled)) return ui->button_enabled(ui->user, StringView(lbl), 0.f, 0.f, en ? 1 : 0) != 0;
            return en && Btn(ui, lbl);
        };
        same();
        if (actBtn(tr.Label("btn.undo", "Undo", "tb_undo"), !c.tfUndoStack.empty())) {
            PerformTransformUndo(c);
        }
        same();
        if (actBtn(tr.Label("btn.redo", "Redo", "tb_redo"), !c.tfRedoStack.empty())) {
            PerformTransformRedo(c);
        }
    }
    if (!c.mcpUrl.empty()) {
        same();
        if (Btn(ui, tr.Label("mcp.copy", "Copy MCP", "tb_mcpcp"))) {
            CopyToClipboard(mcp::BuildClientConfigJson(c.mcpUrl));
        }
        if (HAS_UI(ui, text_link)) {
            same();
            ui->text_link(ui->user, StringView(tr.Text("mcp.page", "MCP Page")), StringView(c.mcpUrl));
        }
        same();
        if (ui->checkbox(ui->user, StringView(tr.Label("mcp.allow_write", "Allow MCP Write/Invoke", "tb_mcpwr")), &s.mcpAllowWrite)) {
            dirty = true;
        }
    }

    if (dirty) {
        { std::scoped_lock lk(c.settingsMutex); c.settings = s; }
        QueueSaveSettings(c);
    }
    ui->separator(ui->user);
}

void DrawMcpActionBar(Context& c, const CabbirdUiServiceV1* ui) {
    std::deque<Context::McpActionEntry> acts;
    {
        std::scoped_lock lk(c.snapMutex);
        if (c.mcpActions.empty()) return;
        acts = c.mcpActions;
    }
    const auto& tr = c.text;
    auto same = [&]() { ui->same_line(ui->user, 0.f, -1.f); };
    auto kindLabel = [&](std::string_view k) -> std::string {
        if (k == "write") return tr.Text("mcp.act_write", "Write");
        if (k == "restore") return tr.Text("mcp.act_restore", "Restore");
        if (k == "invoke") return tr.Text("mcp.act_invoke", "Invoke");
        if (k == "transform") return tr.Text("tf.header", "Transform");
        if (k == "active") return tr.Text("insp.active", "Active");
        return std::string(k);
    };
    auto jumpTo = [&](const Context::McpActionEntry& e) {
        if (e.objId != 0) OpenOrFocusObjectTab(c, e.objId, false);
        else if (e.classPtr != 0) OpenOrFocusStaticTab(c, e.classPtr);
    };

    const auto& latest = acts.back();
    const std::string kLbl = kindLabel(latest.kind);
    const std::array<std::string_view, 3> eArgs{kLbl, latest.targetLabel, latest.summary};
    TextLine(ui, tr.Format("mcp.act_entry", "MCP [{0}] {1} | {2}", eArgs));
    if (latest.objId != 0 || latest.classPtr != 0) {
        same();
        if (Btn(ui, tr.Label("mcp.jump_btn", "Inspect", "mcp_jmp0"))) jumpTo(latest);
    }
    if (acts.size() > 1) {
        same();
        const std::string cntS = std::to_string(acts.size());
        const std::array<std::string_view, 1> hArgs{cntS};
        if (SelBtn(ui, tr.Format("mcp.history_btn", "History ({0})", hArgs) + "###mcp_hist", c.mcpHistoryOpen)) {
            c.mcpHistoryOpen = !c.mcpHistoryOpen;
        }
    }
    same();
    if (Btn(ui, tr.Label("btn.clear", "Clear", "mcp_clr"))) {
        std::scoped_lock lk(c.snapMutex);
        c.mcpActions.clear();
        c.mcpHistoryOpen = false;
    }

    if (c.mcpHistoryOpen && acts.size() > 1) {
        if (ChildScope ch(ui, "##mcp_hist_list", 0.f, 110.f); ch) {
            for (auto it = acts.rbegin(); it != acts.rend(); ++it) {
                const auto& e = *it;
                const std::string kl = kindLabel(e.kind);
                const std::array<std::string_view, 3> aArgs{kl, e.targetLabel, e.summary};
                TextLine(ui, tr.Format("mcp.act_entry", "MCP [{0}] {1} | {2}", aArgs));
                if (e.objId != 0 || e.classPtr != 0) {
                    same();
                    if (Btn(ui, tr.Label("mcp.jump_btn", "Inspect", "mcp_j_" + std::to_string(e.id)))) jumpTo(e);
                }
            }
        }
    }
    ui->separator(ui->user);
}

void RevealObjectInHierarchy(Context& c, uint64_t objId, bool resetScroll = true) {
    if (!objId) return;
    c.hierFilter[0] = '\0';
    c.hierActiveOnly = 0;
    c.hierPinnedTargetObjId = objId;
    c.hierLastAutoRevealedId = objId;
    if (resetScroll) ++c.hierScrollResetGen;
    c.activeView = MainView::Hierarchy;
    c.hierRequestedOnce = true;
    Command cmd{};
    cmd.kind = CommandKind::RefreshHierarchy;
    cmd.sceneIndex = c.hierSceneIdx;
    cmd.objId = objId;
    cmd.flagA = false;
    cmd.flagB = true; // revealSelected: switch scene, auto-expand ancestors, promote branch + slice siblings
    cmd.expandedIds = c.hierExpanded;
    PushCommand(c, std::move(cmd));
}

void DrawHierarchyTab(Context& c, const CabbirdUiServiceV1* ui, const GizmoRenderSnapshot& gSnap) {
    const auto& tr = c.text;
    auto same = [&]() { ui->same_line(ui->user, 0.f, -1.f); };

    uint64_t currentFocusObjId = gSnap.hasTarget ? gSnap.targetObjId : 0;
    for (const auto& t : c.tabs) {
        if (t.tabId == c.activeTabId && t.snap) {
            if (t.snap->ownerGameObjectId) currentFocusObjId = t.snap->ownerGameObjectId;
            else if (t.snap->isGameObject) currentFocusObjId = t.snap->objId;
            break;
        }
    }

    auto triggerRefresh = [&](bool clearPin = false) {
        if (clearPin) {
            c.hierPinnedTargetObjId = 0;
            ++c.hierScrollResetGen;
        }
        const bool keepPinned = (c.hierPinnedTargetObjId != 0 && c.hierFilter[0] == '\0');
        Command cmd{};
        cmd.kind = CommandKind::RefreshHierarchy;
        cmd.sceneIndex = c.hierSceneIdx;
        cmd.objId = keepPinned ? c.hierPinnedTargetObjId : currentFocusObjId;
        cmd.textA = c.hierFilter;
        cmd.flagA = c.hierActiveOnly != 0;
        cmd.flagB = keepPinned;
        cmd.expandedIds = c.hierExpanded;
        PushCommand(c, std::move(cmd));
    };

    if (!c.hierRequestedOnce) {
        c.hierRequestedOnce = true;
        triggerRefresh(false);
    }

    // Quick shortcuts
    if (Btn(ui, tr.Label("quick.camera", "Main Camera", "q_cam"))) {
        Command cmd{}; cmd.kind = CommandKind::OpenQuickTarget; cmd.textA = "camera"; cmd.tabId = c.nextTabId++;
        PushCommand(c, std::move(cmd));
    }
    same();
    if (Btn(ui, tr.Label("quick.player", "Player", "q_plr"))) {
        Command cmd{}; cmd.kind = CommandKind::OpenQuickTarget; cmd.textA = "player"; cmd.tabId = c.nextTabId++;
        PushCommand(c, std::move(cmd));
    }
    same();
    if (Btn(ui, tr.Label("quick.eventsystem", "EventSystem", "q_es"))) {
        Command cmd{}; cmd.kind = CommandKind::OpenQuickTarget; cmd.textA = "eventsystem"; cmd.tabId = c.nextTabId++;
        PushCommand(c, std::move(cmd));
    }
    same();
    if (Btn(ui, tr.Label("btn.refresh", "Refresh", "h_ref"))) {
        triggerRefresh(false);
    }
    if (currentFocusObjId != 0) {
        same();
        if (SelBtn(ui, tr.Label("hier.locate", "Locate Selected", "h_loc"), true)) {
            RevealObjectInHierarchy(c, currentFocusObjId, true);
        }
    }
    if (c.hierPinnedTargetObjId != 0) {
        same();
        if (Btn(ui, tr.Label("hier.unpin", "Full Order", "h_unpin"))) {
            triggerRefresh(true);
        }
    }

    if (HAS_UI(ui, set_next_item_width)) ui->set_next_item_width(ui->user, 220.f);
    if (ui->input_text(ui->user, StringView(tr.Label("hier.filter", "Filter", "h_flt")), c.hierFilter, sizeof(c.hierFilter), 0)) {
        triggerRefresh(true);
    }
    same();
    if (ui->checkbox(ui->user, StringView(tr.Label("hier.active_only", "Active only", "h_act")), &c.hierActiveOnly)) {
        {
            std::scoped_lock lk(c.settingsMutex);
            c.settings.hierActiveOnly = c.hierActiveOnly;
        }
        QueueSaveSettings(c);
        triggerRefresh(false);
    }

    std::shared_ptr<HierarchySnapshot> snap;
    {
        std::scoped_lock lk(c.snapMutex);
        snap = c.hierarchySnap;
    }
    if (!snap) return;

    if (snap->revision != c.hierSyncedRevision) {
        c.hierSyncedRevision = snap->revision;
        c.hierSceneIdx = snap->activeSceneIndex;
        for (uint64_t aid : snap->revealedExpandedIds) {
            c.hierExpanded.insert(aid);
        }
    }

    // Scene chips
    for (size_t i = 0; i < snap->scenes.size(); ++i) {
        if (i > 0) same();
        const auto& sc = snap->scenes[i];
        std::string lbl = sc.name;
        if (sc.rootCount >= 0) lbl += " (" + std::to_string(sc.rootCount) + ")";
        lbl += "###h_sc_" + std::to_string(sc.index);
        if (SelBtn(ui, lbl, snap->activeSceneIndex == sc.index)) {
            c.hierSceneIdx = sc.index;
            triggerRefresh(true);
        }
    }
    ui->separator(ui->user);
    if (snap->ddolUnverified) {
        TextOut(ui, tr.Text("hier.ddol_unverified", "Cannot verify DontDestroyOnLoad scene identity"));
    }
    if (snap->truncated) {
        TextOut(ui, tr.Text("hier.truncated", "Hierarchy truncated (frame budget or node limit reached)"));
    }

    const std::string listChildId = "##hier_list_" + std::to_string(c.hierScrollResetGen);
    if (ChildScope child(ui, listChildId); child) {
        for (size_t i = 0; i < snap->nodes.size(); ++i) {
            const auto& n = snap->nodes[i];
            if (n.depth > 0) {
                ui->set_cursor_pos_x(ui->user, static_cast<float>(std::min(n.depth, 32)) * 14.f + 6.f);
            }
            int act = n.activeSelf ? 1 : 0;
            const std::string chkId = "##ha_" + std::to_string(n.objId);
            const bool chkChanged = HAS_UI(ui, checkbox_square)
                ? (ui->checkbox_square(ui->user, StringView(chkId), &act) != 0)
                : (ui->checkbox(ui->user, StringView(chkId), &act) != 0);
            if (chkChanged) {
                Command cmd{};
                cmd.kind = CommandKind::SetGameObjectActive;
                cmd.objId = n.objId;
                cmd.flagA = act != 0;
                PushCommand(c, std::move(cmd));
                // Keep exact same pinned branch & scroll position while refreshing active state
                triggerRefresh(false);
            }
            same();
            if (n.childCount > 0) {
                const std::string expLbl = (n.expanded ? "-" : "+") + std::string("##hexp_") + std::to_string(n.objId);
                if (Btn(ui, expLbl, 24.f, 0.f)) {
                    if (c.hierExpanded.count(n.objId)) c.hierExpanded.erase(n.objId);
                    else c.hierExpanded.insert(n.objId);
                    triggerRefresh(false);
                }
                same();
            }
            const bool isSel = n.isSelected || (currentFocusObjId != 0 && n.objId == currentFocusObjId);
            std::string nodeLbl = (isSel ? "> " : "") + n.name;
            if (n.childCount > 0) nodeLbl += " [" + std::to_string(n.childCount) + "]";
            nodeLbl += "##hn_" + std::to_string(n.objId);
            if (SelBtn(ui, nodeLbl, isSel)) {
                OpenOrFocusObjectTab(c, n.objId, true);
            }
        }
    }
}

void DrawSearchTab(Context& c, const CabbirdUiServiceV1* ui) {
    const auto& tr = c.text;
    auto same = [&]() { ui->same_line(ui->user, 0.f, -1.f); };

    auto runSearch = [&](size_t page, bool forceFresh) {
        c.searchPage = page;
        Command cmd{};
        cmd.kind = CommandKind::SearchObjects;
        cmd.textA = c.searchTypeBuf;
        cmd.textB = c.searchNameBuf;
        cmd.flagA = c.searchActiveOnly != 0;
        cmd.flagB = forceFresh;
        cmd.page = page;
        PushCommand(c, std::move(cmd));
    };

    static constexpr std::array<std::pair<const char*, const char*>, 8> kPresets{{
        {"GameObject", "UnityEngine.GameObject"},
        {"Component", "UnityEngine.Component"},
        {"MonoBehaviour", "UnityEngine.MonoBehaviour"},
        {"Renderer", "UnityEngine.Renderer"},
        {"Camera", "UnityEngine.Camera"},
        {"Canvas", "UnityEngine.Canvas"},
        {"Material", "UnityEngine.Material"},
        {"Object", "UnityEngine.Object"}
    }};
    for (size_t i = 0; i < kPresets.size(); ++i) {
        if (i > 0) same();
        const bool active = std::strcmp(c.searchTypeBuf, kPresets[i].second) == 0;
        const std::string lbl = std::string(kPresets[i].first) + "##sp_" + std::to_string(i);
        if (SelBtn(ui, lbl, active)) {
            std::snprintf(c.searchTypeBuf, sizeof(c.searchTypeBuf), "%s", kPresets[i].second);
            runSearch(0, true);
        }
    }

    if (HAS_UI(ui, set_next_item_width)) ui->set_next_item_width(ui->user, 230.f);
    ui->input_text(ui->user, StringView(tr.Label("search.type", "Type", "s_type")), c.searchTypeBuf, sizeof(c.searchTypeBuf), 0);
    same();
    if (HAS_UI(ui, set_next_item_width)) ui->set_next_item_width(ui->user, 200.f);
    ui->input_text(ui->user, StringView(tr.Label("search.name", "Name", "s_name")), c.searchNameBuf, sizeof(c.searchNameBuf), 0);
    same();
    if (ui->checkbox(ui->user, StringView(tr.Label("hier.active_only", "Active only", "s_act")), &c.searchActiveOnly)) {
        {
            std::scoped_lock lk(c.settingsMutex);
            c.settings.searchActiveOnly = c.searchActiveOnly;
        }
        QueueSaveSettings(c);
    }
    same();
    if (Btn(ui, tr.Label("btn.search", "Search", "s_go"))) {
        runSearch(0, true);
    }

    std::shared_ptr<SearchSnapshot> snap;
    {
        std::scoped_lock lk(c.snapMutex);
        snap = c.searchSnap;
    }
    if (!snap) return;

    if (snap->errorCode != InspectorErrorCode::None || !snap->error.empty()) {
        TextOut(ui, FormatErrorBanner(tr, snap->errorCode, snap->error));
        return;
    }
    const std::string pageS = std::to_string(snap->page + 1);
    const std::string totalS = std::to_string(snap->totalMatched);
    const std::array<std::string_view, 2> args{pageS, totalS};
    TextLine(ui, tr.Format("search.summary", "Page {0} | Total: {1}", args));
    if (snap->truncated || !snap->scanComplete) {
        same();
        const std::string scS = std::to_string(snap->scannedCount);
        const std::string rawS = std::to_string(snap->rawTotal);
        const std::array<std::string_view, 2> tArgs{scS, rawS};
        TextLine(ui, tr.Format("search.truncated", "(Scanned {0}/{1})", tArgs));
    }
    if (snap->page > 0) {
        same();
        if (Btn(ui, tr.Label("btn.prev", "Prev", "s_prev"))) runSearch(snap->page - 1, false);
    }
    if (snap->canContinueScan && !snap->hasNextPage) {
        same();
        if (Btn(ui, tr.Label("btn.continue_scan", "Continue Scan", "s_cont"))) runSearch(snap->page, false);
    }
    if (snap->hasNextPage) {
        same();
        if (Btn(ui, tr.Label("btn.next", "Next", "s_next"))) runSearch(snap->page + 1, false);
    }
    ui->separator(ui->user);

    if (ChildScope child(ui, "##search_res"); child) {
        if (TableScope tbl(ui, "##search_tbl", 3); tbl) {
            ui->table_next_row(ui->user);
            ui->table_next_column(ui->user); TextOut(ui, tr.Text("col.name", "Name"));
            ui->table_next_column(ui->user); TextOut(ui, tr.Text("col.type", "Type"));
            ui->table_next_column(ui->user); TextOut(ui, tr.Text("col.actions", "Actions"));
            for (size_t i = 0; i < snap->items.size(); ++i) {
                const auto& it = snap->items[i];
                ui->table_next_row(ui->user);
                ui->table_next_column(ui->user); TextOut(ui, it.name);
                ui->table_next_column(ui->user); TextOut(ui, it.typeName);
                ui->table_next_column(ui->user);
                if (Btn(ui, tr.Label("btn.inspect", "Inspect", "si_" + std::to_string(i)))) {
                    OpenOrFocusObjectTab(c, it.objId, true);
                }
                same();
                if (Btn(ui, tr.Label("gizmo.toggle", "Gizmo", "sg_" + std::to_string(i)))) {
                    Command cmd{}; cmd.kind = CommandKind::SetGizmoTarget; cmd.objId = it.objId;
                    PushCommand(c, std::move(cmd));
                }
            }
        }
    }
}

void DrawTypesTab(Context& c, const CabbirdUiServiceV1* ui) {
    const auto& tr = c.text;
    auto same = [&]() { ui->same_line(ui->user, 0.f, -1.f); };

    auto runTypes = [&](size_t page) {
        c.typesPage = page;
        Command cmd{};
        cmd.kind = CommandKind::SearchTypes;
        cmd.textA = c.typesAsmBuf;
        cmd.textB = c.typesClsBuf;
        cmd.page = page;
        PushCommand(c, std::move(cmd));
    };

    if (HAS_UI(ui, set_next_item_width)) ui->set_next_item_width(ui->user, 190.f);
    ui->input_text(ui->user, StringView(tr.Label("types.assembly", "Assembly", "t_asm")), c.typesAsmBuf, sizeof(c.typesAsmBuf), 0);
    same();
    if (HAS_UI(ui, set_next_item_width)) ui->set_next_item_width(ui->user, 220.f);
    ui->input_text(ui->user, StringView(tr.Label("types.class", "Class", "t_cls")), c.typesClsBuf, sizeof(c.typesClsBuf), 0);
    same();
    if (Btn(ui, tr.Label("btn.search", "Search", "t_go"))) runTypes(0);

    std::shared_ptr<TypesSnapshot> snap;
    {
        std::scoped_lock lk(c.snapMutex);
        snap = c.typesSnap;
    }
    if (!snap) return;

    const std::string pageS = std::to_string(snap->page + 1);
    const std::string totalS = std::to_string(snap->totalMatched);
    const std::array<std::string_view, 2> args{pageS, totalS};
    TextLine(ui, tr.Format("search.summary", "Page {0} | Total: {1}", args));
    if (snap->truncated) {
        same();
        TextLine(ui, tr.Text("types.truncated", "(Catalog scan paused for frame budget)"));
    }
    if (snap->page > 0) {
        same();
        if (Btn(ui, tr.Label("btn.prev", "Prev", "t_prev"))) runTypes(snap->page - 1);
    }
    if (snap->canContinueScan && !snap->hasNextPage) {
        same();
        if (Btn(ui, tr.Label("btn.continue_scan", "Continue Scan", "t_cont"))) runTypes(snap->page);
    }
    if (snap->hasNextPage) {
        same();
        if (Btn(ui, tr.Label("btn.next", "Next", "t_next"))) runTypes(snap->page + 1);
    }
    ui->separator(ui->user);

    if (ChildScope child(ui, "##types_res"); child) {
        if (TableScope tbl(ui, "##types_tbl", 3); tbl) {
            ui->table_next_row(ui->user);
            ui->table_next_column(ui->user); TextOut(ui, tr.Text("types.class", "Class"));
            ui->table_next_column(ui->user); TextOut(ui, tr.Text("types.assembly", "Assembly"));
            ui->table_next_column(ui->user); TextOut(ui, tr.Text("col.actions", "Actions"));
            for (size_t i = 0; i < snap->items.size(); ++i) {
                const auto& it = snap->items[i];
                ui->table_next_row(ui->user);
                ui->table_next_column(ui->user); TextOut(ui, it.fullName);
                ui->table_next_column(ui->user); TextOut(ui, it.assembly);
                ui->table_next_column(ui->user);
                if (Btn(ui, tr.Label("types.inspect_static", "Static", "ts_" + std::to_string(i)))) {
                    OpenOrFocusStaticTab(c, it.classPtr);
                }
            }
        }
    }
}

void DrawPickTab(Context& c, const CabbirdUiServiceV1* ui, Settings& s) {
    const auto& tr = c.text;
    auto same = [&]() { ui->same_line(ui->user, 0.f, -1.f); };
    bool dirty = false;

    if (ui->checkbox(ui->user, StringView(tr.Label("pick.colliders", "Include Colliders", "pk_col")), &s.includeColliders)) {
        dirty = true;
    }
    same();
    if (ui->checkbox(ui->user, StringView(tr.Label("pick.filter_junk", "Filter Particles/Triggers", "pk_jnk")), &s.pickFilterJunk)) {
        dirty = true;
    }
    same();
    if (HAS_UI(ui, set_next_item_width)) ui->set_next_item_width(ui->user, 80.f);
    if (ui->input_double(ui->user, StringView(tr.Label("gizmo.grid_step", "Grid (m)", "pk_grid")), &s.gridStep, 0.0, 0.0)) {
        s.gridStep = std::clamp(s.gridStep, 0.01, 100.0);
        dirty = true;
    }
    same();
    if (HAS_UI(ui, set_next_item_width)) ui->set_next_item_width(ui->user, 80.f);
    if (ui->input_double(ui->user, StringView(tr.Label("gizmo.angle_step", "Angle (deg)", "pk_ang")), &s.angleStep, 0.0, 0.0)) {
        s.angleStep = std::clamp(s.angleStep, 1.0, 90.0);
        dirty = true;
    }
    if (dirty) {
        { std::scoped_lock lk(c.settingsMutex); c.settings = s; }
        QueueSaveSettings(c);
    }

    if (HAS_UI(ui, set_next_item_width)) ui->set_next_item_width(ui->user, 220.f);
    ui->input_text(ui->user, StringView(tr.Label("hier.filter", "Filter", "pk_flt")), c.pickFilter, sizeof(c.pickFilter), 0);
    if (c.pickActive) {
        same();
        const std::string frzLbl = c.pickFrozen
            ? tr.Label("pick.resume", "Resume Live (F8)", "pk_frz")
            : tr.Label("pick.freeze", "Freeze List (F8)", "pk_frz");
        if (SelBtn(ui, frzLbl, c.pickFrozen)) {
            c.pickFrozen = !c.pickFrozen;
            if (c.pickFrozen) {
                std::scoped_lock lk(c.snapMutex);
                if (c.hoverPickSnap && !c.hoverPickSnap->hits.empty()) c.pickSnap = c.hoverPickSnap;
            }
        }
    }
    same();
    if (Btn(ui, tr.Label("btn.clear", "Clear", "pk_clr"))) {
        c.pickFilter[0] = '\0';
        std::scoped_lock lk(c.snapMutex);
        c.pickSnap.reset();
    }

    std::shared_ptr<PickSnapshot> snap;
    {
        std::scoped_lock lk(c.snapMutex);
        snap = c.pickSnap;
    }
    ui->separator(ui->user);
    if (!snap || snap->hits.empty()) {
        if (snap && (snap->statusCode != InspectorErrorCode::None || !snap->status.empty())) {
            TextOut(ui, LocalizeErrorDetail(tr, snap->statusCode, snap->status));
        } else {
            TextOut(ui, tr.Text("pick.empty", "No hit candidates"));
        }
        return;
    }
    if (snap->truncated) {
        if (snap->statusCode == InspectorErrorCode::PickHardLimit ||
            snap->statusCode == InspectorErrorCode::UguiSlowFallback) {
            TextOut(ui, LocalizeErrorDetail(tr, snap->statusCode, snap->status));
        } else if (snap->canContinue) {
            TextOut(ui, tr.Text("pick.truncated", "Partial results (frame budget or scan limit reached); click again to continue"));
        } else {
            TextOut(ui, tr.Text("pick.truncated_stopped", "Partial results (scan stopped early)"));
        }
    }

    if (ChildScope child(ui, "##pick_list"); child) {
        if (TableScope tbl(ui, "##pick_tbl", 4); tbl) {
            ui->table_next_row(ui->user);
            ui->table_next_column(ui->user); TextOut(ui, tr.Text("col.name", "Name"));
            ui->table_next_column(ui->user); TextOut(ui, tr.Text("col.type", "Type"));
            ui->table_next_column(ui->user); TextOut(ui, snap->isUiMode ? tr.Text("pick.order", "Order") : tr.Text("pick.dist", "Distance"));
            ui->table_next_column(ui->user); TextOut(ui, tr.Text("col.actions", "Actions"));
            for (size_t i = 0; i < snap->hits.size(); ++i) {
                const auto& h = snap->hits[i];
                if (c.pickFilter[0] != '\0' &&
                    !ContainsCaseInsensitive(h.name, c.pickFilter) &&
                    !ContainsCaseInsensitive(h.detail, c.pickFilter)) {
                    continue;
                }
                ui->table_next_row(ui->user);
                ui->table_next_column(ui->user); TextOut(ui, h.name);
                ui->table_next_column(ui->user); TextOut(ui, h.detail);
                ui->table_next_column(ui->user);
                TextOut(ui, snap->isUiMode ? std::to_string(static_cast<int>(h.distance)) : (FormatDouble(h.distance, 2) + " m"));
                ui->table_next_column(ui->user);
                const bool isSel = (static_cast<int>(i) == snap->selectedIndex);
                if (SelBtn(ui, tr.Label("btn.inspect", "Inspect", "pki_" + std::to_string(i)), isSel)) {
                    OpenOrFocusPickTab(c, h.objId, !snap->isUiMode);
                }
                if (!snap->isUiMode) {
                    same();
                    if (Btn(ui, tr.Label("gizmo.toggle", "Gizmo", "pkg_" + std::to_string(i)))) {
                        Command cmd{}; cmd.kind = CommandKind::SetGizmoTarget; cmd.objId = h.objId;
                        PushCommand(c, std::move(cmd));
                    }
                }
            }
        }
    }
}

void DrawInspectorTabBody(Context& c, const CabbirdUiServiceV1* ui, Settings& s,
                          OpenTabUiState& tab, const GizmoRenderSnapshot& gSnap) {
    const auto& tr = c.text;
    auto same = [&]() { ui->same_line(ui->user, 0.f, -1.f); };
    const std::shared_ptr<InspectorTabSnapshot> snap = tab.snap;
    if (!snap || !SnapshotMatchesTab(tab, *snap)) {
        TextOut(ui, tr.Text("insp.loading", "Loading..."));
        return;
    }

    // In-tab navigation bar (Back / Forward / Breadcrumbs / Detach to New Tab)
    const bool canBack = tab.historyIndex > 0 && !tab.history.empty();
    const bool canFwd = (tab.historyIndex + 1) < tab.history.size();
    auto navBtn = [&](std::string_view lbl, bool enabled) -> bool {
        if (HAS_UI(ui, button_enabled)) {
            return ui->button_enabled(ui->user, StringView(lbl), 0.f, 0.f, enabled ? 1 : 0) != 0;
        }
        return enabled && Btn(ui, lbl);
    };
    if (navBtn(tr.Label("btn.back", "Back", "nbk_" + std::to_string(tab.tabId)), canBack)) {
        NavigateTabToIndex(c, tab, tab.historyIndex - 1, false);
    }
    same();
    if (navBtn(tr.Label("btn.forward", "Forward", "nfwd_" + std::to_string(tab.tabId)), canFwd)) {
        NavigateTabToIndex(c, tab, tab.historyIndex + 1, false);
    }
    if (tab.history.size() > 1) {
        const size_t maxCrumbs = 4;
        const size_t startIdx = (tab.historyIndex + 1 > maxCrumbs) ? (tab.historyIndex + 1 - maxCrumbs) : 0;
        if (startIdx > 0) {
            same();
            TextLine(ui, "...");
        }
        for (size_t hi = startIdx; hi <= tab.historyIndex && hi < tab.history.size(); ++hi) {
            same();
            if (hi > startIdx || startIdx > 0) {
                TextLine(ui, ">");
                same();
            }
            std::string cl = tab.history[hi].label;
            if (cl.empty()) cl = "#" + std::to_string(tab.history[hi].objId);
            if (cl.size() > 18) cl = cl.substr(0, 15) + "...";
            const bool isCur = (hi == tab.historyIndex);
            if (SelBtn(ui, cl + "##bc_" + std::to_string(tab.tabId) + "_" + std::to_string(hi), isCur) && !isCur) {
                NavigateTabToIndex(c, tab, hi, false);
            }
        }
    }
    if (tab.isPickTab || tab.history.size() > 1) {
        same();
        if (Btn(ui, tr.Label("btn.new_tab", "New Tab", "nnt_" + std::to_string(tab.tabId)))) {
            OpenNewSeparateTab(c, tab.objId, tab.staticClassPtr, tab.isStatic, snap->title);
        }
    }

    if (!snap->alive) {
        TextOut(ui, tr.Text("insp.destroyed", "Object destroyed"));
        return;
    }

    // Header row
    if (snap->isGameObject) {
        int act = snap->activeSelf ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(tr.Label("insp.active", "Active", "ia_" + std::to_string(tab.tabId))), &act)) {
            Command cmd{};
            cmd.kind = CommandKind::SetGameObjectActive;
            cmd.tabId = tab.tabId;
            cmd.objId = snap->objId;
            cmd.flagA = act != 0;
            PushCommand(c, std::move(cmd));
        }
        same();
    } else if (snap->hasEnabled) {
        int en = snap->enabled ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(tr.Label("insp.enabled", "Enabled", "ie_" + std::to_string(tab.tabId))), &en)) {
            Command cmd{};
            cmd.kind = CommandKind::SetComponentEnabled;
            cmd.tabId = tab.tabId;
            cmd.objId = snap->objId;
            cmd.flagA = en != 0;
            PushCommand(c, std::move(cmd));
        }
        same();
    }

    if (Btn(ui, tr.Label("btn.refresh", "Refresh", "ir_" + std::to_string(tab.tabId)))) {
        tab.editDrafts.clear();
        tab.arrayEditDrafts.clear();
        Command cmd{};
        cmd.kind = tab.isStatic ? CommandKind::OpenStaticTab : CommandKind::RefreshTab;
        cmd.tabId = tab.tabId;
        cmd.objId = tab.objId;
        cmd.classPtr = tab.staticClassPtr;
        cmd.page = tab.arrayPage;
        PushCommand(c, std::move(cmd));
        tab.tfBufInit = false;
    }

    if (snap->hasTransform) {
        const uint64_t gizmoId = snap->ownerGameObjectId ? snap->ownerGameObjectId : snap->objId;
        const bool isTarget = gSnap.hasTarget && gSnap.targetObjId == gizmoId;
        same();
        if (SelBtn(ui, tr.Label("insp.gizmo_target", "Gizmo Target", "igz_" + std::to_string(tab.tabId)), isTarget)) {
            Command cmd{};
            cmd.kind = CommandKind::SetGizmoTarget;
            cmd.objId = isTarget ? 0 : gizmoId;
            cmd.flagB = gSnap.hasTarget && IsObjIdReferencedInUi(c, gSnap.targetObjId);
            PushCommand(c, std::move(cmd));
        }
        same();
        if (Btn(ui, tr.Label("insp.reveal", "Reveal", "irev_" + std::to_string(tab.tabId)))) {
            RevealObjectInHierarchy(c, gizmoId);
        }
    }
    if (snap->isComponent && snap->ownerGameObjectId) {
        same();
        if (Btn(ui, tr.Label("insp.owner_go", "GameObject", "igo_" + std::to_string(tab.tabId)))) {
            NavigateTabInPlace(c, tab, snap->ownerGameObjectId, 0, true);
        }
    }
    if (snap->parentGameObjectId) {
        same();
        if (Btn(ui, tr.Label("insp.parent", "Parent", "ipar_" + std::to_string(tab.tabId)))) {
            NavigateTabInPlace(c, tab, snap->parentGameObjectId, 0, true, snap->parentName);
        }
    }
    if (!snap->hierarchyPath.empty()) {
        same();
        if (Btn(ui, tr.Label("insp.copy_path", "Copy Path", "icp_" + std::to_string(tab.tabId)))) {
            CopyToClipboard(snap->hierarchyPath);
        }
    }
    if (!snap->isStaticClass && snap->objId != 0) {
        same();
        if (Btn(ui, tr.Label("clip.copy_obj", "Copy Obj", "icpo_" + std::to_string(tab.tabId)))) {
            c.clipObjId = snap->objId;
            c.clipText = "#" + std::to_string(snap->objId);
            c.clipLabel = c.clipText + " " + snap->title;
            CopyToClipboard(c.clipText);
        }
    }
    if (!snap->isStaticClass && snap->classPtr != 0) {
        same();
        if (Btn(ui, tr.Label("nav.static_class", "Class (Static)", "istc_" + std::to_string(tab.tabId)))) {
            const std::string scLbl = !snap->superChain.empty() ? ("[Static] " + snap->superChain[0].shortName) : "[Static]";
            NavigateTabInPlace(c, tab, 0, snap->classPtr, false, scLbl);
        }
    }
    if (snap->isUnityObject && !snap->fullTypeName.empty()) {
        same();
        if (Btn(ui, tr.Label("nav.instances", "Find Instances", "ifnd_" + std::to_string(tab.tabId)))) {
            std::snprintf(c.searchTypeBuf, sizeof(c.searchTypeBuf), "%s", snap->fullTypeName.c_str());
            c.searchNameBuf[0] = '\0';
            c.searchActiveOnly = 0;
            c.searchPage = 0;
            c.activeView = MainView::Search;
            Command cmd{};
            cmd.kind = CommandKind::SearchObjects;
            cmd.textA = c.searchTypeBuf;
            cmd.textB = "";
            cmd.flagA = false;
            cmd.flagB = true;
            cmd.page = 0;
            PushCommand(c, std::move(cmd));
        }
    }

    std::string metaLine = snap->fullTypeName;
    if (snap->rawPtr) metaLine += " | " + FormatHexPtr(snap->rawPtr);
    if (!snap->sceneName.empty()) metaLine += " | " + snap->sceneName;
    if (!snap->tag.empty()) metaLine += " | Tag:" + snap->tag + " L:" + std::to_string(snap->layer);
    TextOut(ui, metaLine);
    if (snap->superChain.size() > 1) {
        TextLine(ui, tr.Text("nav.super_chain", "Inheritance") + ":");
        for (size_t ci = 0; ci < snap->superChain.size(); ++ci) {
            const auto& bc = snap->superChain[ci];
            same();
            if (ci > 0) {
                TextLine(ui, ">");
                same();
            }
            const bool isCurClass = (snap->isStaticClass && snap->staticClassPtr == bc.classPtr) || (!snap->isStaticClass && ci == 0);
            const std::string bcLbl = bc.shortName + "##sc_" + std::to_string(tab.tabId) + "_" + std::to_string(ci);
            if (SelBtn(ui, bcLbl, isCurClass) && bc.classPtr != 0) {
                NavigateTabInPlace(c, tab, 0, bc.classPtr, false, "[Static] " + bc.shortName);
            }
        }
    }
    if (snap->hasStructParent) {
        const std::array<std::string_view, 1> spArgs{snap->structParentLabel};
        TextLine(ui, tr.Format("insp.struct_parent", "Struct copy synced to: {0}", spArgs));
        if (snap->structParentObjId) {
            same();
            if (Btn(ui, tr.Label("insp.parent", "Parent", "isp_" + std::to_string(tab.tabId)))) {
                NavigateTabInPlace(c, tab, snap->structParentObjId, 0, false);
            }
        }
    }
    if (!c.clipText.empty()) {
        const std::array<std::string_view, 1> clArgs{c.clipLabel.empty() ? c.clipText : c.clipLabel};
        TextLine(ui, tr.Format("clip.banner", "Clipboard: {0}", clArgs));
        same();
        if (Btn(ui, tr.Label("btn.clear", "Clear", "clclr_" + std::to_string(tab.tabId)))) {
            c.clipObjId = 0;
            c.clipText.clear();
            c.clipLabel.clear();
        }
    }
    if (!snap->hierarchyPath.empty()) TextOut(ui, snap->hierarchyPath);
    if (snap->lastErrorCode != InspectorErrorCode::None || !snap->lastError.empty()) {
        TextOut(ui, FormatErrorBanner(tr, snap->lastErrorCode, snap->lastError));
    }
    if (!snap->lastNotice.empty()) {
        TextOut(ui, snap->lastNotice);
    }

    // Collapsible Transform grid for GameObject / Transform / Component (collapsed by default)
    if (snap->hasTransform) {
        ui->separator(ui->user);
        const uint64_t tfTargetId = snap->ownerGameObjectId ? snap->ownerGameObjectId : snap->objId;
        const bool liveGizmoSynced = gSnap.hasTarget && gSnap.targetObjId == tfTargetId && c.gizmoDrag.active;
        if (!tab.tfBufInit || liveGizmoSynced) {
            const TransformPose& p = liveGizmoSynced ? gSnap.pose : snap->worldPose;
            const Vec3 eu = p.rotation.ToUnityEuler();
            tab.tfPos[0] = p.position.x; tab.tfPos[1] = p.position.y; tab.tfPos[2] = p.position.z;
            tab.tfEuler[0] = eu.x; tab.tfEuler[1] = eu.y; tab.tfEuler[2] = eu.z;
            tab.tfScale[0] = p.scale.x; tab.tfScale[1] = p.scale.y; tab.tfScale[2] = p.scale.z;
            tab.tfBufInit = true;
        }

        const std::string posSummary = "(" + FormatDouble(tab.tfPos[0], 2) + ", " +
                                       FormatDouble(tab.tfPos[1], 2) + ", " +
                                       FormatDouble(tab.tfPos[2], 2) + ")";
        const std::string toggleLbl = std::string(s.transformExpanded ? "[-] " : "[+] ") +
                                      tr.Text("tf.header", "Transform") +
                                      (s.transformExpanded ? "" : ("  " + posSummary)) +
                                      "###tftog_" + std::to_string(tab.tabId);
        if (SelBtn(ui, toggleLbl, s.transformExpanded != 0)) {
            s.transformExpanded = s.transformExpanded ? 0 : 1;
            { std::scoped_lock lk(c.settingsMutex); c.settings = s; }
            QueueSaveSettings(c);
        }

        if (s.transformExpanded) {
            bool posCh = false, rotCh = false, sclCh = false;
            if (TableScope tfTbl(ui, "##tf_tbl_" + std::to_string(tab.tabId), 4); tfTbl) {
                ui->table_next_row(ui->user);
                ui->table_next_column(ui->user); TextLine(ui, tr.Text("tf.header", "Transform"));
                ui->table_next_column(ui->user); TextLine(ui, "X");
                ui->table_next_column(ui->user); TextLine(ui, "Y");
                ui->table_next_column(ui->user); TextLine(ui, "Z");

                auto drawVec3Row = [&](std::string_view label, const char* idPrefix, double v[3]) {
                    bool changed = false;
                    ui->table_next_row(ui->user);
                    ui->table_next_column(ui->user);
                    TextLine(ui, label);
                    for (int k = 0; k < 3; ++k) {
                        ui->table_next_column(ui->user);
                        if (HAS_UI(ui, set_next_item_width)) ui->set_next_item_width(ui->user, -1.f);
                        const std::string id = std::string("##") + idPrefix + std::to_string(k) + "_" + std::to_string(tab.tabId);
                        if (ui->input_double(ui->user, StringView(id), &v[k], 0.0, 0.0)) changed = true;
                    }
                    return changed;
                };
                posCh = drawVec3Row(tr.Text("tf.pos", "Pos"), "tp", tab.tfPos);
                rotCh = drawVec3Row(tr.Text("tf.rot", "Rot"), "tr", tab.tfEuler);
                sclCh = drawVec3Row(tr.Text("tf.scale", "Scale"), "ts", tab.tfScale);
            }

            if (posCh || rotCh || sclCh || Btn(ui, tr.Label("btn.apply", "Apply", "tfa_" + std::to_string(tab.tabId)))) {
                Command cmd{};
                cmd.kind = CommandKind::WriteTransform;
                cmd.tabId = tab.tabId;
                cmd.objId = tfTargetId;
                cmd.tabObjId = tab.objId;
                cmd.pose.position = {tab.tfPos[0], tab.tfPos[1], tab.tfPos[2]};
                cmd.pose.rotation = Quat::FromUnityEuler({tab.tfEuler[0], tab.tfEuler[1], tab.tfEuler[2]});
                cmd.pose.scale = {tab.tfScale[0], tab.tfScale[1], tab.tfScale[2]};
                cmd.flagA = true; cmd.flagB = true; cmd.flagC = true;
                RecordTransformUndo(c, tfTargetId, snap->worldPose, cmd.pose);
                PushCommand(c, std::move(cmd));
            }
            if (snap->hasOriginalTransform) {
                same();
                if (Btn(ui, tr.Label("btn.restore", "Restore", "tfr_" + std::to_string(tab.tabId)))) {
                    Command cmd{};
                    cmd.kind = CommandKind::RestoreTransform;
                    cmd.tabId = tab.tabId;
                    cmd.objId = tfTargetId;
                    cmd.tabObjId = tab.objId;
                    PushCommand(c, std::move(cmd));
                    tab.tfBufInit = false;
                }
            }
            if (gSnap.hasPlayerPos) {
                same();
                if (Btn(ui, tr.Label("tf.to_player", "To Player", "tfp_" + std::to_string(tab.tabId)))) {
                    TransformPose after = snap->worldPose;
                    after.position = gSnap.playerPos + Vec3{0.0, 0.5, 0.0};
                    RecordTransformUndo(c, tfTargetId, snap->worldPose, after);
                    Command cmd{};
                    cmd.kind = CommandKind::MoveObjectToPlayer;
                    cmd.tabId = tab.tabId;
                    cmd.objId = tfTargetId;
                    cmd.tabObjId = tab.objId;
                    PushCommand(c, std::move(cmd));
                    tab.tfBufInit = false;
                }
            }
            if (c.playerTeleport && c.playerTeleport->teleport) {
                same();
                if (Btn(ui, tr.Label("tf.tp_player", "TP Here", "tftp_" + std::to_string(tab.tabId)))) {
                    CabbirdUnityPlayerWriteRequestV1 req{sizeof(req)};
                    req.position[0] = tab.tfPos[0];
                    req.position[1] = tab.tfPos[1] + 1.0;
                    req.position[2] = tab.tfPos[2];
                    static_cast<void>(c.playerTeleport->teleport(c.playerTeleport->user, &req));
                }
            }
        }
    }

    ui->separator(ui->user);

    // Sub-tab selector buttons
    const std::string tSuffix = "_" + std::to_string(tab.tabId);
    if (SelBtn(ui, tr.Label("sub.members", "Members", "sm" + tSuffix), tab.subTab == 0)) tab.subTab = 0;
    if (snap->isGameObject) {
        same();
        const std::string cArg = std::to_string(snap->components.size());
        const std::array<std::string_view, 1> ca{cArg};
        if (SelBtn(ui, tr.Format("sub.components", "Components ({0})", ca) + "###sc" + tSuffix, tab.subTab == 1)) tab.subTab = 1;
    }
    if (!snap->children.empty()) {
        same();
        const std::string chArg = std::to_string(snap->children.size());
        const std::array<std::string_view, 1> cha{chArg};
        if (SelBtn(ui, tr.Format("sub.children", "Children ({0})", cha) + "###sch" + tSuffix, tab.subTab == 2)) tab.subTab = 2;
    }
    same();
    const std::string mArg = std::to_string(snap->methods.size());
    const std::array<std::string_view, 1> ma{mArg};
    if (SelBtn(ui, tr.Format("sub.methods", "Methods ({0})", ma) + "###smt" + tSuffix, tab.subTab == 3)) tab.subTab = 3;
    if (snap->isArrayLike) {
        same();
        const std::string eArg = std::to_string(snap->arrayLength);
        const std::array<std::string_view, 1> ea{eArg};
        if (SelBtn(ui, tr.Format("sub.elements", "Elements ({0})", ea) + "###sel" + tSuffix, tab.subTab == 4)) tab.subTab = 4;
    }

    // Sub-tab 0: Fields & Properties
    if (tab.subTab == 0) {
        // Track member value changes whenever a new snapshot arrives
        const auto now = std::chrono::steady_clock::now();
        if (tab.watchLastSnap != snap) {
            tab.watchLastSnap = snap;
            if (tab.watchObjId != tab.objId || tab.watchClassPtr != tab.staticClassPtr) {
                tab.watchObjId = tab.objId;
                tab.watchClassPtr = tab.staticClassPtr;
                tab.watchValues.clear();
                tab.changedMembers.clear();
                for (const auto& m : snap->members) {
                    if (!m.isLazy) tab.watchValues[m.id] = m.displayValue;
                }
            } else {
                for (const auto& m : snap->members) {
                    if (m.isLazy) continue;
                    auto [it, inserted] = tab.watchValues.emplace(m.id, m.displayValue);
                    if (!inserted && it->second != m.displayValue) {
                        tab.changedMembers[m.id] = {it->second, now + std::chrono::seconds(4)};
                        it->second = m.displayValue;
                    }
                }
            }
        }

        // Periodic live refresh (~350 ms) while inspecting members
        if (s.liveRefresh != 0 && !c.gizmoDrag.active &&
            tab.editingRefMemberId.empty() && tab.editingEnumMemberId.empty()) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - c.lastLiveRefreshTime);
            const bool stuck = c.liveRefreshInFlight.load() && elapsed >= std::chrono::milliseconds(2000);
            if ((!c.liveRefreshInFlight.load() && elapsed >= std::chrono::milliseconds(350)) || stuck) {
                c.lastLiveRefreshTime = now;
                c.liveRefreshInFlight.store(true);
                Command cmd{};
                cmd.kind = tab.isStatic ? CommandKind::OpenStaticTab : CommandKind::RefreshTab;
                cmd.tabId = tab.tabId;
                cmd.objId = tab.objId;
                cmd.classPtr = tab.staticClassPtr;
                cmd.page = tab.arrayPage;
                cmd.flagC = true; // mark as live refresh
                PushCommand(c, std::move(cmd));
            }
        }

        bool sDirty = false;
        if (HAS_UI(ui, set_next_item_width)) ui->set_next_item_width(ui->user, 190.f);
        ui->input_text(ui->user, StringView(tr.Label("hier.filter", "Filter", "mf" + tSuffix)), tab.memberFilter, sizeof(tab.memberFilter), 0);
        same();
        if (ui->checkbox(ui->user, StringView(tr.Label("opt.props", "Props", "mp" + tSuffix)), &s.evalProperties)) sDirty = true;
        same();
        if (ui->checkbox(ui->user, StringView(tr.Label("opt.inherited", "Inherited", "mi" + tSuffix)), &s.showInherited)) sDirty = true;
        same();
        if (ui->checkbox(ui->user, StringView(tr.Label("opt.static", "Static", "ms" + tSuffix)), &s.showStatic)) sDirty = true;
        same();
        if (ui->checkbox(ui->user, StringView(tr.Label("opt.nonpublic", "Non-Public", "mn" + tSuffix)), &s.showNonPublic)) sDirty = true;

        // Row 2: Live refresh, Pinned only, Changed only, Clear changes
        if (ui->checkbox(ui->user, StringView(tr.Label("view.live", "Live", "mlv" + tSuffix)), &s.liveRefresh)) {
            sDirty = true;
            if (s.liveRefresh) c.lastLiveRefreshTime = {};
        }
        same();
        ui->checkbox(ui->user, StringView(tr.Label("view.pinned_only", "Pinned", "mpin" + tSuffix)), &tab.pinnedOnly);
        same();
        const std::string chgCntS = std::to_string(tab.changedMembers.size());
        const std::array<std::string_view, 1> chgArgs{chgCntS};
        ui->checkbox(ui->user, StringView(tr.Format("view.changed_only", "Changed ({0})", chgArgs) + "###mchg" + tSuffix), &tab.changedOnly);
        if (!tab.changedMembers.empty()) {
            same();
            if (Btn(ui, tr.Label("view.clear_changes", "Clear Changes", "mclc" + tSuffix))) {
                tab.changedMembers.clear();
            }
        }
        if (snap->modifiedMemberCount > 0) {
            same();
            const std::string modCntS = std::to_string(snap->modifiedMemberCount);
            const std::array<std::string_view, 1> rArgs{modCntS};
            if (Btn(ui, tr.Format("prop.restore_all", "Restore All ({0})", rArgs) + "###mra" + tSuffix)) {
                Command cmd{};
                cmd.kind = CommandKind::RestoreAllEdits;
                cmd.tabId = tab.tabId;
                cmd.objId = tab.objId;
                cmd.classPtr = tab.staticClassPtr;
                cmd.page = tab.arrayPage;
                PushCommand(c, std::move(cmd));
            }
        }
        if (snap->membersTruncated) {
            same();
            if (snap->membersHitHardLimit) {
                TextLine(ui, tr.Text("insp.members_truncated_limit", "(Partial list: reflection limit reached)"));
            } else {
                TextLine(ui, tr.Text("insp.members_truncated", "(Partial list due to frame budget)"));
            }
        }

        if (sDirty) {
            { std::scoped_lock lk(c.settingsMutex); c.settings = s; }
            QueueSaveSettings(c);
        }

        auto isPinnedMember = [&](const std::string& mName) -> bool {
            return std::find(s.pinnedMembers.begin(), s.pinnedMembers.end(), mName) != s.pinnedMembers.end();
        };
        auto togglePinMember = [&](const std::string& mName) {
            auto pit = std::find(s.pinnedMembers.begin(), s.pinnedMembers.end(), mName);
            if (pit != s.pinnedMembers.end()) {
                s.pinnedMembers.erase(pit);
            } else if (s.pinnedMembers.size() < 64 && !mName.empty() && mName.size() <= 128) {
                s.pinnedMembers.push_back(mName);
            }
            { std::scoped_lock lk(c.settingsMutex); c.settings = s; }
            QueueSaveSettings(c);
        };

        std::vector<size_t> order;
        order.reserve(snap->members.size());
        for (size_t i = 0; i < snap->members.size(); ++i) {
            if (isPinnedMember(snap->members[i].name)) order.push_back(i);
        }
        for (size_t i = 0; i < snap->members.size(); ++i) {
            if (!isPinnedMember(snap->members[i].name)) order.push_back(i);
        }

        if (ChildScope child(ui, "##mem_list" + tSuffix); child) {
            if (TableScope tbl(ui, "##mem_tbl" + tSuffix, 3); tbl) {
                ui->table_next_row(ui->user);
                ui->table_next_column(ui->user); TextOut(ui, tr.Text("col.member", "Member"));
                ui->table_next_column(ui->user); TextOut(ui, tr.Text("col.type", "Type"));
                ui->table_next_column(ui->user); TextOut(ui, tr.Text("col.value", "Value"));
                for (const size_t i : order) {
                    const auto& m = snap->members[i];
                    if (m.isInherited && !s.showInherited) continue;
                    if (m.isStatic && !s.showStatic && !snap->isStaticClass) continue;
                    if (!m.isPublic && !s.showNonPublic) continue;
                    const bool pinned = isPinnedMember(m.name);
                    auto chgIt = tab.changedMembers.find(m.id);
                    bool hasChange = (chgIt != tab.changedMembers.end());
                    const std::string chgPrev = hasChange ? chgIt->second.previous : std::string{};
                    const auto chgUntil = hasChange ? chgIt->second.highlightUntil : std::chrono::steady_clock::time_point{};
                    if (tab.pinnedOnly && !pinned) continue;
                    if (tab.changedOnly && !hasChange) continue;
                    if (tab.memberFilter[0] != '\0' &&
                        !ContainsCaseInsensitive(m.name, tab.memberFilter) &&
                        !ContainsCaseInsensitive(m.typeName, tab.memberFilter)) {
                        continue;
                    }
                    const std::string rowId = std::to_string(tab.tabId) + "_" + std::to_string(i);
                    ui->table_next_row(ui->user);
                    ui->table_next_column(ui->user);
                    const std::string pinLbl = (pinned ? tr.Text("view.pinned", "Pinned") : tr.Text("view.pin", "Pin")) + "###mpn_" + rowId;
                    if (SelBtn(ui, pinLbl, pinned)) {
                        togglePinMember(m.name);
                    }
                    same();
                    if (hasChange) {
                        const bool hot = (now < chgUntil);
                        if (SelBtn(ui, tr.Label("view.changed_tag", "Changed", "mch_" + rowId), hot)) {
                            tab.changedMembers.erase(chgIt);
                            hasChange = false;
                        }
                        same();
                    }
                    std::string tag = m.isProperty ? "[P] " : "[F] ";
                    if (m.isStatic) tag += "S ";
                    TextOut(ui, tag + m.name);
                    ui->table_next_column(ui->user);
                    TextOut(ui, m.typeName);
                    ui->table_next_column(ui->user);
                    if (m.isLazy) {
                        if (Btn(ui, tr.Label("btn.eval", "Eval", "mev_" + rowId))) {
                            Command cmd{};
                            cmd.kind = CommandKind::EvalMember;
                            cmd.tabId = tab.tabId;
                            cmd.objId = tab.objId;
                            cmd.classPtr = tab.staticClassPtr;
                            cmd.member = m;
                            PushCommand(c, std::move(cmd));
                        }
                        if (m.isBlacklisted) {
                            same();
                            TextLine(ui, tr.Text("insp.blacklisted", "<blacklisted>"));
                        }
                    } else if (m.kind == ValueKind::Bool && m.canWrite) {
                        int b = m.boolVal ? 1 : 0;
                        if (ui->checkbox(ui->user, StringView("##mb_" + rowId), &b)) {
                            Command cmd{};
                            cmd.kind = CommandKind::WriteMember;
                            cmd.tabId = tab.tabId;
                            cmd.objId = tab.objId;
                            cmd.classPtr = tab.staticClassPtr;
                            cmd.member = m;
                            cmd.textA = b ? "true" : "false";
                            PushCommand(c, std::move(cmd));
                        }
                    } else if (m.canWrite && (m.kind == ValueKind::Int64 || m.kind == ValueKind::UInt64 ||
                                              m.kind == ValueKind::Double || m.kind == ValueKind::String ||
                                              m.kind == ValueKind::Enum || m.kind == ValueKind::Vec2 ||
                                              m.kind == ValueKind::Vec3 || m.kind == ValueKind::Vec4 ||
                                              m.kind == ValueKind::Quat || m.kind == ValueKind::Color ||
                                              m.kind == ValueKind::Rect || m.kind == ValueKind::Bounds ||
                                              m.kind == ValueKind::Mat4 || m.kind == ValueKind::Decimal ||
                                              m.kind == ValueKind::Pointer)) {
                        auto dit = tab.editDrafts.find(m.id);
                        const std::string& shownText = (dit != tab.editDrafts.end()) ? dit->second : m.editText;
                        char buf[256]{};
                        std::snprintf(buf, sizeof(buf), "%s", shownText.c_str());
                        if (HAS_UI(ui, set_next_item_width)) ui->set_next_item_width(ui->user, 160.f);
                        if (ui->input_text(ui->user, StringView("##me_" + rowId), buf, sizeof(buf), 0)) {
                            tab.editDrafts[m.id] = buf;
                        }
                        same();
                        if (Btn(ui, tr.Label("btn.set", "Set", "mset_" + rowId))) {
                            auto sit = tab.editDrafts.find(m.id);
                            const std::string valToWrite = (sit != tab.editDrafts.end()) ? sit->second : m.editText;
                            Command cmd{};
                            cmd.kind = CommandKind::WriteMember;
                            cmd.tabId = tab.tabId;
                            cmd.objId = tab.objId;
                            cmd.classPtr = tab.staticClassPtr;
                            cmd.member = m;
                            cmd.textA = valToWrite;
                            PushCommand(c, std::move(cmd));
                            tab.editDrafts.erase(m.id);
                        }
                        if (m.kind == ValueKind::Enum) {
                            auto eit = snap->enumCatalog.find(m.typeName);
                            if (eit != snap->enumCatalog.end() && !eit->second.options.empty()) {
                                same();
                                const bool openEnum = (tab.editingEnumMemberId == m.id);
                                if (SelBtn(ui, tr.Label("btn.enum", "Enum", "men_" + rowId), openEnum)) {
                                    tab.editingEnumMemberId = openEnum ? std::string{} : m.id;
                                    tab.enumFlagDraft = m.intVal;
                                }
                                if (tab.editingEnumMemberId == m.id) {
                                    const auto& einfo = eit->second;
                                    if (einfo.isFlags) {
                                        int colCount = 0;
                                        for (size_t oi = 0; oi < einfo.options.size() && oi < 32; ++oi) {
                                            const auto& opt = einfo.options[oi];
                                            if (colCount > 0 && (colCount % 3) != 0) same();
                                            int checked = (opt.value == 0)
                                                ? (tab.enumFlagDraft == 0 ? 1 : 0)
                                                : (((tab.enumFlagDraft & opt.value) == opt.value) ? 1 : 0);
                                            if (ui->checkbox(ui->user, StringView(opt.name + "##ef_" + rowId + "_" + std::to_string(oi)), &checked)) {
                                                if (opt.value == 0) {
                                                    if (checked) tab.enumFlagDraft = 0;
                                                } else if (checked) {
                                                    tab.enumFlagDraft |= opt.value;
                                                } else {
                                                    tab.enumFlagDraft &= ~opt.value;
                                                }
                                            }
                                            ++colCount;
                                        }
                                        if (Btn(ui, tr.Label("btn.apply", "Apply", "efa_" + rowId))) {
                                            Command cmd{};
                                            cmd.kind = CommandKind::WriteMember;
                                            cmd.tabId = tab.tabId;
                                            cmd.objId = tab.objId;
                                            cmd.classPtr = tab.staticClassPtr;
                                            cmd.member = m;
                                            cmd.textA = std::to_string(tab.enumFlagDraft);
                                            PushCommand(c, std::move(cmd));
                                            tab.editDrafts.erase(m.id);
                                            tab.editingEnumMemberId.clear();
                                        }
                                    } else {
                                        int colCount = 0;
                                        for (size_t oi = 0; oi < einfo.options.size() && oi < 32; ++oi) {
                                            const auto& opt = einfo.options[oi];
                                            if (colCount > 0 && (colCount % 4) != 0) same();
                                            const bool isCur = (m.intVal == opt.value);
                                            if (SelBtn(ui, opt.name + "(" + std::to_string(opt.value) + ")##eo_" + rowId + "_" + std::to_string(oi), isCur)) {
                                                Command cmd{};
                                                cmd.kind = CommandKind::WriteMember;
                                                cmd.tabId = tab.tabId;
                                                cmd.objId = tab.objId;
                                                cmd.classPtr = tab.staticClassPtr;
                                                cmd.member = m;
                                                cmd.textA = std::to_string(opt.value);
                                                PushCommand(c, std::move(cmd));
                                                tab.editDrafts.erase(m.id);
                                                tab.editingEnumMemberId.clear();
                                            }
                                            ++colCount;
                                        }
                                    }
                                }
                            }
                        }
                    } else if (m.refObjId != 0 || (m.canWrite && (m.kind == ValueKind::Null || m.kind == ValueKind::ObjectRef))) {
                        if (m.refObjId != 0) {
                            if (Btn(ui, m.displayValue + "##mref_" + rowId)) {
                                NavigateTabInPlace(c, tab, m.refObjId, 0, false, m.name);
                            }
                            same();
                            if (Btn(ui, tr.Label("btn.copy", "Copy", "mcp_" + rowId))) {
                                c.clipObjId = m.refObjId;
                                c.clipText = "#" + std::to_string(m.refObjId);
                                c.clipLabel = c.clipText + " " + m.displayValue;
                                CopyToClipboard(c.clipText);
                            }
                        } else {
                            TextLine(ui, m.displayValue);
                        }
                        if (m.canWrite) {
                            same();
                            const bool editingRef = (tab.editingRefMemberId == m.id);
                            if (SelBtn(ui, tr.Label("btn.edit", "Edit", "mrefe_" + rowId), editingRef)) {
                                tab.editingRefMemberId = editingRef ? std::string{} : m.id;
                                if (!editingRef) tab.editDrafts[m.id] = m.refObjId ? ("#" + std::to_string(m.refObjId)) : "null";
                            }
                            if (tab.editingRefMemberId == m.id) {
                                auto& draft = tab.editDrafts[m.id];
                                char buf[128]{};
                                std::snprintf(buf, sizeof(buf), "%s", draft.c_str());
                                if (HAS_UI(ui, set_next_item_width)) ui->set_next_item_width(ui->user, 120.f);
                                if (ui->input_text(ui->user, StringView("##mri_" + rowId), buf, sizeof(buf), 0)) {
                                    draft = buf;
                                }
                                same();
                                if (Btn(ui, tr.Label("btn.set", "Set", "mrs_" + rowId))) {
                                    Command cmd{};
                                    cmd.kind = CommandKind::WriteMember;
                                    cmd.tabId = tab.tabId;
                                    cmd.objId = tab.objId;
                                    cmd.classPtr = tab.staticClassPtr;
                                    cmd.member = m;
                                    cmd.textA = draft;
                                    PushCommand(c, std::move(cmd));
                                    tab.editingRefMemberId.clear();
                                }
                                if (!c.clipText.empty()) {
                                    same();
                                    if (Btn(ui, tr.Label("btn.paste", "Paste", "mrp_" + rowId))) {
                                        draft = c.clipText;
                                    }
                                }
                                same();
                                if (Btn(ui, tr.Label("btn.null", "Null", "mrn_" + rowId))) {
                                    Command cmd{};
                                    cmd.kind = CommandKind::WriteMember;
                                    cmd.tabId = tab.tabId;
                                    cmd.objId = tab.objId;
                                    cmd.classPtr = tab.staticClassPtr;
                                    cmd.member = m;
                                    cmd.textA = "null";
                                    PushCommand(c, std::move(cmd));
                                    tab.editingRefMemberId.clear();
                                }
                                int chipCount = 0;
                                for (size_t ti = 0; ti < c.tabs.size() && chipCount < 3; ++ti) {
                                    const auto& ot = c.tabs[ti];
                                    if (ot.isStatic || !ot.objId) continue;
                                    if (chipCount > 0) same();
                                    std::string cn = (ot.snap && !ot.snap->title.empty()) ? ot.snap->title : ("#" + std::to_string(ot.objId));
                                    if (cn.size() > 12) cn = cn.substr(0, 9) + "...";
                                    if (Btn(ui, "#" + std::to_string(ot.objId) + " " + cn + "##mrc_" + rowId + "_" + std::to_string(ti))) {
                                        draft = "#" + std::to_string(ot.objId);
                                    }
                                    ++chipCount;
                                }
                            }
                        }
                    } else {
                        TextOut(ui, m.displayValue);
                    }
                    if (m.hasBackup) {
                        same();
                        if (Btn(ui, tr.Label("btn.restore", "Restore", "mrst_" + rowId))) {
                            tab.editDrafts.erase(m.id);
                            Command cmd{};
                            cmd.kind = CommandKind::RestoreMember;
                            cmd.tabId = tab.tabId;
                            cmd.objId = tab.objId;
                            cmd.classPtr = tab.staticClassPtr;
                            cmd.member = m;
                            PushCommand(c, std::move(cmd));
                        }
                    }
                    if (hasChange) {
                        const std::array<std::string_view, 1> prevArgs{chgPrev};
                        TextOut(ui, tr.Format("view.changed_from", "Was: {0}", prevArgs));
                    }
                }
            }
        }
    } else if (tab.subTab == 1 && snap->isGameObject) {
        if (ChildScope child(ui, "##comp_list" + tSuffix); child) {
            if (TableScope tbl(ui, "##comp_tbl" + tSuffix, 3); tbl) {
                ui->table_next_row(ui->user);
                ui->table_next_column(ui->user); TextOut(ui, tr.Text("insp.enabled", "Enabled"));
                ui->table_next_column(ui->user); TextOut(ui, tr.Text("col.type", "Type"));
                ui->table_next_column(ui->user); TextOut(ui, tr.Text("col.actions", "Actions"));
                for (size_t i = 0; i < snap->components.size(); ++i) {
                    const auto& comp = snap->components[i];
                    ui->table_next_row(ui->user);
                    ui->table_next_column(ui->user);
                    if (comp.hasEnabled) {
                        int en = comp.enabled ? 1 : 0;
                        if (ui->checkbox(ui->user, StringView("##ce_" + std::to_string(i) + tSuffix), &en)) {
                            Command cmd{};
                            cmd.kind = CommandKind::SetComponentEnabled;
                            cmd.objId = comp.objId;
                            cmd.flagA = en != 0;
                            PushCommand(c, std::move(cmd));
                            // Refresh owner GameObject tab
                            Command ref{};
                            ref.kind = CommandKind::RefreshTab;
                            ref.tabId = tab.tabId;
                            ref.objId = tab.objId;
                            PushCommand(c, std::move(ref));
                        }
                    }
                    ui->table_next_column(ui->user); TextOut(ui, comp.typeName);
                    ui->table_next_column(ui->user);
                    if (Btn(ui, tr.Label("btn.inspect", "Inspect", "ci_" + std::to_string(i) + tSuffix))) {
                        NavigateTabInPlace(c, tab, comp.objId, 0, false, comp.typeName);
                    }
                }
            }
        }
    } else if (tab.subTab == 2) {
        if (ChildScope child(ui, "##child_list" + tSuffix); child) {
            for (size_t i = 0; i < snap->children.size(); ++i) {
                const auto& ch = snap->children[i];
                int act = ch.activeSelf ? 1 : 0;
                if (ui->checkbox(ui->user, StringView("##cha_" + std::to_string(i) + tSuffix), &act)) {
                    Command cmd{};
                    cmd.kind = CommandKind::SetGameObjectActive;
                    cmd.objId = ch.objId;
                    cmd.flagA = act != 0;
                    PushCommand(c, std::move(cmd));
                    Command ref{}; ref.kind = CommandKind::RefreshTab; ref.tabId = tab.tabId; ref.objId = tab.objId;
                    PushCommand(c, std::move(ref));
                }
                same();
                std::string lbl = ch.name;
                if (ch.childCount > 0) lbl += " [" + std::to_string(ch.childCount) + "]";
                lbl += "##cho_" + std::to_string(i) + tSuffix;
                if (Btn(ui, lbl)) {
                    NavigateTabInPlace(c, tab, ch.objId, 0, true, ch.name);
                }
            }
        }
    } else if (tab.subTab == 3) {
        auto shortType = [](std::string_view t) -> std::string {
            if (t == "System.Void") return "void";
            if (t == "System.Boolean") return "bool";
            if (t == "System.SByte") return "sbyte";
            if (t == "System.Byte") return "byte";
            if (t == "System.Int16") return "short";
            if (t == "System.UInt16") return "ushort";
            if (t == "System.Int32") return "int";
            if (t == "System.UInt32") return "uint";
            if (t == "System.Int64") return "long";
            if (t == "System.UInt64") return "ulong";
            if (t == "System.Single") return "float";
            if (t == "System.Double") return "double";
            if (t == "System.String") return "string";
            if (t == "System.Char") return "char";
            if (t == "System.Object") return "object";
            const size_t dot = t.rfind('.');
            if (dot != std::string_view::npos && dot + 1 < t.size()) return std::string(t.substr(dot + 1));
            return std::string(t);
        };
        auto defaultArg = [](std::string_view t, bool byRef) -> const char* {
            if (byRef) return "";
            if (t == "System.Boolean") return "false";
            if (t == "System.Int32" || t == "System.Int64" || t == "System.Int16" || t == "System.SByte" ||
                t == "System.UInt32" || t == "System.UInt64" || t == "System.UInt16" || t == "System.Byte" ||
                t == "System.Single" || t == "System.Double") return "0";
            if (t == "UnityEngine.LayerMask") return "-1";
            if (t == "UnityEngine.Vector2" || t == "UnityEngine.Vector2Int") return "0, 0";
            if (t == "UnityEngine.Vector3" || t == "UnityEngine.Vector3Int") return "0, 0, 0";
            if (t == "UnityEngine.Vector4") return "0, 0, 0, 0";
            if (t == "UnityEngine.Quaternion") return "0, 0, 0, 1";
            if (t == "UnityEngine.Color") return "1, 1, 1, 1";
            if (t == "UnityEngine.Color32") return "255, 255, 255, 255";
            if (t == "UnityEngine.Rect" || t == "UnityEngine.RectInt") return "0, 0, 100, 100";
            if (t == "UnityEngine.Bounds") return "0, 0, 0, 1, 1, 1";
            if (t == "UnityEngine.Matrix4x4") return "1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1";
            if (t == "System.Type") return "UnityEngine.Transform";
            if (t == "System.String") return "";
            return "null";
        };
        auto isRefLikeParam = [](std::string_view t) -> bool {
            if (t == "System.Boolean" || t == "System.String" || t == "System.Char" || t == "System.Type" ||
                t == "System.SByte" || t == "System.Byte" || t == "System.Int16" || t == "System.UInt16" ||
                t == "System.Int32" || t == "System.UInt32" || t == "System.Int64" || t == "System.UInt64" ||
                t == "System.Single" || t == "System.Double" || t == "UnityEngine.LayerMask" ||
                t == "UnityEngine.Vector2" || t == "UnityEngine.Vector3" || t == "UnityEngine.Vector4" ||
                t == "UnityEngine.Vector2Int" || t == "UnityEngine.Vector3Int" ||
                t == "UnityEngine.Quaternion" || t == "UnityEngine.Color" || t == "UnityEngine.Color32" ||
                t == "UnityEngine.Rect" || t == "UnityEngine.RectInt" || t == "UnityEngine.Bounds" ||
                t == "UnityEngine.Matrix4x4") return false;
            return true;
        };

        bool sDirty = false;
        if (HAS_UI(ui, set_next_item_width)) ui->set_next_item_width(ui->user, 180.f);
        ui->input_text(ui->user, StringView(tr.Label("hier.filter", "Filter", "mtf" + tSuffix)), tab.methodFilter, sizeof(tab.methodFilter), 0);
        same();
        if (ui->checkbox(ui->user, StringView(tr.Label("opt.inherited", "Inherited", "mti" + tSuffix)), &s.showInherited)) sDirty = true;
        same();
        if (ui->checkbox(ui->user, StringView(tr.Label("opt.static", "Static", "mts" + tSuffix)), &s.showStatic)) sDirty = true;
        same();
        if (ui->checkbox(ui->user, StringView(tr.Label("opt.special", "Special", "mtsp" + tSuffix)), &s.showSpecialMethods)) sDirty = true;
        same();
        ui->checkbox(ui->user, StringView(tr.Label("opt.zero_arg", "0-Arg", "mt0" + tSuffix)), &tab.methodZeroArgOnly);
        if (sDirty) {
            { std::scoped_lock lk(c.settingsMutex); c.settings = s; }
            QueueSaveSettings(c);
        }

        // Last invocation result banner (works for both 1-click 0-arg calls and parameterized calls)
        if (!snap->lastInvokeResult.empty()) {
            ui->separator(ui->user);
            std::string resHeader = tr.Text("meth.result", "Result") + ": ";
            if (!tab.lastInvokedLabel.empty()) resHeader += tab.lastInvokedLabel + " -> ";
            resHeader += snap->lastInvokeResult;
            TextOut(ui, resHeader);
            if (Btn(ui, tr.Label("btn.copy", "Copy", "mrcp" + tSuffix))) {
                if (snap->lastInvokeResultObjId) {
                    c.clipObjId = snap->lastInvokeResultObjId;
                    c.clipText = "#" + std::to_string(snap->lastInvokeResultObjId);
                    c.clipLabel = c.clipText + " " + snap->lastInvokeResultObjLabel;
                    CopyToClipboard(c.clipText);
                } else {
                    c.clipObjId = 0;
                    c.clipText = snap->lastInvokeResult;
                    c.clipLabel = snap->lastInvokeResult;
                    CopyToClipboard(snap->lastInvokeResult);
                }
            }
            if (snap->lastInvokeResultObjId) {
                same();
                if (Btn(ui, tr.Label("btn.inspect", "Inspect", "minvr" + tSuffix))) {
                    NavigateTabInPlace(c, tab, snap->lastInvokeResultObjId, 0, false, snap->lastInvokeResultObjLabel);
                }
                same();
                if (Btn(ui, tr.Label("gizmo.toggle", "Gizmo", "minvg" + tSuffix))) {
                    Command cmd{}; cmd.kind = CommandKind::SetGizmoTarget; cmd.objId = snap->lastInvokeResultObjId;
                    PushCommand(c, std::move(cmd));
                }
            }
        }

        // Selected method parameter invocation card
        const MethodEntry* activeMethod = nullptr;
        if (!tab.selectedMethodId.empty()) {
            for (const auto& m : snap->methods) {
                if (m.id == tab.selectedMethodId) { activeMethod = &m; break; }
            }
        }
        if (activeMethod) {
            ui->separator(ui->user);
            TextOut(ui, activeMethod->declaringType + "." + activeMethod->signature);
            if (Btn(ui, tr.Label("meth.copy_sig", "Copy Sig", "mcs_" + tSuffix))) {
                CopyToClipboard(activeMethod->declaringType + "." + activeMethod->signature);
            }
            same();
            if (Btn(ui, tr.Label("btn.close", "Close", "mcl_" + tSuffix))) {
                tab.selectedMethodId.clear();
                tab.selectedMethodPtr = 0;
            }

            if (activeMethod && !tab.selectedMethodId.empty()) {
                if (activeMethod->isGeneric && !activeMethod->genericParamNames.empty()) {
                    if (TableScope gtbl(ui, "##mgen_tbl" + tSuffix, 2); gtbl) {
                        ui->table_next_row(ui->user);
                        ui->table_next_column(ui->user); TextLine(ui, tr.Text("meth.generic", "Generic Type"));
                        ui->table_next_column(ui->user); TextLine(ui, tr.Text("col.type", "Type"));
                        for (size_t g = 0; g < activeMethod->genericParamNames.size() && g < 6; ++g) {
                            ui->table_next_row(ui->user);
                            ui->table_next_column(ui->user); TextLine(ui, "<" + activeMethod->genericParamNames[g] + ">");
                            ui->table_next_column(ui->user);
                            if (HAS_UI(ui, set_next_item_width)) ui->set_next_item_width(ui->user, -1.f);
                            ui->input_text(ui->user, StringView("##mg_" + std::to_string(g) + tSuffix),
                                           tab.genericArgBufs[g].data(), tab.genericArgBufs[g].size(), 0);
                        }
                    }
                }
                if (!activeMethod->params.empty()) {
                    if (TableScope ptbl(ui, "##mparam_tbl" + tSuffix, 2); ptbl) {
                        ui->table_next_row(ui->user);
                        ui->table_next_column(ui->user); TextLine(ui, tr.Text("col.type", "Type"));
                        ui->table_next_column(ui->user); TextLine(ui, tr.Text("col.value", "Value"));
                        for (size_t p = 0; p < activeMethod->params.size() && p < 10; ++p) {
                            const auto& pm = activeMethod->params[p];
                            ui->table_next_row(ui->user);
                            ui->table_next_column(ui->user);
                            std::string pLabel = "#" + std::to_string(p) + " ";
                            if (pm.isByRef) pLabel += (pm.isOut ? "out " : "ref ");
                            pLabel += shortType(pm.typeName);
                            if (!pm.name.empty()) pLabel += " " + pm.name;
                            if (pm.isOptional) pLabel += " [opt]";
                            TextLine(ui, pLabel);
                            ui->table_next_column(ui->user);
                            const std::string pId = "##mp_" + std::to_string(p) + tSuffix;
                            if (pm.typeName == "System.Boolean") {
                                int bv = (ToLowerAscii(tab.methodArgBufs[p].data()) == "true" ||
                                          std::strcmp(tab.methodArgBufs[p].data(), "1") == 0) ? 1 : 0;
                                if (ui->checkbox(ui->user, StringView(pId), &bv)) {
                                    std::snprintf(tab.methodArgBufs[p].data(), tab.methodArgBufs[p].size(), "%s", bv ? "true" : "false");
                                }
                            } else {
                                if (HAS_UI(ui, set_next_item_width)) ui->set_next_item_width(ui->user, !c.clipText.empty() ? -70.f : -1.f);
                                ui->input_text(ui->user, StringView(pId), tab.methodArgBufs[p].data(), tab.methodArgBufs[p].size(), 0);
                                if (!c.clipText.empty()) {
                                    same();
                                    if (Btn(ui, tr.Label("btn.paste", "Paste", "mpp_" + std::to_string(p) + tSuffix))) {
                                        std::snprintf(tab.methodArgBufs[p].data(), tab.methodArgBufs[p].size(), "%s", c.clipText.c_str());
                                    }
                                }
                                // Quick open-tab object handle chips for reference/struct parameters
                                if (isRefLikeParam(pm.typeName) && !c.tabs.empty()) {
                                    int chipCount = 0;
                                    for (size_t ti = 0; ti < c.tabs.size() && chipCount < 4; ++ti) {
                                        const auto& ot = c.tabs[ti];
                                        if (ot.isStatic || !ot.objId) continue;
                                        if (chipCount > 0) same();
                                        std::string chipName = (ot.snap && !ot.snap->title.empty()) ? ot.snap->title : ("#" + std::to_string(ot.objId));
                                        if (chipName.size() > 14) chipName = chipName.substr(0, 11) + "...";
                                        const std::string chipLbl = "#" + std::to_string(ot.objId) + " " + chipName + "##mpc_" + std::to_string(p) + "_" + std::to_string(ti) + tSuffix;
                                        if (Btn(ui, chipLbl)) {
                                            std::snprintf(tab.methodArgBufs[p].data(), tab.methodArgBufs[p].size(), "#%llu",
                                                          static_cast<unsigned long long>(ot.objId));
                                        }
                                        ++chipCount;
                                    }
                                }
                            }
                        }
                    }
                }
                if (activeMethod->canInvoke) {
                    if (SelBtn(ui, tr.Label("btn.invoke", "Invoke", "minv" + tSuffix), true)) {
                        Command cmd{};
                        cmd.kind = CommandKind::InvokeMethod;
                        cmd.tabId = tab.tabId;
                        cmd.objId = tab.objId;
                        cmd.classPtr = tab.staticClassPtr;
                        cmd.methodPtr = activeMethod->methodPtr;
                        cmd.methodMeta = *activeMethod;
                        for (size_t p = 0; p < activeMethod->params.size() && p < 10; ++p) {
                            cmd.invokeArgs.emplace_back(tab.methodArgBufs[p].data());
                        }
                        if (activeMethod->isGeneric) {
                            for (size_t g = 0; g < activeMethod->genericParamNames.size() && g < 6; ++g) {
                                if (tab.genericArgBufs[g][0] != '\0') cmd.genericArgs.emplace_back(tab.genericArgBufs[g].data());
                            }
                        }
                        tab.lastInvokedLabel = activeMethod->name;
                        PushCommand(c, std::move(cmd));
                    }
                } else {
                    TextLine(ui, tr.Text("meth.unsupported", "Unsupported signature (>10 args)"));
                }
            }
        }

        ui->separator(ui->user);
        if (ChildScope child(ui, "##meth_list" + tSuffix); child) {
            if (TableScope mtbl(ui, "##meth_tbl" + tSuffix, 4); mtbl) {
                ui->table_next_row(ui->user);
                ui->table_next_column(ui->user); TextLine(ui, tr.Text("meth.col_ret", "Return"));
                ui->table_next_column(ui->user); TextLine(ui, tr.Text("meth.col_sig", "Method"));
                ui->table_next_column(ui->user); TextLine(ui, tr.Text("meth.col_owner", "Declaring"));
                ui->table_next_column(ui->user); TextLine(ui, tr.Text("col.actions", "Actions"));

                for (size_t i = 0; i < snap->methods.size(); ++i) {
                    const auto& m = snap->methods[i];
                    if (m.isInherited && !s.showInherited) continue;
                    if (m.isStatic && !s.showStatic && !snap->isStaticClass && !m.isConstructor) continue;
                    if (m.isSpecial && !s.showSpecialMethods) continue;
                    if (tab.methodZeroArgOnly && (!m.params.empty() || m.isGeneric)) continue;
                    if (tab.methodFilter[0] != '\0' &&
                        !ContainsCaseInsensitive(m.signature, tab.methodFilter) &&
                        !ContainsCaseInsensitive(m.declaringType, tab.methodFilter)) continue;

                    std::string compactSig = m.isConstructor ? ("new " + shortType(m.declaringType)) : m.name;
                    if (m.isGeneric && !m.genericParamNames.empty()) {
                        compactSig += "<";
                        for (size_t g = 0; g < m.genericParamNames.size(); ++g) {
                            if (g > 0) compactSig += ",";
                            compactSig += m.genericParamNames[g];
                        }
                        compactSig += ">";
                    }
                    compactSig += "(";
                    for (size_t p = 0; p < m.params.size(); ++p) {
                        if (p > 0) compactSig += ", ";
                        if (m.params[p].isByRef) compactSig += (m.params[p].isOut ? "out " : "ref ");
                        compactSig += shortType(m.params[p].typeName);
                        if (!m.params[p].name.empty() && m.params[p].name.rfind("arg", 0) != 0) {
                            compactSig += " " + m.params[p].name;
                        }
                    }
                    compactSig += ")";

                    ui->table_next_row(ui->user);
                    ui->table_next_column(ui->user);
                    std::string prefix;
                    if (m.isConstructor) prefix = "[New] ";
                    else if (m.isIndexer) prefix = "[Idx] ";
                    else if (m.isStatic) prefix = "[S] ";
                    TextLine(ui, prefix + shortType(m.returnType));
                    ui->table_next_column(ui->user);
                    TextLine(ui, compactSig);
                    ui->table_next_column(ui->user);
                    TextLine(ui, shortType(m.declaringType));
                    ui->table_next_column(ui->user);

                    const std::string rowId = std::to_string(i) + tSuffix;
                    const bool isSel = (tab.selectedMethodId == m.id);
                    if (m.canInvoke && m.params.empty() && !m.isGeneric) {
                        if (Btn(ui, tr.Label("btn.invoke", "Invoke", "mq_" + rowId))) {
                            Command cmd{};
                            cmd.kind = CommandKind::InvokeMethod;
                            cmd.tabId = tab.tabId;
                            cmd.objId = tab.objId;
                            cmd.classPtr = tab.staticClassPtr;
                            cmd.methodPtr = m.methodPtr;
                            cmd.methodMeta = m;
                            tab.lastInvokedLabel = m.isConstructor ? ("new " + shortType(m.declaringType)) : m.name;
                            PushCommand(c, std::move(cmd));
                        }
                        same();
                        if (SelBtn(ui, "...##md_" + rowId, isSel)) {
                            tab.selectedMethodId = m.id;
                            tab.selectedMethodPtr = m.methodPtr;
                            for (auto& b : tab.methodArgBufs) b[0] = '\0';
                            for (auto& g : tab.genericArgBufs) g[0] = '\0';
                        }
                    } else {
                        if (SelBtn(ui, tr.Label("meth.params", "Params", "mm_" + rowId), isSel)) {
                            tab.selectedMethodId = m.id;
                            tab.selectedMethodPtr = m.methodPtr;
                            for (size_t p = 0; p < 10; ++p) {
                                if (p < m.params.size()) {
                                    const char* initVal = (m.params[p].isOptional && !m.params[p].defaultValue.empty())
                                        ? m.params[p].defaultValue.c_str()
                                        : defaultArg(m.params[p].typeName, m.params[p].isByRef);
                                    std::snprintf(tab.methodArgBufs[p].data(), tab.methodArgBufs[p].size(), "%s", initVal);
                                } else {
                                    tab.methodArgBufs[p][0] = '\0';
                                }
                            }
                            for (size_t g = 0; g < 6; ++g) {
                                if (m.isGeneric && g < m.genericParamNames.size()) {
                                    std::snprintf(tab.genericArgBufs[g].data(), tab.genericArgBufs[g].size(), "UnityEngine.Component");
                                } else {
                                    tab.genericArgBufs[g][0] = '\0';
                                }
                            }
                        }
                    }
                }
            }
        }
    } else if (tab.subTab == 4 && snap->isArrayLike) {
        auto requestPage = [&](size_t nextPage, bool continueCurrent = false) {
            tab.arrayPage = nextPage;
            tab.arrayEditDrafts.clear();
            tab.editingRefArrayIdx = -1;
            Command cmd{};
            cmd.kind = CommandKind::RefreshTab;
            cmd.tabId = tab.tabId;
            cmd.objId = tab.objId;
            cmd.page = nextPage;
            cmd.flagB = continueCurrent;
            PushCommand(c, std::move(cmd));
        };
        const std::string pageS = std::to_string(snap->arrayPage + 1);
        const std::string totalS = std::to_string(snap->arrayLength);
        const std::array<std::string_view, 2> pargs{pageS, totalS};
        TextLine(ui, tr.Format("search.summary", "Page {0} | Total: {1}", pargs));
        if (snap->arrayPage > 0) {
            same();
            if (Btn(ui, tr.Label("btn.prev", "Prev", "aprev" + tSuffix))) requestPage(snap->arrayPage - 1, false);
        }
        if (snap->arrayCanContinue) {
            same();
            if (Btn(ui, tr.Label("btn.continue_scan", "Continue", "acont" + tSuffix))) requestPage(snap->arrayPage, true);
        } else if (snap->arrayHasNextPage) {
            same();
            if (Btn(ui, tr.Label("btn.next", "Next", "anext" + tSuffix))) requestPage(snap->arrayPage + 1, false);
        }
        if (snap->modifiedMemberCount > 0) {
            same();
            const std::string modCntS = std::to_string(snap->modifiedMemberCount);
            const std::array<std::string_view, 1> rArgs{modCntS};
            if (Btn(ui, tr.Format("prop.restore_all", "Restore All ({0})", rArgs) + "###ara" + tSuffix)) {
                Command cmd{};
                cmd.kind = CommandKind::RestoreAllEdits;
                cmd.tabId = tab.tabId;
                cmd.objId = tab.objId;
                cmd.classPtr = tab.staticClassPtr;
                cmd.page = tab.arrayPage;
                PushCommand(c, std::move(cmd));
            }
        }
        if (snap->arrayInvalidated) {
            TextOut(ui, tr.Text("err.collection_invalidated", "Collection changed while paging; reload from page 1"));
            same();
            if (Btn(ui, tr.Label("btn.refresh", "Reload", "areld" + tSuffix))) requestPage(0, false);
        } else if (snap->lastErrorCode == InspectorErrorCode::CollectionUnverifiedSnapshot) {
            TextOut(ui, tr.Text("col.historical_readonly", "List verification spanned multiple frames; showing read-only snapshot"));
            same();
            if (Btn(ui, tr.Label("btn.refresh", "Reload", "areld" + tSuffix))) requestPage(snap->arrayPage, false);
        } else if (snap->arrayTruncated && !snap->arrayCanContinue && !snap->arrayHasNextPage) {
            TextOut(ui, tr.Text("col.truncated_limit", "Collection enumeration reached scan limit; trailing entries are not shown"));
        }
        ui->separator(ui->user);

        if (ChildScope child(ui, "##arr_list" + tSuffix); child) {
            const int cols = snap->isDictionary ? 3 : 2;
            if (TableScope atbl(ui, "##arr_tbl" + tSuffix, cols); atbl) {
                ui->table_next_row(ui->user);
                ui->table_next_column(ui->user); TextLine(ui, "#");
                if (snap->isDictionary) {
                    ui->table_next_column(ui->user); TextLine(ui, tr.Text("col.key", "Key"));
                }
                ui->table_next_column(ui->user); TextLine(ui, tr.Text("col.value", "Value"));
                for (size_t i = 0; i < snap->arrayElements.size(); ++i) {
                    const auto& ae = snap->arrayElements[i];
                    const std::string rowId = std::to_string(tab.tabId) + "_" + std::to_string(ae.index);
                    ui->table_next_row(ui->user);
                    ui->table_next_column(ui->user);
                    TextLine(ui, "[" + std::to_string(ae.index) + "]");
                    if (snap->isDictionary) {
                        ui->table_next_column(ui->user);
                        if (ae.keyIsNavigable && ae.keyRefObjId != 0) {
                            if (Btn(ui, ae.keyDisplay + "##aek_" + rowId)) {
                                NavigateTabInPlace(c, tab, ae.keyRefObjId, 0, false, ae.keyDisplay);
                            }
                        } else {
                            TextOut(ui, ae.keyDisplay);
                        }
                    }
                    ui->table_next_column(ui->user);

                    if (ae.canWrite && ae.refObjId == 0 && ae.kind != ValueKind::Null &&
                        (ae.kind == ValueKind::Bool || ae.kind == ValueKind::Int64 || ae.kind == ValueKind::UInt64 ||
                         ae.kind == ValueKind::Double || ae.kind == ValueKind::String || ae.kind == ValueKind::Enum ||
                         ae.kind == ValueKind::Vec2 || ae.kind == ValueKind::Vec3 || ae.kind == ValueKind::Vec4 ||
                         ae.kind == ValueKind::Quat || ae.kind == ValueKind::Color || ae.kind == ValueKind::Rect ||
                         ae.kind == ValueKind::Bounds || ae.kind == ValueKind::Mat4 || ae.kind == ValueKind::Decimal ||
                         ae.kind == ValueKind::Pointer)) {
                        auto& draft = tab.arrayEditDrafts[ae.index];
                        if (draft.empty() && !ae.editText.empty()) draft = ae.editText;
                        char buf[256]{};
                        std::snprintf(buf, sizeof(buf), "%s", draft.c_str());
                        if (HAS_UI(ui, set_next_item_width)) ui->set_next_item_width(ui->user, 175.f);
                        if (ui->input_text(ui->user, StringView("##aei_" + rowId), buf, sizeof(buf), 0)) {
                            draft = buf;
                        }
                        same();
                        if (Btn(ui, tr.Label("btn.set", "Set", "aes_" + rowId))) {
                            Command cmd{};
                            cmd.kind = CommandKind::WriteArrayElement;
                            cmd.tabId = tab.tabId;
                            cmd.objId = tab.objId;
                            cmd.sceneIndex = ae.index;
                            cmd.page = tab.arrayPage;
                            cmd.flagA = snap->isDictionary;
                            cmd.auxObjId = ae.keyRefObjId;
                            cmd.textA = draft;
                            cmd.textB = ae.keyEditText;
                            if (!snap->isDictionary) {
                                cmd.expectedElem.enabled = true;
                                cmd.expectedElem.expectNullRef = (ae.kind == ValueKind::Null);
                                cmd.expectedElem.hasExpectedValue = (ae.refObjId == 0 && ae.kind != ValueKind::Null);
                                cmd.expectedElem.expectedRefObjId = ae.refObjId;
                                cmd.expectedElem.expectedStringObjId = ae.valueObjId;
                                cmd.expectedElem.expectedEditText = ae.editText;
                                cmd.expectedElem.expectedListCount = snap->arrayLength;
                            }
                            PushCommand(c, std::move(cmd));
                            tab.arrayEditDrafts.erase(ae.index);
                        }
                    } else if (ae.refObjId != 0 || (ae.canWrite && ae.kind == ValueKind::Null)) {
                        if (ae.refObjId != 0) {
                            if (Btn(ui, ae.displayValue + "##ae_" + rowId)) {
                                NavigateTabInPlace(c, tab, ae.refObjId, 0, false, "[" + std::to_string(ae.index) + "]");
                            }
                            same();
                            if (Btn(ui, tr.Label("btn.copy", "Copy", "aecp_" + rowId))) {
                                c.clipObjId = ae.refObjId;
                                c.clipText = "#" + std::to_string(ae.refObjId);
                                c.clipLabel = c.clipText + " " + ae.displayValue;
                                CopyToClipboard(c.clipText);
                            }
                        } else {
                            TextLine(ui, ae.displayValue);
                        }
                        if (ae.canWrite) {
                            same();
                            const bool ed = (tab.editingRefArrayIdx == ae.index);
                            if (SelBtn(ui, tr.Label("btn.edit", "Edit", "aee_" + rowId), ed)) {
                                tab.editingRefArrayIdx = ed ? -1 : ae.index;
                                if (!ed) tab.arrayEditDrafts[ae.index] = ae.refObjId ? ("#" + std::to_string(ae.refObjId)) : "null";
                            }
                            if (tab.editingRefArrayIdx == ae.index) {
                                auto& draft = tab.arrayEditDrafts[ae.index];
                                char buf[128]{};
                                std::snprintf(buf, sizeof(buf), "%s", draft.c_str());
                                if (HAS_UI(ui, set_next_item_width)) ui->set_next_item_width(ui->user, 120.f);
                                if (ui->input_text(ui->user, StringView("##aeri_" + rowId), buf, sizeof(buf), 0)) draft = buf;
                                same();
                                if (Btn(ui, tr.Label("btn.set", "Set", "aers_" + rowId))) {
                                    Command cmd{};
                                    cmd.kind = CommandKind::WriteArrayElement;
                                    cmd.tabId = tab.tabId;
                                    cmd.objId = tab.objId;
                                    cmd.sceneIndex = ae.index;
                                    cmd.page = tab.arrayPage;
                                    cmd.flagA = snap->isDictionary;
                                    cmd.auxObjId = ae.keyRefObjId;
                                    cmd.textA = draft;
                                    cmd.textB = ae.keyEditText;
                                    if (!snap->isDictionary) {
                                        cmd.expectedElem.enabled = true;
                                        cmd.expectedElem.expectNullRef = (ae.kind == ValueKind::Null);
                                        cmd.expectedElem.hasExpectedValue = (ae.refObjId == 0 && ae.kind != ValueKind::Null);
                                        cmd.expectedElem.expectedRefObjId = ae.refObjId;
                                        cmd.expectedElem.expectedStringObjId = ae.valueObjId;
                                        cmd.expectedElem.expectedEditText = ae.editText;
                                        cmd.expectedElem.expectedListCount = snap->arrayLength;
                                    }
                                    PushCommand(c, std::move(cmd));
                                    tab.editingRefArrayIdx = -1;
                                }
                                if (!c.clipText.empty()) {
                                    same();
                                    if (Btn(ui, tr.Label("btn.paste", "Paste", "aerp_" + rowId))) {
                                        draft = c.clipText;
                                    }
                                }
                                same();
                                if (Btn(ui, tr.Label("btn.null", "Null", "aern_" + rowId))) {
                                    Command cmd{};
                                    cmd.kind = CommandKind::WriteArrayElement;
                                    cmd.tabId = tab.tabId;
                                    cmd.objId = tab.objId;
                                    cmd.sceneIndex = ae.index;
                                    cmd.page = tab.arrayPage;
                                    cmd.flagA = snap->isDictionary;
                                    cmd.auxObjId = ae.keyRefObjId;
                                    cmd.textA = "null";
                                    cmd.textB = ae.keyEditText;
                                    if (!snap->isDictionary) {
                                        cmd.expectedElem.enabled = true;
                                        cmd.expectedElem.expectNullRef = (ae.kind == ValueKind::Null);
                                        cmd.expectedElem.hasExpectedValue = (ae.refObjId == 0 && ae.kind != ValueKind::Null);
                                        cmd.expectedElem.expectedRefObjId = ae.refObjId;
                                        cmd.expectedElem.expectedStringObjId = ae.valueObjId;
                                        cmd.expectedElem.expectedEditText = ae.editText;
                                        cmd.expectedElem.expectedListCount = snap->arrayLength;
                                    }
                                    PushCommand(c, std::move(cmd));
                                    tab.editingRefArrayIdx = -1;
                                }
                            }
                        }
                    } else {
                        TextOut(ui, ae.displayValue);
                    }
                }
            }
        }
    }
}

// ---------- Plugin Lifecycle Callbacks ----------

CabbirdStatusV1 CABBIRD_CALL RunGameStopRestore(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    try {
        if (!raw || !api || api->struct_size < sizeof(CabbirdIl2CppApiV2)) {
            return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {}};
        }
        auto& c = *static_cast<Context*>(raw);
        if (c.runtime.TotalEditBackupCount() == 0) {
            return Ok();
        }
        if (!c.runtime.EnsureMeta(*api)) {
            return {CABBIRD_STATUS_V1_FAILED, 0, {}};
        }
        size_t restoredCount = 0;
        size_t failedLiveCount = 0;
        size_t skippedExternalCount = 0;
        std::string err;
        static_cast<void>(c.runtime.RestoreAllEdits(*api, 0, 0, restoredCount, err,
                                                    &failedLiveCount, &skippedExternalCount));
        if (restoredCount > 0 || skippedExternalCount > 0 || failedLiveCount > 0) {
            const uint32_t level = (failedLiveCount > 0 || skippedExternalCount > 0)
                ? CABBIRD_CORE_LOG_LEVEL_V1_WARNING
                : CABBIRD_CORE_LOG_LEVEL_V1_INFO;
            std::string summary = "stop restore summary: restored=" + std::to_string(restoredCount) +
                                  " skippedExternal=" + std::to_string(skippedExternalCount) +
                                  " failedLive=" + std::to_string(failedLiveCount);
            if (!err.empty()) summary += " detail=" + err;
            LogMsg(c, level, summary);
        }
        return failedLiveCount == 0 ? Ok() : CabbirdStatusV1{CABBIRD_STATUS_V1_FAILED, 0, {}};
    } catch (...) {
        return {CABBIRD_STATUS_V1_FAILED, 0, {}};
    }
}

CabbirdStatusV1 CABBIRD_CALL OnGameStopCleanup(void* raw) noexcept {
    try {
        if (!raw) return Ok();
        auto& c = *static_cast<Context*>(raw);
        c.running.store(false);
        if (!c.il2cpp || !c.il2cpp->with_runtime_v2) {
            return c.runtime.TotalEditBackupCount() == 0
                ? Ok()
                : CabbirdStatusV1{CABBIRD_STATUS_V1_FAILED, 0, {}};
        }
        return c.il2cpp->with_runtime_v2(c.il2cpp->user, RunGameStopRestore, &c);
    } catch (...) {
        return {CABBIRD_STATUS_V1_FAILED, 0, {}};
    }
}

CabbirdStatusV1 CABBIRD_CALL OnLoad(const CabbirdHostApiV1* host, void** outContext) noexcept {
    try {
        if (!host || !outContext) return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {}};
        auto ctx = std::make_unique<Context>(host);
        const Host h(host);

        ctx->core = h.Query<CabbirdCoreServiceV1>(CABBIRD_CORE_SERVICE_V1_ID, CABBIRD_CORE_SERVICE_V1_VERSION).get();
        ctx->ui = h.Query<CabbirdUiServiceV1>(CABBIRD_UI_SERVICE_V1_ID, CABBIRD_UI_SERVICE_V1_VERSION).get();
        ctx->windows = h.Query<CabbirdWindowServiceV1>(CABBIRD_WINDOW_SERVICE_V1_ID, CABBIRD_WINDOW_SERVICE_V1_VERSION).get();
        ctx->input = h.Query<CabbirdInputServiceV1>(CABBIRD_INPUT_SERVICE_V1_ID, CABBIRD_INPUT_SERVICE_V1_VERSION).get();
        ctx->config = h.Query<CabbirdConfigServiceV1>(CABBIRD_CONFIG_SERVICE_V1_ID, CABBIRD_CONFIG_SERVICE_V1_VERSION).get();
        ctx->il2cpp = h.Query<CabbirdIl2CppServiceV2>(CABBIRD_IL2CPP_SERVICE_V2_ID, CABBIRD_IL2CPP_SERVICE_V2_VERSION).get();
        ctx->player = h.Query<CabbirdUnityPlayerServiceV1>(CABBIRD_UNITY_PLAYER_SERVICE_V1_ID, CABBIRD_UNITY_PLAYER_SERVICE_V1_VERSION).get();
        ctx->playerTeleport = h.Query<CabbirdUnityPlayerTeleportServiceV1>(CABBIRD_UNITY_PLAYER_TELEPORT_SERVICE_V1_ID, CABBIRD_UNITY_PLAYER_TELEPORT_SERVICE_V1_VERSION).get();
        ctx->web = h.Query<CabbirdWebServiceV1>(CABBIRD_WEB_SERVICE_V1_ID, CABBIRD_WEB_SERVICE_V1_VERSION).get();
        ctx->gameLifecycle = h.Query<CabbirdGameLifecycleServiceV1>(CABBIRD_GAME_LIFECYCLE_SERVICE_V1_ID, CABBIRD_GAME_LIFECYCLE_SERVICE_V1_VERSION).get();

        if (!ctx->ui || !ctx->windows || !ctx->il2cpp || !ctx->il2cpp->with_runtime_v2 ||
            !ctx->gameLifecycle || !ctx->gameLifecycle->register_stop_cleanup ||
            !ctx->gameLifecycle->unregister_stop_cleanup) {
            return {CABBIRD_STATUS_V1_UNAVAILABLE, 0, {}};
        }

        if (ctx->config) {
            LoadSettings(*ctx);
            ctx->saves.Bind(host, ctx->config, kSchemaId, 1);
        }

        Settings s{};
        {
            std::scoped_lock lk(ctx->settingsMutex);
            s = ctx->settings;
        }
        ctx->pickUiMode = (s.pickUiMode != 0);
        ctx->hierActiveOnly = s.hierActiveOnly;
        ctx->searchActiveOnly = s.searchActiveOnly;
        ctx->hookMonitor.Bind(ctx->il2cpp);
        ctx->hookMonitor.SetIgnoreTick(s.hookIgnoreTick != 0);
        ctx->hookSnap = ctx->hookMonitor.BuildSnapshot();
        ctx->hookSnapPublishedRev = ctx->hookSnap->revision;
        const std::string title = ctx->text.Text("window.title", "Object Inspector");
        CabbirdWindowSpecV1 spec{sizeof(spec)};
        spec.id = StringView("cabbird.object-inspector.main");
        spec.title = StringView(title);
        spec.initial_width = s.windowWidth;
        spec.initial_height = s.windowHeight;
        spec.minimum_width = 520.f;
        spec.minimum_height = 380.f;
        spec.maximum_width = 8192.f;
        spec.maximum_height = 8192.f;
        spec.default_open = 0;
        if (!Succeeded(ctx->windows->register_window(ctx->windows->user, &spec, &ctx->windowHandle))) {
            return {CABBIRD_STATUS_V1_FAILED, 0, {}};
        }

        const auto cleanupStatus = ctx->gameLifecycle->register_stop_cleanup(
            ctx->gameLifecycle->user, OnGameStopCleanup, ctx.get(), &ctx->stopCleanupHandle);
        if (!Succeeded(cleanupStatus)) {
            if (ctx->windows->release_window && ctx->windowHandle.id != 0) {
                static_cast<void>(ctx->windows->release_window(ctx->windows->user, ctx->windowHandle));
                ctx->windowHandle = {};
            }
            return cleanupStatus;
        }

        RegisterMcp(*ctx);

        *outContext = ctx.release();
        return Ok();
    } catch (...) {
        return {CABBIRD_STATUS_V1_FAILED, 0, {}};
    }
}

CabbirdStatusV1 CABBIRD_CALL OnStart(void* raw) noexcept {
    try {
        if (!raw) return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {}};
        auto& c = *static_cast<Context*>(raw);
        if (c.stopCleanupHandle.id == 0 && c.gameLifecycle && c.gameLifecycle->register_stop_cleanup) {
            const auto st = c.gameLifecycle->register_stop_cleanup(
                c.gameLifecycle->user, OnGameStopCleanup, &c, &c.stopCleanupHandle);
            if (!Succeeded(st)) return st;
        }
        c.running.store(true);
        return Ok();
    } catch (...) {
        return {CABBIRD_STATUS_V1_FAILED, 0, {}};
    }
}

void CABBIRD_CALL OnUpdate(void* raw, double) noexcept {
    try {
        if (!raw) return;
        auto& c = *static_cast<Context*>(raw);
        if (!c.running.load() || !c.il2cpp || !c.il2cpp->with_runtime_v2) return;
        static_cast<void>(c.il2cpp->with_runtime_v2(c.il2cpp->user, RunGameTick, &c));
    } catch (...) {}
}

void CABBIRD_CALL OnDraw(void* raw, const CabbirdUiServiceV1* ui) noexcept {
    try {
        if (!raw) return;
        auto& c = *static_cast<Context*>(raw);
        if (!ui) ui = c.ui;
        if (!ui || !c.windows) return;

        Settings s{};
        {
            std::scoped_lock lk(c.settingsMutex);
            s = c.settings;
        }

        // Pull latest game snapshots
        std::shared_ptr<GizmoRenderSnapshot> gSnap;
        std::shared_ptr<PickSnapshot> pSnap;
        std::shared_ptr<PickSnapshot> hovSnap;
        std::vector<uint64_t> pendingPickUnpins;
        {
            std::scoped_lock lk(c.snapMutex);
            gSnap = c.gizmoSnap;
            pSnap = c.pickSnap;
            hovSnap = c.hoverPickSnap;
            for (uint64_t newTid : c.pendingNewTabIds) {
                auto targetIt = c.pendingTabTargets.find(newTid);
                if (targetIt == c.pendingTabTargets.end()) {
                    if (newTid != kPickSlotTabId) c.tabSnaps.erase(newTid);
                    continue;
                }
                const uint64_t objId = targetIt->second.first;
                const uintptr_t clsPtr = targetIt->second.second;
                c.pendingTabTargets.erase(targetIt);
                if (newTid == kPickSlotTabId) {
                    std::shared_ptr<InspectorTabSnapshot> pickSnapPtr;
                    if (auto snIt = c.tabSnaps.find(kPickSlotTabId); snIt != c.tabSnaps.end()) {
                        pickSnapPtr = snIt->second;
                    }
                    OpenTabUiState* pickTab = nullptr;
                    for (auto& existing : c.tabs) {
                        if (existing.isPickTab || existing.tabId == kPickSlotTabId) {
                            pickTab = &existing;
                            break;
                        }
                    }
                    if (pickTab) {
                        if (pickTab->isStatic || pickTab->objId != objId) {
                            auto oldCand = ResetPickTabForObject(*pickTab, objId, pickSnapPtr);
                            pendingPickUnpins.insert(pendingPickUnpins.end(), oldCand.begin(), oldCand.end());
                        } else if (pickSnapPtr) {
                            pickTab->snap = pickSnapPtr;
                            pickTab->tfBufInit = false;
                        }
                        c.activeView = MainView::Inspector;
                        c.activeTabId = pickTab->tabId;
                    } else {
                        OpenTabUiState t{};
                        t.tabId = kPickSlotTabId;
                        t.objId = objId;
                        t.isPickTab = true;
                        t.snap = pickSnapPtr;
                        const std::string initLbl = (t.snap && !t.snap->title.empty()) ? t.snap->title : ("#" + std::to_string(objId));
                        t.history.push_back({objId, 0, false, initLbl});
                        t.historyIndex = 0;
                        c.tabs.push_front(std::move(t));
                        c.activeView = MainView::Inspector;
                        c.activeTabId = kPickSlotTabId;
                    }
                    continue;
                }
                bool exists = false;
                for (auto& existing : c.tabs) {
                    if ((!existing.isStatic && existing.objId == objId && objId != 0) ||
                        (existing.isStatic && existing.staticClassPtr == clsPtr && clsPtr != 0)) {
                        auto snIt = c.tabSnaps.find(newTid);
                        if (snIt != c.tabSnaps.end()) {
                            existing.snap = snIt->second;
                            // M5/M6: keep existing tab's published snapshot in sync without invalidating iterator on rehash
                            if (existing.tabId != newTid) {
                                auto movedSnap = snIt->second;
                                c.tabSnaps.erase(newTid);
                                c.tabSnaps[existing.tabId] = std::move(movedSnap);
                            }
                            existing.tfBufInit = false;
                        }
                        c.activeView = MainView::Inspector;
                        c.activeTabId = existing.tabId;
                        exists = true;
                        break;
                    }
                }
                if (!exists) {
                    OpenTabUiState t{};
                    t.tabId = newTid;
                    t.objId = objId;
                    t.staticClassPtr = clsPtr;
                    t.isStatic = (clsPtr != 0 && objId == 0);
                    auto snIt = c.tabSnaps.find(newTid);
                    if (snIt != c.tabSnaps.end()) t.snap = snIt->second;
                    const std::string initLbl = (t.snap && !t.snap->title.empty()) ? t.snap->title : ("#" + std::to_string(objId));
                    t.history.push_back({objId, clsPtr, t.isStatic, initLbl});
                    t.historyIndex = 0;
                    c.tabs.push_back(std::move(t));
                    c.activeView = MainView::Inspector;
                    c.activeTabId = newTid;
                }
            }
            c.pendingNewTabIds.clear();
            c.pendingTabTargets.clear();
            for (auto& t : c.tabs) {
                auto snIt = c.tabSnaps.find(t.tabId);
                if (snIt != c.tabSnaps.end() && snIt->second && SnapshotMatchesTab(t, *snIt->second)) {
                    if (t.snap != snIt->second) {
                        t.snap = snIt->second;
                        if (!s.transformExpanded) t.tfBufInit = false;
                        if (t.snap && !t.snap->title.empty()) {
                            std::string navLbl = t.snap->title;
                            if (t.snap->isComponent && !t.snap->fullTypeName.empty()) {
                                const size_t dot = t.snap->fullTypeName.rfind('.');
                                navLbl = (dot != std::string::npos) ? t.snap->fullTypeName.substr(dot + 1) : t.snap->fullTypeName;
                            }
                            if (t.history.empty()) {
                                t.history.push_back({t.objId, t.staticClassPtr, t.isStatic, navLbl});
                                t.historyIndex = 0;
                            } else if (t.historyIndex < t.history.size()) {
                                t.history[t.historyIndex].label = navLbl;
                            }
                        }
                    }
                }
            }
        }
        UnpinUnusedObjects(c, pendingPickUnpins);

        auto publishTabSummaries = [&]() {
            std::vector<UiTabSummary> sums;
            sums.reserve(c.tabs.size());
            for (const auto& t : c.tabs) {
                const bool matched = t.snap && SnapshotMatchesTab(t, *t.snap);
                sums.push_back({
                    t.tabId, t.objId, t.isStatic, t.isPickTab,
                    (c.activeView == MainView::Inspector && c.activeTabId == t.tabId),
                    (matched ? t.snap->title : std::string{}),
                    (matched ? t.snap->fullTypeName : std::string{})
                });
            }
            std::scoped_lock lk(c.snapMutex);
            c.openTabSummaries = std::move(sums);
        };
        // M6: publish open tab summaries even when the main window is closed or collapsed
        publishTabSummaries();

        // Align camera viewport to overlay pixels 1:1
        GizmoRenderSnapshot alignedSnap = gSnap ? *gSnap : GizmoRenderSnapshot{};
        if (HAS_UI(ui, overlay_viewport_size)) {
            float vpW = 0.f, vpH = 0.f;
            ui->overlay_viewport_size(ui->user, &vpW, &vpH);
            if (std::isfinite(vpW) && std::isfinite(vpH) && vpW > 1.f && vpH > 1.f) {
                c.lastViewportW = vpW;
                c.lastViewportH = vpH;
                c.sharedViewportW.store(vpW);
                c.sharedViewportH.store(vpH);
                if (alignedSnap.camera.valid) {
                    alignedSnap.camera.viewportW = vpW;
                    alignedSnap.camera.viewportH = vpH;
                }
            }
        }

        // Build 3D gizmo geometry for current frame
        if (alignedSnap.camera.valid && alignedSnap.hasTarget) {
            c.currentGizmoFrame = BuildGizmoFrame(
                alignedSnap.camera, alignedSnap.pose, alignedSnap.anchor,
                s.showMove != 0, s.showRotate != 0, s.showScale != 0,
                s.localSpace != 0, alignedSnap.hasBounds ? &alignedSnap.boundsCorners : nullptr);
        } else {
            c.currentGizmoFrame = {};
        }

        // Viewport mouse/hotkey interaction
        CabbirdInputSnapshotV1 inputSnap{sizeof(inputSnap)};
        const bool hasInput = c.input && c.input->snapshot && Succeeded(c.input->snapshot(c.input->user, &inputSnap));
        const uint32_t uiFlags = ui->frame_state ? ui->frame_state(ui->user) : 0;
        const bool menuOwnsMouse = hasInput && (inputSnap.capture_flags & CABBIRD_INPUT_CAPTURE_V1_MOUSE) != 0;
        const bool overUi = (uiFlags & CABBIRD_UI_FRAME_V1_WANT_CAPTURE_MOUSE) != 0;
        const bool uiWantsKeyboard = (uiFlags & (CABBIRD_UI_FRAME_V1_WANT_CAPTURE_KEYBOARD | CABBIRD_UI_FRAME_V1_WANT_TEXT_INPUT)) != 0 ||
                                     (hasInput && (inputSnap.capture_flags & (CABBIRD_INPUT_CAPTURE_V1_KEYBOARD | CABBIRD_INPUT_CAPTURE_V1_TEXT)) != 0);
        const bool uiWantsTextInput = (uiFlags & CABBIRD_UI_FRAME_V1_WANT_TEXT_INPUT) != 0 ||
                                      (hasInput && (inputSnap.capture_flags & CABBIRD_INPUT_CAPTURE_V1_TEXT) != 0);
        if (hasInput) {
            HandleViewportInteraction(c, s, alignedSnap, inputSnap, menuOwnsMouse, overUi, uiWantsKeyboard, uiWantsTextInput);
        }

        // Render 3D gizmo + bounding box + hover pick overlay
        DrawGizmoAndBoundsOverlay(c, ui, s, alignedSnap, pSnap.get(), hovSnap.get());

        // Main window
        CabbirdWindowStateV1 winState{sizeof(winState)};
        if (!Succeeded(c.windows->state(c.windows->user, c.windowHandle, &winState)) || !winState.open) {
            return;
        }
        int32_t visible = 0;
        if (!Succeeded(c.windows->begin(c.windows->user, c.windowHandle, 0, &visible))) return;
        struct WinGuard {
            Context& ctx;
            ~WinGuard() {
                CabbirdWindowStateV1 st{sizeof(st)};
                if (Succeeded(ctx.windows->state(ctx.windows->user, ctx.windowHandle, &st)) &&
                    std::isfinite(st.width) && st.width >= 420.f && std::isfinite(st.height) && st.height >= 320.f) {
                    bool changed = false;
                    {
                        std::scoped_lock lk(ctx.settingsMutex);
                        if (std::fabs(ctx.settings.windowWidth - st.width) > 2.f ||
                            std::fabs(ctx.settings.windowHeight - st.height) > 2.f) {
                            ctx.settings.windowWidth = st.width;
                            ctx.settings.windowHeight = st.height;
                            changed = true;
                        }
                    }
                    if (changed) QueueSaveSettings(ctx);
                }
                static_cast<void>(ctx.windows->end(ctx.windows->user, ctx.windowHandle));
            }
        } winGuard{c};

        if (!visible) return;

        DrawTopToolbar(c, ui, s, alignedSnap);
        DrawMcpActionBar(c, ui);

        const auto& tr = c.text;
        auto same = [&]() { ui->same_line(ui->user, 0.f, -1.f); };

        // Row 2: Browse mode navigation bar
        if (SelBtn(ui, tr.Label("tab.hierarchy", "Hierarchy", "nav_h"), c.activeView == MainView::Hierarchy)) {
            const bool wasInHierarchy = (c.activeView == MainView::Hierarchy);
            c.activeView = MainView::Hierarchy;
            uint64_t focusId = alignedSnap.hasTarget ? alignedSnap.targetObjId : 0;
            for (const auto& t : c.tabs) {
                if (t.tabId == c.activeTabId && t.snap) {
                    if (t.snap->ownerGameObjectId) focusId = t.snap->ownerGameObjectId;
                    else if (t.snap->isGameObject) focusId = t.snap->objId;
                    break;
                }
            }
            if (!wasInHierarchy && focusId && focusId != c.hierLastAutoRevealedId) {
                RevealObjectInHierarchy(c, focusId, true);
            }
        }
        same();
        if (SelBtn(ui, tr.Label("tab.search", "Search", "nav_s"), c.activeView == MainView::Search)) {
            c.activeView = MainView::Search;
        }
        same();
        if (SelBtn(ui, tr.Label("tab.types", "Types", "nav_t"), c.activeView == MainView::Types)) {
            c.activeView = MainView::Types;
        }
        same();
        if (SelBtn(ui, tr.Label("tab.pick", "Pick", "nav_p"), c.activeView == MainView::Pick)) {
            c.activeView = MainView::Pick;
        }

        // Row 3: Dedicated open Inspector tabs bar (separate row!)
        if (!c.tabs.empty()) {
            ui->separator(ui->user);
            int closeIdx = -1;
            bool closeAll = false;
            for (size_t i = 0; i < c.tabs.size(); ++i) {
                if (i > 0) same();
                const auto& tab = c.tabs[i];
                std::string rawLabel = (tab.snap && !tab.snap->title.empty()) ? tab.snap->title : tr.Text("tab.inspector", "Inspector");
                if (rawLabel.size() > 22) rawLabel = rawLabel.substr(0, 19) + "...";
                std::string label = tab.isPickTab ? (tr.Text("pick.tab_prefix", "[Pick] ") + rawLabel) : rawLabel;
                label += "###otab_" + std::to_string(tab.tabId);
                const bool isAct = (c.activeView == MainView::Inspector && c.activeTabId == tab.tabId);
                if (SelBtn(ui, label, isAct)) {
                    c.activeView = MainView::Inspector;
                    c.activeTabId = tab.tabId;
                }
                same();
                if (Btn(ui, "x##otx_" + std::to_string(tab.tabId))) {
                    closeIdx = static_cast<int>(i);
                }
            }
            if (c.tabs.size() > 1) {
                same();
                if (Btn(ui, tr.Label("btn.close_all", "Close All", "ot_clall"))) {
                    closeAll = true;
                }
            }
            if (closeAll) {
                std::unordered_set<uint64_t> allCand;
                for (const auto& t : c.tabs) {
                    if (!t.isStatic && t.objId) allCand.insert(t.objId);
                    for (const auto& h : t.history) if (!h.isStatic && h.objId) allCand.insert(h.objId);
                }
                std::vector<uint64_t> closingTabs;
                closingTabs.reserve(c.tabs.size());
                for (const auto& t : c.tabs) closingTabs.push_back(t.tabId);
                c.tabs.clear();
                c.activeTabId = 0;
                if (c.activeView == MainView::Inspector) c.activeView = MainView::Hierarchy;
                std::vector<uint64_t> safeUnpins;
                for (uint64_t oid : allCand) {
                    if (!IsObjIdReferencedInUi(c, oid)) safeUnpins.push_back(oid);
                }
                for (size_t i = 0; i < closingTabs.size(); ++i) {
                    Command cmd{};
                    cmd.kind = CommandKind::CloseTab;
                    cmd.tabId = closingTabs[i];
                    if (i == 0) cmd.unpinIds = std::move(safeUnpins);
                    PushCommand(c, std::move(cmd));
                }
            } else if (closeIdx >= 0 && static_cast<size_t>(closeIdx) < c.tabs.size()) {
                const auto& closingTab = c.tabs[static_cast<size_t>(closeIdx)];
                const uint64_t closingId = closingTab.tabId;
                std::unordered_set<uint64_t> cand;
                if (!closingTab.isStatic && closingTab.objId) cand.insert(closingTab.objId);
                for (const auto& h : closingTab.history) if (!h.isStatic && h.objId) cand.insert(h.objId);
                Command cmd{};
                cmd.kind = CommandKind::CloseTab;
                cmd.tabId = closingId;
                for (uint64_t oid : cand) {
                    if (!IsObjIdReferencedInUi(c, oid, closingId)) cmd.unpinIds.push_back(oid);
                }
                PushCommand(c, std::move(cmd));
                c.tabs.erase(c.tabs.begin() + closeIdx);
                if (c.tabs.empty()) {
                    c.activeTabId = 0;
                    if (c.activeView == MainView::Inspector) c.activeView = MainView::Hierarchy;
                } else if (c.activeTabId == closingId) {
                    const size_t nextIdx = std::min(static_cast<size_t>(closeIdx), c.tabs.size() - 1);
                    c.activeTabId = c.tabs[nextIdx].tabId;
                }
            }
        }

        ui->separator(ui->user);

        // Active view body
        switch (c.activeView) {
            case MainView::Hierarchy:
                DrawHierarchyTab(c, ui, alignedSnap);
                break;
            case MainView::Search:
                DrawSearchTab(c, ui);
                break;
            case MainView::Types:
                DrawTypesTab(c, ui);
                break;
            case MainView::Pick:
                DrawPickTab(c, ui, s);
                break;
            case MainView::Inspector: {
                OpenTabUiState* activeTab = nullptr;
                for (auto& t : c.tabs) {
                    if (t.tabId == c.activeTabId) { activeTab = &t; break; }
                }
                if (!activeTab && !c.tabs.empty()) {
                    activeTab = &c.tabs.back();
                    c.activeTabId = activeTab->tabId;
                }
                if (activeTab) {
                    DrawInspectorTabBody(c, ui, s, *activeTab, alignedSnap);
                } else {
                    c.activeView = MainView::Hierarchy;
                    DrawHierarchyTab(c, ui, alignedSnap);
                }
                break;
            }
        }
        // Refresh published open tab summaries after any UI tab changes this frame
        publishTabSummaries();
    } catch (...) {}
}

CabbirdStatusV1 CABBIRD_CALL OnStop(void* raw, uint32_t) noexcept {
    try {
        if (!raw) return Ok();
        auto& c = *static_cast<Context*>(raw);
        c.running.store(false);
        c.liveRefreshInFlight.store(false);
        c.hoverPickInFlight.store(false);
        CancelPendingMcpCalls(c);
        c.saves.Flush();
        CabbirdStatusV1 stopResult = Ok();
        if (!c.hookMonitor.ReleaseAll(true)) {
            stopResult = {CABBIRD_STATUS_V1_FAILED, 0, {}};
        }
        c.hookSnapPublishedRev = 0;
        if (!c.runtime.ReleaseAllHandles(c.il2cpp) && Succeeded(stopResult)) {
            stopResult = {CABBIRD_STATUS_V1_FAILED, 0, {}};
        }
        if (c.stopCleanupHandle.id != 0 && c.gameLifecycle && c.gameLifecycle->unregister_stop_cleanup) {
            const auto st = c.gameLifecycle->unregister_stop_cleanup(c.gameLifecycle->user, c.stopCleanupHandle);
            if (Succeeded(st) || st.code == CABBIRD_STATUS_V1_NOT_FOUND) {
                c.stopCleanupHandle = {};
            } else if (Succeeded(stopResult)) {
                stopResult = st;
            }
        }
        c.gameGizmoTargetId = 0;
        {
            std::scoped_lock lk(c.gizmoWriteMutex);
            c.pendingGizmoWrite = {};
        }
        {
            std::scoped_lock lk(c.cmdMutex);
            c.cmdQueue.clear();
        }
        {
            std::scoped_lock lk(c.snapMutex);
            c.gizmoSnap = std::make_shared<GizmoRenderSnapshot>();
            c.hierarchySnap.reset();
            c.searchSnap.reset();
            c.typesSnap.reset();
            c.pickSnap.reset();
            c.hoverPickSnap.reset();
            c.mcpActions.clear();
            c.sharedBackupCount = 0;
            c.hookSnap = c.hookMonitor.BuildSnapshot();
            c.tabSnaps.clear();
            c.pendingNewTabIds.clear();
            c.pendingTabTargets.clear();
            c.openTabSummaries.clear();
        }
        c.tabs.clear();
        c.activeTabId = 0;
        c.pickActive = false;
        c.pickFrozen = false;
        c.pickFilter[0] = '\0';
        c.mcpHistoryOpen = false;
        c.hierExpanded.clear();
        c.hierSyncedRevision = 0;
        c.hierPinnedTargetObjId = 0;
        c.hierLastAutoRevealedId = 0;
        c.hierRequestedOnce = false;
        c.clipObjId = 0;
        c.clipText.clear();
        c.clipLabel.clear();
        c.tfUndoStack.clear();
        c.tfRedoStack.clear();
        c.gizmoDrag = {};
        c.gizmoDragMoved = false;
        return stopResult;
    } catch (...) {
        return {CABBIRD_STATUS_V1_FAILED, 0, {}};
    }
}

void CABBIRD_CALL OnUnload(void* raw) noexcept {
    try {
        if (!raw) return;
        std::unique_ptr<Context> c(static_cast<Context*>(raw));
        c->running.store(false);
        CancelPendingMcpCalls(*c);
        static_cast<void>(c->hookMonitor.ReleaseAll(true));
        c->hookMonitor.Unbind();
        static_cast<void>(c->runtime.ReleaseAllHandles(c->il2cpp));
        c->saves.Reset();
        if (c->stopCleanupHandle.id != 0 && c->gameLifecycle && c->gameLifecycle->unregister_stop_cleanup) {
            static_cast<void>(c->gameLifecycle->unregister_stop_cleanup(c->gameLifecycle->user, c->stopCleanupHandle));
            c->stopCleanupHandle = {};
        }
        if (c->web && c->web->unregister_application && c->webAppHandle.id != 0) {
            static_cast<void>(c->web->unregister_application(c->web->user, c->webAppHandle));
        }
        if (c->windows && c->windows->release_window && c->windowHandle.id != 0) {
            static_cast<void>(c->windows->release_window(c->windows->user, c->windowHandle));
        }
    } catch (...) {}
}

} // namespace

extern "C" CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(
    CabbirdPluginDescriptorV1* descriptor) noexcept {
    try {
        if (!descriptor || descriptor->struct_size < sizeof(CabbirdPluginDescriptorV1)) {
            return {CABBIRD_STATUS_V1_INVALID_ARGUMENT, 0, {}};
        }
        descriptor->api_major = CABBIRD_PLUGIN_API_V1_MAJOR;
        descriptor->api_minor = CABBIRD_PLUGIN_API_V1_MINOR;
        descriptor->id = cabbird::sdk::StringView("cabbird.object-inspector");
        descriptor->name = cabbird::sdk::StringView("Object Inspector");
        descriptor->author = cabbird::sdk::StringView("Cabbird");
        descriptor->version = cabbird::sdk::StringView("1.0.0");
        descriptor->on_load = OnLoad;
        descriptor->on_start = OnStart;
        descriptor->on_stop = OnStop;
        descriptor->on_unload = OnUnload;
        descriptor->on_update = OnUpdate;
        descriptor->on_draw = OnDraw;
        return cabbird::sdk::Ok();
    } catch (...) {
        return {CABBIRD_STATUS_V1_FAILED, 0, {}};
    }
}
