// PartsHide (Cabbird) - universal character accessory editor ported from AzurLua PartsHide 0.8.4.
// Original authors: AzurLua PartsHide contributors and horizon8964 (MIT); Cabbird/IL2CPP port for the Cabbird SDK.
#include "cabbird/plugin_support/automation.hpp"
#include "cabbird/sdk/services/game_lifecycle.h"

#include "editor_runtime.hpp"
#include "preview.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace {
using namespace cabbird::plugins;
using namespace cabbird::plugins::automation;
using cabbird::plugins::native::Object;
using cabbird::sdk::Localizer;
using cabbird::sdk::StringView;
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;

// ---------------------------------------------------------------------------
// Settings model
// ---------------------------------------------------------------------------
struct ProfileSettings {
    std::map<std::string, bool> groups;
};
struct Settings {
    std::map<std::string, ProfileSettings> profiles;
    bool uvIslands{false}; // true = also split fallback triangles by UV island
};

Json GroupsToJson(const std::map<std::string, bool>& groups) {
    Json out = Json::object();
    for (const auto& [key, value] : groups) out[key] = value;
    return out;
}
std::map<std::string, bool> GroupsFromJson(const Json& value) {
    std::map<std::string, bool> out;
    if (!value.is_object()) return out;
    for (auto it = value.begin(); it != value.end(); ++it)
        if (it.value().is_boolean()) out[it.key()] = it.value().get<bool>();
    return out;
}
Json ToJson(const Settings& s) {
    Json profiles = Json::object();
    for (const auto& [key, profile] : s.profiles)
        profiles[key] = Json{{"groups", GroupsToJson(profile.groups)}};
    return Json{{"profiles", profiles}, {"uvIslands", s.uvIslands}};
}
Settings FromJson(const Json& input) {
    Settings s;
    try {
        if (!input.is_object()) return s;
        s.uvIslands = input.value("uvIslands", false);
        const auto& profiles = input.value("profiles", Json::object());
        if (profiles.is_object()) {
            for (auto it = profiles.begin(); it != profiles.end(); ++it) {
                if (!it.value().is_object()) continue;
                ProfileSettings profile;
                profile.groups = GroupsFromJson(it.value().value("groups", Json::object()));
                s.profiles[it.key()] = std::move(profile);
            }
        }
    } catch (...) {}
    return s;
}
Json BuildSchema() {
    Json groups = {{"type", "object"}, {"additionalProperties", {{"type", "boolean"}}}};
    Json profile = {{"type", "object"},
                    {"properties", {{"groups", groups}}},
                    {"required", Json::array({"groups"})},
                    {"additionalProperties", false}};
    return {{"type", "object"},
            {"properties", {{"profiles", {{"type", "object"}, {"additionalProperties", profile}}},
                            {"uvIslands", {{"type", "boolean"}}}}},
            {"required", Json::array({"profiles"})},
            {"additionalProperties", false}};
}

// ---------------------------------------------------------------------------
// UI plumbing
// ---------------------------------------------------------------------------
template <class T> class UiMailbox {
    std::array<T, 3> slots_{};
    std::atomic<unsigned> middle_{1};
    unsigned back_{2}, front_{};
public:
    template <class Prepare> void Initialize(Prepare prepare) { for (auto& slot : slots_) prepare(slot); }
    T& Write() { return slots_[back_]; }
    void Publish() { back_ = middle_.exchange(back_ | 4, std::memory_order_acq_rel) & 3; }
    bool Receive() {
        if (!(middle_.load(std::memory_order_acquire) & 4)) return false;
        front_ = middle_.exchange(front_, std::memory_order_acq_rel) & 3;
        return true;
    }
    const T& Read() const { return slots_[front_]; }
};

enum class UiAction {
    None, ToggleEditor, Select, ToggleSelected, ResetEdits, SetFilter, ToggleUvIslands, Exit
};
struct UiOps {
    UiAction action{UiAction::None};
    std::string key;
    std::string text;
};
struct UiRow { std::string key, label; bool hidden{}; int category{1}; };
struct UiSnap {
    bool editor{}, modelReady{}, typing{};
    int groupCount{};
    std::vector<UiRow> rows;
    int filter{-1}; // -1 = all, 0/1/2 = category filter
    bool uvIslands{false};
    std::string selectedKey, selectedLabel;
    bool hasSelection{}, selectedHidden{};
    std::string message;
};

