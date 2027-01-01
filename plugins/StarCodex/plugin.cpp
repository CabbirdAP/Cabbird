// 星临图志 (Star Codex): scans the in-game star codex for entries that still have
// star-bond rewards left, finds the previous evolution form in the player's
// warehouse, feeds exp fruits to reach the evolution level, then evolves it.
#include "cabbird/plugin_support/native_runtime.hpp"
#include "cabbird/plugin_support/spatial.hpp"
#include "cabbird/sdk/plugin.h"
#include "cabbird/sdk/cpp.hpp"
#include "cabbird/sdk/services/core.h"
#include "cabbird/sdk/services/ui.h"

#include "lua_bridge.hpp"
#include "embedded_lua.generated.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace cabbird::sdk;
using namespace cabbird::plugins;
namespace native = cabbird::plugins::native;

constexpr auto kVersion = "1.0.0";
constexpr std::array<int, 4> kFruitItems{402000, 402001, 402002, 402003};
constexpr auto kTick = std::chrono::milliseconds(250);
constexpr const char* kWorld = "Lens.Gameplay.Modules.Azur.AzurWorld";

struct Settings final {
    bool skipLocked{true};
    bool autoCloseEvo{true};
    bool operator==(const Settings&) const = default;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(Settings, skipLocked, autoCloseEvo)

Json SettingsSchema() {
    return ObjectSchema({
        {"skipLocked", {{"type", "boolean"}}},
        {"autoCloseEvo", {{"type", "boolean"}}},
    });
}

struct Context final {
    explicit Context(const CabbirdHostApiV1* host) : text(host) {}
    Localizer text;
    ConfigStore config;
    Settings settings;
    const CabbirdCoreServiceV1* core{};
    const CabbirdUiServiceV1* ui{};
    const CabbirdWindowServiceV1* windows{};
    const CabbirdIl2CppServiceV2* il2cpp{};
    CabbirdGenerationHandleV1 window{};

    std::atomic<bool> running{}, scanRequested{}, startRequested{}, stopRequested{}, openRequested{};
    std::chrono::steady_clock::time_point nextTick{};
    std::chrono::steady_clock::time_point startedAt{std::chrono::steady_clock::now()};

    starcodex::LuaBridge lua;
    bool luaInstalled{};
    bool luaRunning{};
    bool tickPending{true};
    std::string lastLuaError;
    std::string lastMirroredLog;
    double lastErrorLogAt{-100.0};
    bool bagLogged{};
    std::array<int, 4> lastBag{-1, -1, -1, -1};
    Settings lastPushedSettings{};
    bool settingsPushed{};

    std::mutex mutex;
    nlohmann::json snapshot = nlohmann::json::object();