// ---------------------------------------------------------------------------
// Context
// ---------------------------------------------------------------------------
struct Context {
    explicit Context(const CabbirdHostApiV1* host) : text(host) {}
    Localizer text;
    ConfigStore config;
    Settings settings;
    native::Cache metadata;

    const CabbirdCoreServiceV1* core{};
    const CabbirdIl2CppServiceV2* il2cpp{};
    const CabbirdWindowServiceV1* windows{};
    const CabbirdGameLifecycleServiceV1* lifecycle{};
    CabbirdGenerationHandleV1 window{}, cleanup{};
    std::atomic_bool running{};
    std::atomic_bool wake{};
    std::atomic<int> windowCommand{}; // 1 = open, 2 = close
    std::atomic_bool editorActive{};

    // Game-side state.
    partshide::ModelState model;
    bool modelValid{};
    std::map<std::string, bool> cfg;
    Clock::time_point nextModelCheck{};
    bool snapDirty{true};

    struct EditorState {
        bool active{};
        int filter{-1}; // -1 = all, 0/1/2 = category filter
        std::string selected;
        std::string feedback;
        std::string message;
    } editor;
    partshide::GpuPreview preview;
    partshide::FrozenCharacter frozen;
    partshide::CursorState cursor;
    partshide::GameInputBlock inputBlock;

    // Render-thread scratch.
    int lastWindowOpen{-1};
    UiMailbox<UiOps> ops;
    UiMailbox<UiSnap> snap;
};

void Log(Context& c, std::uint32_t level, const std::string& message) {
    try {
        if (c.core && c.core->log) c.core->log(c.core->user, level, StringView(message));
    } catch (...) {}
}

void SaveSettings(Context& c) {
    if (!c.config.Queue(ToJson(c.settings))) Log(c, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, "PartsHide: settings could not be queued for save");
}

std::string FormatText(const Localizer& text, std::string_view key, std::string_view english,
                       std::initializer_list<std::string_view> args) {
    return text.Format(key, english, std::span<const std::string_view>(args.begin(), args.size()));
}

// ---------------------------------------------------------------------------
// Model resolution and config evaluation
// ---------------------------------------------------------------------------
Object* InvokeZeroArgGetter(partshide::Runtime& r, Object* object, const char* name) {
    if (!object) return nullptr;
    const auto& api = r.Api().v1;
    if (!api.il2cpp_class_get_methods || !api.il2cpp_method_get_name || !api.il2cpp_method_get_param_count) return nullptr;
    for (auto* owner = r.Api().v1.il2cpp_object_get_class(object); owner; owner = api.il2cpp_class_get_parent(owner)) {
        void* iterator = nullptr;
        while (const auto* method = api.il2cpp_class_get_methods(owner, &iterator)) {
            const char* actual = api.il2cpp_method_get_name(method);
            if (!actual || std::strcmp(actual, name) != 0 || api.il2cpp_method_get_param_count(method) != 0) continue;
            std::uint32_t implementation{};
            if (api.il2cpp_method_get_flags(method, &implementation) & 0x10U) continue;
            try { return r.Invoke(method, object, {}); } catch (...) { return nullptr; }
        }
    }
    return nullptr;
}

Object* ResolveModelRoot(partshide::Runtime& r) {
    try {
        auto* handle = partshide::CallStatic(r, "Lens.Gameplay.Modules.BigWorld.EntityManager", "get_ControllingHeroEntity",
                                             "Lens.Gameplay.Modules.BigWorld.EntityHandle");
        if (!handle) return nullptr;
        auto* entity = partshide::Call(r, handle, "get_entity", "Lens.Gameplay.Modules.BigWorld.Entity");
        if (!entity) return nullptr;
        // entity.model is a GameObject on some builds and a Transform/Component on others.
        if (auto* model = InvokeZeroArgGetter(r, entity, "get_model")) return model;
        if (auto* model = InvokeZeroArgGetter(r, entity, "get_Model")) return model;
        for (const char* type : {"UnityEngine.Transform", "UnityEngine.GameObject", "UnityEngine.Component"}) {
            if (r.TryField(r.Api().v1.il2cpp_object_get_class(entity), "model", type)) {
                auto* model = r.Ref(entity, "model", type);
                if (model) return model;
            }
        }
        return nullptr;
    } catch (...) {
        return nullptr;
    }
}