    void Log(const std::string& message) const {
        if (core && core->log)
            core->log(core->user, CABBIRD_CORE_LOG_LEVEL_V1_INFO, StringView("StarCodex: " + message));
    }
    void LogError(const std::string& message) {
        if (core && core->log)
            core->log(core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, StringView("StarCodex: " + message));
    }
};

int BagCount(native::Runtime& r, int item) {
    auto* bag = r.Invoke(r.Method(kWorld, "get_BagMgr", "Azur.Gameplay.PlayerModule.BagManager", {}, true));
    if (!bag) return 0;
    std::int32_t id = item;
    return r.Value<std::int32_t>(r.Invoke(r.Method("Azur.Gameplay.PlayerModule.BagManager", "getItemNumByItemId",
        "System.Int32", {"System.Int32"}), bag, {&id}));
}

void StoreSnapshot(Context& c, const starcodex::LuaCallResult& result) {
    if (!result.ok) {
        if (!c.lastLuaError.empty() && c.lastLuaError == result.error) return;
        c.lastLuaError = result.error;
        c.LogError("Lua error: " + result.error);
        return;
    }
    c.lastLuaError.clear();
    auto parsed = nlohmann::json::parse(result.value, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) return;
    if (parsed.contains("running") && parsed["running"].is_boolean())
        c.luaRunning = parsed["running"].get<bool>();
    if (parsed.contains("logs") && parsed["logs"].is_array() && !parsed["logs"].empty()) {
        const auto& last = parsed["logs"].back();
        if (last.is_string()) {
            const auto line = last.get<std::string>();
            if (line != c.lastMirroredLog) {
                c.lastMirroredLog = line;
                c.Log(line);
            }
        }
    }
    {
        std::scoped_lock lock(c.mutex);
        c.snapshot = std::move(parsed);
    }
}

std::string JsonStr(const nlohmann::json& j, const char* key, const std::string& fallback = {}) {
    if (j.is_object()) {
        const auto it = j.find(key);
        if (it != j.end() && it->is_string()) return it->get<std::string>();
    }
    return fallback;
}

long long JsonInt(const nlohmann::json& j, const char* key, long long fallback = 0) {
    if (j.is_object()) {
        const auto it = j.find(key);
        if (it != j.end()) {
            if (it->is_number_integer()) return it->get<long long>();
            if (it->is_number_unsigned()) return static_cast<long long>(it->get<unsigned long long>());
            if (it->is_number_float()) return static_cast<long long>(it->get<double>());
        }
    }
    return fallback;
}

bool JsonBool(const nlohmann::json& j, const char* key, bool fallback = false) {
    if (j.is_object()) {
        const auto it = j.find(key);
        if (it != j.end() && it->is_boolean()) return it->get<bool>();
    }
    return fallback;
}

CabbirdStatusV1 CABBIRD_CALL GameWork(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
    if (!raw) return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    auto& c = *static_cast<Context*>(raw);
    if (!api || api->struct_size < sizeof(*api) || api->api_version != 2)
        return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
    try {
        native::Runtime r(*api);
        const auto now = std::chrono::duration<double>(std::chrono::steady_clock::now() - c.startedAt).count();
        if (!c.luaInstalled) {
            const std::string source(reinterpret_cast<const char*>(starcodex::kEmbeddedLua), starcodex::kEmbeddedLuaSize);
            const auto installed = c.lua.DoString(r.Api(), source, "star_codex");
            if (!installed.ok) {
                if (c.lastLuaError != installed.error) {
                    c.lastLuaError = installed.error;
                    c.LogError("install failed: " + installed.error);
                }
                return Ok();
            }
            c.luaInstalled = true;
            c.tickPending = true;
            c.Log("Lua module installed");
        }
        // Read exp-fruit stock every tick and hand it to the Lua state machine only on change.
        std::array<int, 4> bag{};
        try { for (std::size_t i = 0; i < bag.size(); ++i) bag[i] = std::max(0, BagCount(r, kFruitItems[i])); } catch (...) {}
        if (!c.bagLogged || bag != c.lastBag) {
            c.lastBag = bag;
            c.tickPending = true;
            char code[160];
            std::snprintf(code, sizeof(code), "return StarCodex.set_bag(%d,%d,%d,%d)", bag[0], bag[1], bag[2], bag[3]);
            static_cast<void>(c.lua.DoString(r.Api(), code, "star_codex_bag"));
        }
        Settings settings_now;
        {
            std::scoped_lock lock(c.mutex);
            settings_now = c.settings;
        }
        if (!c.settingsPushed || settings_now != c.lastPushedSettings) {
            c.settingsPushed = true;
            c.lastPushedSettings = settings_now;
            c.tickPending = true;
            char code[160];
            std::snprintf(code, sizeof(code), "return StarCodex.set_settings(%s,%s)",
                settings_now.skipLocked ? "true" : "false", settings_now.autoCloseEvo ? "true" : "false");
            static_cast<void>(c.lua.DoString(r.Api(), code, "star_codex_settings"));
        }
        if (c.openRequested.exchange(false)) {
            const auto res = c.lua.DoString(r.Api(), "return StarCodex.open_catalog()", "star_codex_open");
            if (!res.ok) c.LogError("open_catalog: " + res.error);
        }
        if (c.scanRequested.exchange(false)) {
            const auto res = c.lua.DoString(r.Api(), "return StarCodex.scan()", "star_codex_scan");
            StoreSnapshot(c, res);
            c.tickPending = true;
        }
        if (!c.bagLogged) {
            c.bagLogged = true;
            c.Log("exp fruit stock 100=" + std::to_string(bag[0]) + " 500=" + std::to_string(bag[1]) +
                " 2000=" + std::to_string(bag[2]) + " 5000=" + std::to_string(bag[3]));
        }
        if (c.startRequested.exchange(false)) {
            const auto res = c.lua.DoString(r.Api(), "return StarCodex.start()", "star_codex_start");
            StoreSnapshot(c, res);
            c.tickPending = true;
        }
        if (c.stopRequested.exchange(false)) {
            const auto res = c.lua.DoString(r.Api(), "return StarCodex.stop()", "star_codex_stop");
            StoreSnapshot(c, res);
            c.tickPending = true;
        }
        if (c.luaRunning || c.tickPending) {
            c.tickPending = false;
            char code[128];
            std::snprintf(code, sizeof(code), "return StarCodex.tick(%.3f)", now);
            const auto res = c.lua.DoString(r.Api(), code, "star_codex_tick");
            StoreSnapshot(c, res);
        }
        return Ok();
    } catch (const std::exception& e) {
        const auto now = std::chrono::duration<double>(std::chrono::steady_clock::now() - c.startedAt).count();
        if (now - c.lastErrorLogAt > 5.0) {
            c.lastErrorLogAt = now;
            c.LogError(std::string("tick error: ") + e.what());
        }
        return Ok();
    } catch (...) {
        return Ok();
    }
}

void CABBIRD_CALL Update(void* raw, double) noexcept {
    if (!raw) return;
    auto& c = *static_cast<Context*>(raw);
    if (!c.running.load() || !c.il2cpp || !c.il2cpp->with_runtime_v2) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < c.nextTick) return;
    c.nextTick = now + kTick;
    try { static_cast<void>(c.il2cpp->with_runtime_v2(c.il2cpp->user, GameWork, &c)); } catch (...) {}
}