std::map<std::string, bool> EffectiveConfig(Context& c, const partshide::ModelState& ms, bool& workSaved) {
    std::map<std::string, bool> out;
    workSaved = false;
    const auto profileIt = c.settings.profiles.find(ms.profile);
    const ProfileSettings* profile = profileIt != c.settings.profiles.end() ? &profileIt->second : nullptr;
    if (profile) {
        workSaved = true;
        for (const auto& group : ms.groups) {
            auto it = profile->groups.find(group.key);
            if (it != profile->groups.end()) { out[group.key] = it->second; continue; }
            bool paired = false;
            if (auto pair = ms.pairs.find(group.key); pair != ms.pairs.end()) {
                for (const auto& child : pair->second) {
                    auto childIt = profile->groups.find(child);
                    if (childIt != profile->groups.end() && childIt->second) { paired = true; break; }
                }
            }
            out[group.key] = paired;
        }
        return out;
    }
    for (const auto& group : ms.groups) out[group.key] = false;
    return out;
}

void StoreWork(Context& c, const partshide::ModelState& ms, const std::map<std::string, bool>& cfg) {
    auto& profile = c.settings.profiles[ms.profile];
    profile.groups.clear();
    for (const auto& group : ms.groups) {
        auto it = cfg.find(group.key);
        profile.groups[group.key] = it != cfg.end() && it->second;
    }
    SaveSettings(c);
}

// ---------------------------------------------------------------------------
// Editor open/close helpers
// ---------------------------------------------------------------------------
void RefreshEditorPreview(Context& c, partshide::Runtime& r) {
    if (!c.editor.active) return;
    c.preview.Rebuild(r, c.model, c.cfg, c.editor.selected, c.editor.feedback);
}

void CloseEditor(partshide::Runtime& r, Context& c) {
    if (!c.editor.active) return;
    c.editor.active = false;
    try { c.frozen.Restore(r); } catch (...) {}
    try { c.inputBlock.Restore(r); } catch (...) {}
    try { c.cursor.Restore(r); } catch (...) {}
    if (c.preview.active) {
        try { c.preview.RestoreRenderers(r, c.model); } catch (...) {}
        try { c.preview.Dispose(r); } catch (...) {}
    }
    c.editor.selected.clear();
    c.editor.feedback.clear();
    c.windowCommand.store(2);
    c.editorActive.store(false);
    if (c.modelValid) {
        try { partshide::ApplyHiddenConfig(r, c.model, c.cfg); } catch (...) {}
    }
    c.snapDirty = true;
}

bool OpenEditor(partshide::Runtime& r, Context& c) {
    if (c.editor.active) return true;
    if (!c.modelValid) {
        c.editor.message = c.text.Text("message.no_model", "No editable character model is ready yet");
        return false;
    }
    std::string error;
    try {
        // Drop any hidden-state cut meshes first; the preview owns the original renderers while editing.
        for (auto& item : c.model.items) partshide::DestroyCut(r, item);
        c.cursor.Capture(r);
        c.cursor.Set(r, 0, true); // CursorLockMode.None, visible
        c.inputBlock.Capture(r);
        c.frozen.Capture(r, c.model);
        if (!c.preview.Build(r, c.model, error)) {
            c.frozen.Restore(r);
            c.inputBlock.Restore(r);
            c.cursor.Restore(r);
            c.editor.message = error;
            return false;
        }
        c.editor.active = true;
        c.editor.selected.clear();
        c.editor.feedback.clear();
        RefreshEditorPreview(c, r);
        c.editor.message = c.text.Text("message.select_hint", "Select a part in the list, then use the button to hide or show it");
        c.windowCommand.store(1);
        c.editorActive.store(true);
        c.snapDirty = true;
        return true;
    } catch (const std::exception& e) {
        try { if (c.preview.active) { c.preview.RestoreRenderers(r, c.model); c.preview.Dispose(r); } } catch (...) {}
        try { c.inputBlock.Restore(r); } catch (...) {}
        try { c.cursor.Restore(r); } catch (...) {}
        try { c.frozen.Restore(r); } catch (...) {}
        c.editor.active = false;
        c.editorActive.store(false);
        c.windowCommand.store(2);
        c.editor.message = e.what();
        c.snapDirty = true;
        return false;
    }
}