void CABBIRD_CALL Draw(void* raw, const CabbirdUiServiceV1* ui) noexcept {
    if (!raw) return;
    auto& c = *static_cast<Context*>(raw);
    if (!ui || ui->struct_size < sizeof(*ui) || !c.windows || !c.window.id) return;
    try {
        std::int32_t visible{};
        if (!Succeeded(c.windows->begin(c.windows->user, c.window, 0, &visible))) return;
        struct End { Context& c; ~End() { static_cast<void>(c.windows->end(c.windows->user, c.window)); } } end{c};
        if (!visible) return;

        nlohmann::json snap;
        Settings settings_now;
        {
            std::scoped_lock lock(c.mutex);
            snap = c.snapshot;
            settings_now = c.settings;
        }
        const bool scanned = JsonBool(snap, "scanned", false);
        const bool running = JsonBool(snap, "running", false);

        const auto button = [&](const char* key, const char* fallback, bool enabled) {
            return ui->button_enabled(ui->user, StringView(c.text.Text(key, fallback)), 0, 0, enabled ? 1 : 0) != 0;
        };
        if (button("action.open_catalog", "打开星临图志", true)) c.openRequested.store(true);
        ui->same_line(ui->user, 0, -1);
        if (button("action.scan", "检索图鉴", !running)) c.scanRequested.store(true);
        ui->same_line(ui->user, 0, -1);
        if (button("action.start", "开始喂食", !running && scanned)) c.startRequested.store(true);
        ui->same_line(ui->user, 0, -1);
        if (button("action.stop", "停止", running)) c.stopRequested.store(true);

        if (scanned) {
            const std::string s0 = std::to_string(JsonInt(snap, "totalCatalog"));
            const std::string s1 = std::to_string(JsonInt(snap, "remainingCount"));
            const std::string s2 = std::to_string(JsonInt(snap, "runnableCount"));
            const std::string s3 = std::to_string(JsonInt(snap, "missingPrev"));
            const std::array<std::string_view, 4> args{s0, s1, s2, s3};
            ui->text(ui->user, StringView(c.text.Format("summary.scan",
                "图鉴 {0} 条 · 仍有星结奖励 {1} 条 · 可执行 {2} 条 · 仓库无上一形态 {3} 条", args)));
            const auto bag = snap.contains("bag") && snap["bag"].is_array() ? snap["bag"] : nlohmann::json::array();
            const auto bagN = [&](std::size_t i) -> std::string {
                return i < bag.size() && bag[i].is_number() ? std::to_string(bag[i].get<long long>()) : "0";
            };
            const std::array<std::string_view, 4> bargs{bagN(0), bagN(1), bagN(2), bagN(3)};
            ui->text(ui->user, StringView(c.text.Format("summary.bag",
                "经验果实：100×{0} / 500×{1} / 2000×{2} / 5000×{3}", bargs)));
            if (snap.contains("counters") && snap["counters"].is_object()) {
                const auto& ct = snap["counters"];
                const std::string ok = std::to_string(JsonInt(ct, "ok"));
                const std::string fail = std::to_string(JsonInt(ct, "fail"));
                const std::array<std::string_view, 2> cargs{ok, fail};
                ui->text(ui->user, StringView(c.text.Format("summary.counters", "本次执行：成功 {0} 条，失败 {1} 条", cargs)));
            }
        } else {
            ui->text(ui->user, StringView(c.text.Text("summary.empty", "尚未检索：进入游戏后点击「检索图鉴」")));
        }

        bool settings_changed = false;
        int skip_locked = settings_now.skipLocked ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.text.Text("settings.skip_locked", "跳过已锁定奇波")), &skip_locked)) {
            settings_now.skipLocked = skip_locked != 0;
            settings_changed = true;
        }
        ui->same_line(ui->user, 0, -1);
        int auto_close = settings_now.autoCloseEvo ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.text.Text("settings.auto_close_evo", "自动关闭进化结算页")), &auto_close)) {
            settings_now.autoCloseEvo = auto_close != 0;
            settings_changed = true;
        }
        if (settings_changed) {
            {
                std::scoped_lock lock(c.mutex);
                c.settings = settings_now;
            }
            c.config.Queue(Json(c.settings));
        }

        ui->separator(ui->user);

        if (scanned && snap.contains("entries") && snap["entries"].is_array() && !snap["entries"].empty()) {
            const auto& entries = snap["entries"];
            struct ChildEnd {
                const CabbirdUiServiceV1* ui;
                ~ChildEnd() { ui->end_child(ui->user); }
            };
            struct TableEnd {
                const CabbirdUiServiceV1* ui;
                ~TableEnd() { ui->end_table(ui->user); }
            };
            const bool entries_open = ui->begin_child(ui->user, StringView("star-codex-entries"), 0, 0, 0);
            ChildEnd entries_end{ui};
            if (entries_open) {
                if (ui->begin_table(ui->user, StringView("##star-codex-table"), 6,
                        CABBIRD_UI_TABLE_V1_SIZING_FIXED_FIT, 0, 0)) {
                    TableEnd table_end{ui};
                    const auto header = [&](const char* key, const char* fallback) {
                        ui->table_next_column(ui->user);
                        ui->text(ui->user, StringView(c.text.Text(key, fallback)));
                    };
                    ui->table_next_row(ui->user);
                    header("col.num", "图鉴");
                    header("col.name", "名称");
                    header("col.remaining", "剩余奖励");
                    header("col.prev", "上一形态");
                    header("col.pet", "仓库奇波");
                    header("col.status", "状态");
                    for (const auto& e : entries) {
                        ui->table_next_row(ui->user);
                        ui->table_next_column(ui->user);
                        ui->text(ui->user, StringView("NO." + JsonStr(e, "num", "?")));
                        ui->table_next_column(ui->user);
                        ui->text(ui->user, StringView(JsonStr(e, "name", "?")));
                        ui->table_next_column(ui->user);
                        const std::string rem = std::to_string(JsonInt(e, "remaining")) + " / " + std::to_string(JsonInt(e, "max"));
                        ui->text(ui->user, StringView(rem));
                        ui->table_next_column(ui->user);
                        std::string prev = "—";
                        if (JsonBool(e, "hasPrev", false)) {
                            prev = JsonStr(e, "prevName", "?") + " Lv." + std::to_string(JsonInt(e, "levelNeed"));
                        }
                        ui->text(ui->user, StringView(prev));
                        ui->table_next_column(ui->user);
                        std::string pet = "—";
                        if (JsonInt(e, "candidateCount") > 0) {
                            pet = "Lv." + std::to_string(JsonInt(e, "petLv"));
                            if (JsonBool(e, "petLocked", false)) pet += c.text.Text("col.pet_locked", "（锁定）");
                            const auto need = JsonInt(e, "needExp");
                            if (need > 0) {
                                const std::string need_text = std::to_string(need);
                                const std::array<std::string_view, 1> need_args{need_text};
                                pet += " " + c.text.Format("col.pet_need_exp", "需{0}经验", need_args);
                            }
                        } else if (JsonInt(e, "petCount") > 0) {
                            pet = c.text.Text("col.pet_unavailable", "无可用（锁定/打工/编队）");
                        } else if (JsonBool(e, "hasPrev", false)) {
                            pet = c.text.Text("col.pet_missing", "仓库没有");
                        }
                        ui->text(ui->user, StringView(pet));
                        ui->table_next_column(ui->user);
                        ui->text(ui->user, StringView(JsonStr(e, "status", "")));
                    }
                }
            }
        } else {
            ui->text(ui->user, StringView(c.text.Text("list.empty", "没有仍有星结奖励的图鉴条目")));
        }

        ui->separator(ui->user);
        ui->text(ui->user, StringView(c.text.Text("log.title", "执行日志")));
        if (snap.contains("logs") && snap["logs"].is_array()) {
            const auto& logs = snap["logs"];
            const auto total = static_cast<int>(logs.size());
            const int first = total > 12 ? total - 12 : 0;
            struct LogsEnd {
                const CabbirdUiServiceV1* ui;
                ~LogsEnd() { ui->end_child(ui->user); }
            };
            const bool logs_open = ui->begin_child(ui->user, StringView("star-codex-logs"), 0, 0, 0);
            LogsEnd logs_end{ui};
            if (logs_open) {
                for (int i = first; i < total; ++i) {
                    if (logs[static_cast<std::size_t>(i)].is_string())
                        ui->text(ui->user, StringView(logs[static_cast<std::size_t>(i)].get<std::string>()));
                }
            }
        }
    } catch (...) {}
}

CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output) return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        c->core = Query<CabbirdCoreServiceV1>(host, CABBIRD_CORE_SERVICE_V1_ID);
        c->ui = Query<CabbirdUiServiceV1>(host, CABBIRD_UI_SERVICE_V1_ID);
        c->windows = Query<CabbirdWindowServiceV1>(host, CABBIRD_WINDOW_SERVICE_V1_ID);
        const auto runtime = Host(host).Query<CabbirdIl2CppServiceV2>(CABBIRD_IL2CPP_SERVICE_V2_ID, 2);
        if (runtime && runtime->struct_size >= sizeof(CabbirdIl2CppServiceV2)) c->il2cpp = runtime.get();
        if (!c->core || !c->ui || !c->windows || !c->windows->register_window || !c->windows->release_window ||
            !c->windows->begin || !c->windows->end || !c->il2cpp || !c->il2cpp->with_runtime_v2 ||
            !c->ui->text || !c->ui->button_enabled || !c->ui->checkbox || !c->ui->same_line || !c->ui->separator ||
            !c->ui->begin_child || !c->ui->end_child || !c->ui->begin_table || !c->ui->table_next_row ||
            !c->ui->table_next_column || !c->ui->end_table)
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        const auto config_status = c->config.Bind(host, "star-codex-settings", SettingsSchema());
        if (!Succeeded(config_status)) return config_status;
        try {
            if (const auto value = c->config.Read()) {
                const auto saved = value->get<Settings>();
                c->settings = saved;
            }
        } catch (...) {}
        *output = c.release();
        return Ok();
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}