void SelectKey(partshide::Runtime& r, Context& c, const std::string& key) {
    c.editor.selected = key;
    c.editor.feedback.clear();
    c.editor.message = key.empty() ? c.text.Text("message.nothing_selected", "Nothing selected")
                                   : c.text.Text("message.selected", "Part selected");
    c.preview.Rebuild(r, c.model, c.cfg, c.editor.selected, c.editor.feedback);
    c.snapDirty = true;
}

void ToggleSelected(partshide::Runtime& r, Context& c) {
    if (!c.editor.active) return;
    if (c.editor.selected.empty()) {
        c.editor.message = c.text.Text("message.select_first", "Select a part first");
        c.snapDirty = true;
        return;
    }
    bool exists = false;
    for (const auto& group : c.model.groups) if (group.key == c.editor.selected) { exists = true; break; }
    if (!exists) {
        c.editor.message = c.text.Text("message.not_editable", "This part cannot be edited");
        c.snapDirty = true;
        return;
    }
    const bool next = !(c.cfg[c.editor.selected]);
    c.cfg[c.editor.selected] = next;
    c.editor.feedback = next ? "hidden" : "shown";
    StoreWork(c, c.model, c.cfg);
    RefreshEditorPreview(c, r);
    c.editor.message = next ? c.text.Text("message.hidden_saved", "Hidden (orange) and saved")
                            : c.text.Text("message.shown_saved", "Shown (green) and saved");
    c.snapDirty = true;
}

// ---------------------------------------------------------------------------
// UI snapshot
// ---------------------------------------------------------------------------
void PublishSnapshot(Context& c, const partshide::Runtime* runtimeForSelected) {
    (void)runtimeForSelected;
    UiSnap& snap = c.snap.Write();
    snap = UiSnap{};
    snap.editor = c.editor.active;
    snap.modelReady = c.modelValid;
    snap.groupCount = static_cast<int>(c.model.groups.size());
    snap.filter = c.editor.filter;
    snap.uvIslands = c.settings.uvIslands;
    if (c.editor.active) {
        snap.rows.reserve(c.model.groups.size());
        for (const auto& group : c.model.groups) {
            const auto found = c.cfg.find(group.key);
            snap.rows.push_back({group.key, group.display, found != c.cfg.end() && found->second, group.category});
        }
    }
    snap.hasSelection = !c.editor.selected.empty();
    snap.selectedKey = c.editor.selected;
    for (const auto& group : c.model.groups) {
        if (group.key == c.editor.selected) { snap.selectedLabel = group.display; break; }
    }
    if (!c.editor.selected.empty()) {
        auto it = c.cfg.find(c.editor.selected);
        snap.selectedHidden = it != c.cfg.end() && it->second;
    }
    snap.message = c.editor.message;
    c.snap.Publish();
    c.snapDirty = false;
}

// ---------------------------------------------------------------------------
// Game-domain model lifecycle
// ---------------------------------------------------------------------------
bool ModelStillMatches(partshide::Runtime& r, partshide::ModelState& ms, Object* root) {
    if (!ms.model || reinterpret_cast<std::uintptr_t>(root) != ms.modelAddr) return false;
    for (auto& item : ms.items) {
        auto* rr = item.rr.Get(r);
        if (!rr || !partshide::Alive(r, rr)) return false;
        auto* current = partshide::GetSharedMesh(r, rr);
        if (!current) return false;
        const auto address = reinterpret_cast<std::uintptr_t>(current);
        if (address != item.origAddr && address != item.cutAddr) return false;
    }
    return true;
}

void DropModel(partshide::Runtime& r, Context& c) {
    if (c.editor.active) CloseEditor(r, c);
    partshide::RestoreModel(r, c.model);
    c.modelValid = false;
    c.cfg.clear();
    c.snapDirty = true;
}

void EnsureModel(partshide::Runtime& r, Context& c) {
    auto* root = ResolveModelRoot(r);
    if (!root || !partshide::Alive(r, root)) {
        if (c.modelValid || static_cast<bool>(c.model.model)) DropModel(r, c);
        return;
    }
    if (c.modelValid && ModelStillMatches(r, c.model, root)) return;
    if (c.modelValid || static_cast<bool>(c.model.model)) DropModel(r, c);
    try {
        partshide::BuildModelState(r, root, c.model, c.settings.uvIslands);
        bool workSaved = false;
        c.cfg = EffectiveConfig(c, c.model, workSaved);
        c.modelValid = true;
        partshide::ApplyHiddenConfig(r, c.model, c.cfg);
        c.snapDirty = true;
    } catch (const std::exception& e) {
        Log(c, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, std::string("PartsHide: model grouping unavailable: ") + e.what());
        partshide::RestoreModel(r, c.model);
        c.modelValid = false;
        c.cfg.clear();
        c.snapDirty = true;
    }
}

void ReapplyIfReverted(partshide::Runtime& r, Context& c) {
    if (!c.modelValid || c.editor.active) return;
    bool need = false;
    for (auto& item : c.model.items) {
        auto* rr = item.rr.Get(r);
        if (!rr || !partshide::Alive(r, rr)) { need = true; break; }
        auto* current = partshide::GetSharedMesh(r, rr);
        const auto address = reinterpret_cast<std::uintptr_t>(current);
        const auto expected = item.cut ? item.cutAddr : item.origAddr;
        if (address != expected) { need = true; break; }
    }
    if (!need) return;
    try {
        if (!ModelStillMatches(r, c.model, ResolveModelRoot(r))) {
            EnsureModel(r, c);
            return;
        }
        partshide::ApplyHiddenConfig(r, c.model, c.cfg);
    } catch (...) {}
}

// ---------------------------------------------------------------------------
// Editor actions from the UI
// ---------------------------------------------------------------------------
void ApplyConfigChange(partshide::Runtime& r, Context& c) {
    if (c.editor.active) RefreshEditorPreview(c, r);
    else if (c.modelValid) {
        try { partshide::ApplyHiddenConfig(r, c.model, c.cfg); } catch (...) {}
    }
    c.snapDirty = true;
}

void HandleAction(partshide::Runtime& r, Context& c, const UiOps& op) {
    switch (op.action) {
        case UiAction::ToggleEditor:
            if (c.editor.active) CloseEditor(r, c);
            else OpenEditor(r, c);
            c.snapDirty = true;
            break;
        case UiAction::Exit:
            if (c.editor.active) CloseEditor(r, c);
            break;
        case UiAction::Select:
            if (c.editor.active) SelectKey(r, c, op.key);
            break;
        case UiAction::ToggleSelected:
            ToggleSelected(r, c);
            break;
        case UiAction::ResetEdits:
            if (c.editor.active && c.modelValid) {
                for (auto& [key, value] : c.cfg) value = false;
                StoreWork(c, c.model, c.cfg);
                c.editor.feedback.clear();
                ApplyConfigChange(r, c);
                c.editor.message = c.text.Text("message.reset", "All edits were reset");
                c.snapDirty = true;
            }
            break;
        case UiAction::SetFilter:
            if (c.editor.active) {
                try {
                    const int cat = std::stoi(op.key);
                    c.editor.filter = (cat >= 0 && cat <= 2 && c.editor.filter != cat) ? cat : -1;
                } catch (...) {}
                c.snapDirty = true;
            }
            break;
        case UiAction::ToggleUvIslands:
            if (c.editor.active) CloseEditor(r, c);
            c.settings.uvIslands = !c.settings.uvIslands;
            SaveSettings(c);
            DropModel(r, c);
            c.snapDirty = true;
            break;
        default:
            break;
    }
}

// ---------------------------------------------------------------------------
// Editor frame
// ---------------------------------------------------------------------------
void TickEditor(partshide::Runtime& r, Context& c) {
    if (!c.editor.active) return;
    auto* root = ResolveModelRoot(r);
    if (!root || reinterpret_cast<std::uintptr_t>(root) != c.model.modelAddr) {
        const auto message = c.text.Text("message.model_changed", "Character changed; editor closed");
        CloseEditor(r, c);
        c.editor.message = message;
        return;
    }
    try { c.frozen.Update(r); } catch (...) {}
    try { c.preview.Animate(r, c.model); } catch (...) {}
}