CabbirdStatusV1 CABBIRD_CALL Start(void* raw) noexcept {
    if (!raw) return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    auto& c = *static_cast<Context*>(raw);
    if (!c.windows || !c.windows->register_window) return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
    try {
        CabbirdWindowSpecV1 spec{};
        spec.struct_size = sizeof(spec);
        spec.id = StringView("star-codex");
        spec.title = StringView(c.text.Text("window.title", "星临图志"));
        spec.initial_width = 820;
        spec.initial_height = 640;
        spec.minimum_width = 600;
        spec.minimum_height = 360;
        spec.maximum_width = 8192;
        spec.maximum_height = 8192;
        spec.default_open = 1;
        const auto status = c.windows->register_window(c.windows->user, &spec, &c.window);
        if (Succeeded(status)) {
            c.startedAt = std::chrono::steady_clock::now();
            c.nextTick = c.startedAt;
            c.running.store(true);
            c.scanRequested.store(true);
        }
        return status;
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}

CabbirdStatusV1 CABBIRD_CALL Stop(void* raw, std::uint32_t) noexcept {
    if (!raw) return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    auto& c = *static_cast<Context*>(raw);
    try {
        c.running.store(false);
        const bool saved = c.config.Stop();
        if (c.window.id && c.windows && c.windows->release_window) {
            const auto status = c.windows->release_window(c.windows->user, c.window);
            if (Succeeded(status) || status.code == CABBIRD_STATUS_V1_NOT_FOUND) c.window = {};
            else return status;
        }
        return saved ? Ok() : Status(CABBIRD_STATUS_V1_FAILED);
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}

void CABBIRD_CALL Unload(void* raw) noexcept {
    if (!raw) return;
    try { delete static_cast<Context*>(raw); } catch (...) {}
}
}

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1* d) {
    if (!d || d->struct_size < sizeof(*d) || d->api_major != CABBIRD_PLUGIN_API_V1_MAJOR)
        return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *d = {sizeof(*d), CABBIRD_PLUGIN_API_V1_MAJOR, CABBIRD_PLUGIN_API_V1_MINOR,
        StringView("cabbird.star-codex"), StringView("星临图志"), StringView("Cabbird / subsharp"), StringView(kVersion),
        Load, Start, Stop, Unload, Update, Draw};
    return Ok();
}