// ---------------------------------------------------------------------------
// Game callback
// ---------------------------------------------------------------------------
CabbirdStatusV1 CABBIRD_CALL GameWork(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        native::Require(api != nullptr, "Game runtime unavailable");
        partshide::Runtime r(*api, &c.metadata, c.il2cpp);

        if (c.ops.Receive()) {
            const UiOps op = c.ops.Read();
            HandleAction(r, c, op);
        }
        const auto now = Clock::now();
        if (now >= c.nextModelCheck) {
            c.nextModelCheck = now + std::chrono::milliseconds(250);
            if (c.editor.active) {
                // Editor ticks validate the model itself every frame.
            } else {
                EnsureModel(r, c);
            }
            if (!c.editor.active) ReapplyIfReverted(r, c);
        }
        if (c.editor.active) TickEditor(r, c);
        if (c.snapDirty) PublishSnapshot(c, &r);
        return Ok();
    } catch (const std::exception& e) {
        Log(c, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, std::string("PartsHide: update failed: ") + e.what());
        return Ok();
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

CabbirdStatusV1 CABBIRD_CALL CleanupRuntime(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        if (c.editor.active || c.modelValid || static_cast<bool>(c.model.model) || c.preview.active) {
            partshide::Runtime r(*api, &c.metadata, c.il2cpp);
            if (c.editor.active) CloseEditor(r, c);
            partshide::RestoreModel(r, c.model);
            if (c.preview.active) c.preview.Dispose(r);
            c.modelValid = false;
            c.cfg.clear();
        }
        return Ok();
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

void CABBIRD_CALL Update(void* raw, double dt) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        if (!c.running.load(std::memory_order_acquire)) return;
        const bool editor = c.editorActive.load(std::memory_order_acquire);
        const bool wake = c.wake.exchange(false, std::memory_order_acq_rel);
        const bool due = Clock::now() >= c.nextModelCheck;
        if (!editor && !wake && !due) return;
        static_cast<void>(c.il2cpp->with_runtime_v2(c.il2cpp->user, GameWork, &c));
    } catch (...) {}
}

void SendOp(Context& c, UiAction action, std::string key = {}, std::string text = {}) {
    auto& op = c.ops.Write();
    op.action = action;
    op.key = std::move(key);
    op.text = std::move(text);
    c.ops.Publish();
    c.wake.store(true, std::memory_order_release);
}

// ---------------------------------------------------------------------------
// Render callback
// ---------------------------------------------------------------------------
void CABBIRD_CALL Draw(void* raw, const CabbirdUiServiceV1* ui) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        if (!ui || !c.windows || !c.window.id) return;
        constexpr auto required = offsetof(CabbirdUiServiceV1, button_selected) + sizeof(ui->button_selected);
        if (ui->struct_size < required || !ui->text || !ui->text_wrapped || !ui->button_enabled || !ui->button_selected ||
            !ui->separator || !ui->same_line)
            return;
        const int command = c.windowCommand.exchange(0);
        if (command == 1) c.windows->set_open(c.windows->user, c.window, 1);
        else if (command == 2) c.windows->set_open(c.windows->user, c.window, 0);
        CabbirdWindowStateV1 state{sizeof(state)};
        if (Succeeded(c.windows->state(c.windows->user, c.window, &state))) {
            if (state.open == 0 && c.editorActive.load(std::memory_order_acquire) && c.lastWindowOpen == 1)
                SendOp(c, UiAction::Exit);
            c.lastWindowOpen = state.open;
        }
        c.snap.Receive();
        WindowFrame frame(c.windows, c.window);
        if (!frame) return;
        const UiSnap& snap = c.snap.Read();
        auto text = [&](std::string_view value) { if (!value.empty()) ui->text(ui->user, StringView(value)); };
        auto button = [&](const std::string& label, float width, bool enabled) {
            if (enabled) return ui->button_enabled(ui->user, StringView(label), width, 0.f, 1) != 0;
            return ui->button_enabled(ui->user, StringView(label), width, 0.f, 0) != 0;
        };
        auto selectedButton = [&](const std::string& label, float width, bool selected, bool enabled) {
            return ui->button_selected(ui->user, StringView(label), width, 0.f, selected ? 1 : 0, enabled ? 1 : 0) != 0;
        };
        auto sameLine = [&](float spacing) { ui->same_line(ui->user, 0.f, spacing); };
        auto separator = [&]() { ui->separator(ui->user); };

        if (!snap.editor) {
            if (!snap.modelReady) text(c.text.Text("status.no_model", "No editable character model is ready yet"));
            else text(FormatText(c.text, "status.ready", "Editable part groups on this model: {0}", {std::to_string(snap.groupCount)}));
            if (button(c.text.Text("action.enter", "Enter part editor") + "###enter-editor", 260.f, snap.modelReady))
                SendOp(c, UiAction::ToggleEditor);
            sameLine(8.f);
            const std::string uvLabel = (snap.uvIslands
                ? c.text.Text("uv.on", "Subdivide all parts: ON")
                : c.text.Text("uv.off", "Subdivide all parts: OFF")) + "###uv-toggle";
            if (selectedButton(uvLabel, 190.f, snap.uvIslands, true)) SendOp(c, UiAction::ToggleUvIslands);
            if (!snap.message.empty()) ui->text_wrapped(ui->user, StringView(snap.message));
            return;
        }

        // Selection header.
        std::string selectionLine;
        if (snap.hasSelection) {
            selectionLine = FormatText(c.text, "selected.line", "Selected: {0}", {snap.selectedLabel});
            selectionLine += " ";
            selectionLine += snap.selectedHidden ? c.text.Text("state.hidden", "[hidden]") : c.text.Text("state.shown", "[shown]");
        } else {
            selectionLine = c.text.Text("selected.none", "Nothing selected");
        }
        ui->text_wrapped(ui->user, StringView(selectionLine));
        if (button(c.text.Text("action.toggle", "Hide / show selected part") + "###toggle-selected", 230.f, snap.hasSelection))
            SendOp(c, UiAction::ToggleSelected);
        sameLine(8.f);
        if (button(c.text.Text("action.exit", "Exit editor") + "###exit-editor", 140.f, true)) SendOp(c, UiAction::Exit);
        if (button(c.text.Text("action.reset", "Reset all edits") + "###reset-edits", 230.f, true))
            SendOp(c, UiAction::ResetEdits);
        separator();

        // Category filter buttons: click to show only that part group, click again to show all.
        static const std::array<std::pair<const char*, const char*>, 3> categories{{
            {"category.head", "Head"},
            {"category.upper", "Upper body"},
            {"category.lower", "Lower body"},
        }};
        for (int cat = 0; cat < 3; ++cat) {
            if (cat) sameLine(6.f);
            const std::string label = c.text.Text(categories[static_cast<std::size_t>(cat)].first,
                                                   categories[static_cast<std::size_t>(cat)].second) + "###filter-" + std::to_string(cat);
            if (selectedButton(label, 108.f, snap.filter == cat, true))
                SendOp(c, UiAction::SetFilter, std::to_string(cat));
        }
        separator();

        if (snap.rows.empty()) text(c.text.Text("list.empty", "No editable accessories were recognized on this model"));
        for (int cat = 0; cat < 3; ++cat) {
            if (snap.filter >= 0 && snap.filter != cat) continue;
            bool any = false;
            for (const auto& row : snap.rows)
                if (row.category == cat) { any = true; break; }
            if (!any) continue;
            if (snap.filter < 0) {
                separator();
                ui->text(ui->user, StringView(c.text.Text(categories[static_cast<std::size_t>(cat)].first,
                                                          categories[static_cast<std::size_t>(cat)].second)));
            }
            for (const auto& row : snap.rows) {
                if (row.category != cat) continue;
                const std::string label = row.label + "###row-" + row.key;
                if (selectedButton(label, 340.f, row.key == snap.selectedKey, true)) SendOp(c, UiAction::Select, row.key);
            }
        }
        separator();
        if (!snap.message.empty()) ui->text_wrapped(ui->user, StringView(snap.message));
        const std::string hint = c.text.Text("hint.editor", "Select a part in the list and toggle it with the button above; reset restores every part");
        ui->text_wrapped(ui->user, StringView(hint));
        return;
    } catch (...) {
        return;
    }
}

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------
CabbirdStatusV1 CABBIRD_CALL Cleanup(void* raw) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        if (!c.il2cpp || !c.il2cpp->with_runtime_v2) return Ok();
        return c.il2cpp->with_runtime_v2(c.il2cpp->user, CleanupRuntime, &c);
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output) return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        c->core = Query<CabbirdCoreServiceV1>(host, CABBIRD_CORE_SERVICE_V1_ID);
        auto invocation = cabbird::sdk::Host(host).Query<CabbirdIl2CppServiceV2>(CABBIRD_IL2CPP_SERVICE_V2_ID, 2);
        c->il2cpp = invocation && invocation->struct_size >= sizeof(CabbirdIl2CppServiceV2) ? invocation.get() : nullptr;
        c->windows = Query<CabbirdWindowServiceV1>(host, CABBIRD_WINDOW_SERVICE_V1_ID);
        c->lifecycle = Query<CabbirdGameLifecycleServiceV1>(host, CABBIRD_GAME_LIFECYCLE_SERVICE_V1_ID);
        if (!c->core || !c->core->log || !c->il2cpp || !c->il2cpp->with_runtime_v2 || !c->il2cpp->release_handles ||
            !c->windows || !c->windows->register_window || !c->windows->release_window || !c->windows->set_open ||
            !c->windows->state || !c->windows->begin || !c->windows->end || !c->lifecycle ||
            !c->lifecycle->register_stop_cleanup || !c->lifecycle->unregister_stop_cleanup)
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        const auto bound = c->config.Bind(host, "parts-hide-settings", BuildSchema());
        if (!Succeeded(bound)) return bound;
        if (const auto saved = c->config.Read()) c->settings = FromJson(*saved);
        c->snap.Initialize([](UiSnap& snap) { snap = UiSnap{}; });
        c->ops.Initialize([](UiOps& ops) { ops = UiOps{}; });
        *output = c.release();
        return Ok();
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

CabbirdStatusV1 CABBIRD_CALL Start(void* raw) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        const auto title = c.text.Text("window.title", "Parts Hide");
        CabbirdWindowSpecV1 spec{sizeof(spec)};
        spec.id = StringView("parts-hide");
        spec.title = StringView(title);
        spec.initial_width = 420.f;
        spec.initial_height = 720.f;
        spec.minimum_width = 320.f;
        spec.minimum_height = 240.f;
        spec.maximum_width = 4096.f;
        spec.maximum_height = 4096.f;
        spec.default_open = 0;
        const auto status = c.windows->register_window(c.windows->user, &spec, &c.window);
        if (!Succeeded(status)) return status;
        const auto cleanup = c.lifecycle->register_stop_cleanup(c.lifecycle->user, Cleanup, &c, &c.cleanup);
        if (!Succeeded(cleanup)) {
            c.windows->release_window(c.windows->user, c.window);
            c.window = {};
            return cleanup;
        }
        c.running.store(true, std::memory_order_release);
        c.nextModelCheck = Clock::now();
        return Ok();
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

CabbirdStatusV1 CABBIRD_CALL Stop(void* raw, std::uint32_t) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        c.running.store(false, std::memory_order_release);
        if (c.cleanup.id) {
            const auto status = c.lifecycle->unregister_stop_cleanup(c.lifecycle->user, c.cleanup);
            if (!Succeeded(status) && status.code != CABBIRD_STATUS_V1_NOT_FOUND) return status;
            c.cleanup = {};
        }
        const bool saved = c.config.Stop();
        if (c.window.id) {
            const auto status = c.windows->release_window(c.windows->user, c.window);
            if (!Succeeded(status) && status.code != CABBIRD_STATUS_V1_NOT_FOUND) return status;
            c.window = {};
        }
        return saved ? Ok() : Status(CABBIRD_STATUS_V1_FAILED);
    } catch (...) {
        return Status(CABBIRD_STATUS_V1_FAILED);
    }
}

void CABBIRD_CALL Unload(void* raw) noexcept {
    try { delete static_cast<Context*>(raw); } catch (...) {}
}

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1* descriptor) noexcept {
    if (!descriptor || descriptor->struct_size < sizeof(*descriptor) || descriptor->api_major != CABBIRD_PLUGIN_API_V1_MAJOR)
        return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *descriptor = {sizeof(*descriptor), CABBIRD_PLUGIN_API_V1_MAJOR, CABBIRD_PLUGIN_API_V1_MINOR,
                   StringView("cabbird.parts-hide"), StringView("Parts Hide"), StringView("Nemophila (port of AzurLua PartsHide)"),
                   StringView("1.1.0"), Load, Start, Stop, Unload, Update, Draw};
    return Ok();
}
} // namespace
