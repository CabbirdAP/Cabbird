#include "cabbird/plugin_support/lua.hpp"
#include "cabbird/sdk/services/game_lifecycle.h"
#include "cabbird/plugin_support/automation.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <unordered_set>
#include <vector>

namespace {
using namespace cabbird::sdk;
using namespace cabbird::plugins;
using cabbird::plugins::automation::WindowFrame;
using Clock = std::chrono::steady_clock;

constexpr std::size_t kMaximumModule = 256 * 1024;
constexpr auto kInstallRetry = std::chrono::seconds(5);

struct Settings {
    bool enabled{}, bossOnly{}, verbose{false};
    float triggerRange{12};
    bool operator==(const Settings&) const = default;
};
struct Context {
    std::string pluginDir;
    std::vector<std::pair<std::string, std::string>> preloadedFiles;
    std::atomic_uint64_t resetSeq{};
    std::uint64_t appliedReset{};
    explicit Context(const CabbirdHostApiV1* host) : text(host) {}
    Localizer text;
    ConfigStore config;
    const CabbirdCoreServiceV1* core{};
    const CabbirdIl2CppServiceV1* il2cpp{};
    const CabbirdWindowServiceV1* windows{};
    const CabbirdUiServiceV1* ui{};
    const CabbirdGameLifecycleServiceV1* lifecycle{};
    CabbirdGenerationHandleV1 window{};
    CabbirdGenerationHandleV1 cleanup{};
    std::string module;
    LuaBridge lua;
    bool installed{};
    bool loaded{};
    bool ticked{};
    bool configured{};
    Settings sent;
    Clock::time_point retryInstall{};
    std::string lastFailure;
    std::atomic_bool running{};
    std::atomic_bool failed{};
    std::mutex mutex;
    Settings settings;
    std::string status;
};

void Log(Context& c, std::uint32_t level, std::string_view message) noexcept {
    try {
        if (c.core && c.core->log)
            c.core->log(c.core->user, level, StringView(std::string("ChiyoTeamAuto: ").append(message)));
    } catch (...) {}
}

constexpr std::string_view kTickFresh =
    "local m = rawget(_G, \"CabbirdChiyoTeamAuto\") if not m then return \"missing\" end return m.tick(true)";
constexpr std::string_view kTick =
    "local m = rawget(_G, \"CabbirdChiyoTeamAuto\") if not m then return \"missing\" end return m.tick(false)";


Json Encode(const Settings& s) {
    return Json{{"enabled", s.enabled},
        {"bossOnly", s.bossOnly},
        {"verbose", s.verbose},
        {"triggerRange", s.triggerRange}};
}

std::string LuaString(std::string_view s) {
    std::string out = "\"";
    for (unsigned char ch : s) {
        switch (ch) {
        case '\\': out += "\\\\"; break;
        case '"': out += "\\\""; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (ch >= 32 && ch < 127) out += static_cast<char>(ch);
            else {
                out += '\\';
                out += static_cast<char>('0' + ch / 100);
                out += static_cast<char>('0' + ch / 10 % 10);
                out += static_cast<char>('0' + ch % 10);
            }
        }
    }
    return out + '"';
}

void LoadPlans(Context& c, const std::filesystem::path& dir) {
    auto read = [&](const std::string& key) {
        const auto utf8 = std::u8string_view(reinterpret_cast<const char8_t*>(key.data()), key.size());
        std::ifstream input(dir / std::filesystem::path(utf8), std::ios::binary);
        if (!input) return false;
        // Preserve one byte past the Lua size limit so oversized plans are rejected.
        std::string text(65537, '\0');
        input.read(text.data(), static_cast<std::streamsize>(text.size()));
        text.resize(static_cast<std::size_t>(input.gcount()));
        c.preloadedFiles.emplace_back(key, std::move(text));
        return true;
    };
    read("rotation_plan.json");
    read("generic_rotation_plan.json");
    if (!read("assets/plans/manifest.json") && !read("plans/manifest.json")) return;
    const auto manifest = Json::parse(c.preloadedFiles.back().second, nullptr, false);
    if (!manifest.contains("plans") || !manifest["plans"].is_array()) return;
    std::unordered_set<std::string> seen;
    for (const auto& entry : manifest["plans"]) {
        if (!entry.is_string()) continue;
        const auto name = entry.get<std::string>();
        if (name.empty() || name.size() > 255 || name == "manifest.json" || !name.ends_with(".json") ||
            name.find("..") != std::string::npos || name.find_first_of("/\\:") != std::string::npos ||
            name.find('\0') != std::string::npos || !seen.insert(name).second) continue;
        if (!read("assets/plans/" + name)) read("plans/" + name);
    }
}

std::string PreloadChunk(const Context& c) {
    std::string code = "return CabbirdChiyoTeamAuto.preload({";
    for (const auto& [key, text] : c.preloadedFiles)
        code += "[" + LuaString(key) + "]=" + LuaString(text) + ",";
    return code + "}, true)";
}

std::string ConfigureChunk(const Settings& s, const std::string& pluginDir) {
    auto boolean = [](bool b) { return b ? "true" : "false"; };
    char range[64];
    const auto result = std::to_chars(range, range + sizeof(range), std::isfinite(s.triggerRange) ? s.triggerRange : 12.f);
    std::string code = "return CabbirdChiyoTeamAuto.configure({enabled=";
    code += boolean(s.enabled);
    code += ",bossOnly=";
    code += boolean(s.bossOnly);
    code += ",verbose=";
    code += boolean(s.verbose);
    return code + ",triggerRange=" + std::string(range, result.ptr) + ",pluginDir=" + LuaString(pluginDir) + "})";
}

void Fail(Context& c, std::string message, bool visible) {
    if (message != c.lastFailure) Log(c, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, message);
    c.lastFailure = std::move(message);
    if (visible) c.failed.store(true);
}

void Forward(Context& c, std::string_view lines) {
    while (!lines.empty()) {
        const auto end = lines.find('\n');
        if (const auto line = lines.substr(0, end); line.size() > 1) {
            const auto level = line.front() == 'W' ? CABBIRD_CORE_LOG_LEVEL_V1_WARNING
                : line.front() == 'T'              ? CABBIRD_CORE_LOG_LEVEL_V1_TRACE
                                                   : CABBIRD_CORE_LOG_LEVEL_V1_INFO;
            Log(c, level, line.substr(1));
        }
        if (end == lines.npos) break;
        lines.remove_prefix(end + 1);
    }
}
struct Tick { Context& context; Settings settings; std::uint64_t resetSeq; };

CabbirdStatusV1 CABBIRD_CALL GameWork(void* raw, const CabbirdIl2CppApiV1* api) noexcept {
    auto& tick = *static_cast<Tick*>(raw);
    auto& c = tick.context;
    try {
        if (!api || api->struct_size < sizeof(*api) || api->api_version != 1) return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        const LuaRuntime runtime(*api);
        std::string error;
        std::vector<std::string> values;
        if (!c.lua.Bind(runtime, error) || !c.lua.Started(runtime, error)) {
            Fail(c, error.empty() ? "the game Lua VM has not started" : error, false);
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        }
        const bool fresh = !c.ticked;
        c.ticked = false;
        const auto now = Clock::now();
        const bool installing = !c.installed;
        if (installing) {
            if (now < c.retryInstall) return Ok();
            c.retryInstall = now + kInstallRetry;
            if (!c.lua.Evaluate(runtime, c.module, values, error) || values.empty() || values.front() != "installed") {
                Fail(c, "module install failed: " + (error.empty() ? std::string("unexpected result") : error), true);
                return Status(CABBIRD_STATUS_V1_FAILED);
            }
            c.loaded = true;
            if (!c.lua.Evaluate(runtime, PreloadChunk(c), values, error) || values.empty() || values.front() != "preloaded") {
                Fail(c, "plan preload failed: " + error, true);
                return Status(CABBIRD_STATUS_V1_FAILED);
            }
            c.installed = true;
            c.configured = false;
        }
        if (!c.configured || !(c.sent == tick.settings)) {
            if (!c.lua.Evaluate(runtime, ConfigureChunk(tick.settings, c.pluginDir), values, error)) {
                c.installed = false;
                Fail(c, "configure failed: " + error, true);
                return Status(CABBIRD_STATUS_V1_FAILED);
            }
            if (values.size() != 1 || values.front() != "configured") {
                c.installed = false;
                c.retryInstall = now + kInstallRetry;
                Fail(c, "configure expected configured, got " +
                    (values.empty() ? std::string("no result") : values.front()), true);
                return Status(CABBIRD_STATUS_V1_FAILED);
            }
            c.sent = tick.settings;
            c.configured = true;
        }
        if (tick.resetSeq != c.appliedReset) {
            if (!c.lua.Evaluate(runtime, "return CabbirdChiyoTeamAuto.reset()", values, error) ||
                values.empty() || values.front() != "reset") {
                c.installed = false;
                Fail(c, "reset failed: " + error, true);
                return Status(CABBIRD_STATUS_V1_FAILED);
            }
            c.appliedReset = tick.resetSeq;
        }
        if (!c.lua.Evaluate(runtime, fresh ? kTickFresh : kTick, values, error)) {
            c.installed = false;
            Fail(c, "tick failed: " + error, true);
            return Status(CABBIRD_STATUS_V1_FAILED);
        }
        if (values.size() == 1 && values.front() == "missing") {
            c.installed = false;
            c.retryInstall = now + kInstallRetry;
            Fail(c, "tick: module missing, retry in 5s", true);
            return Status(CABBIRD_STATUS_V1_FAILED);
        }
        if (values.size() != 2) {
            c.installed = false;
            c.retryInstall = now + kInstallRetry;
            Fail(c, "tick returned " + std::to_string(values.size()) + " values", true);
            return Status(CABBIRD_STATUS_V1_FAILED);
        }
        if (installing) Log(c, CABBIRD_CORE_LOG_LEVEL_V1_INFO, "Lua module installed, configured and ticked");
        Forward(c, values[1]);
        {
            std::scoped_lock lock(c.mutex);
            if (tick.settings.enabled && tick.resetSeq == c.resetSeq.load()) c.status = values[0];
            else c.status.clear();
        }
        c.ticked = true;
        c.lastFailure.clear();
        c.failed.store(false);
        return Ok();
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}

CabbirdStatusV1 CABBIRD_CALL ReleaseWork(void* raw, const CabbirdIl2CppApiV1* api) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        if (!api || api->struct_size < sizeof(*api) || api->api_version != 1) return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        const LuaRuntime runtime(*api);
        std::string error;
        std::vector<std::string> values;
        if (!c.lua.Bind(runtime, error) || !c.lua.Started(runtime, error)) return Ok();
        if (!c.lua.Evaluate(runtime,
                "local m = rawget(_G, \"CabbirdChiyoTeamAuto\") if not m or not m.release then return \"missing\" end return m.release()",
                values, error)) {
            Log(c, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, "release failed: " + error);
            return Status(CABBIRD_STATUS_V1_FAILED);
        }
        if (values.size() == 2) Forward(c, values[1]);
        c.installed = false;
        c.loaded = false;
        return Ok();
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}

CabbirdStatusV1 CABBIRD_CALL Cleanup(void* raw) noexcept {
    auto& c = *static_cast<Context*>(raw);
    c.running.store(false);
    if (!c.loaded) return Ok();
    return c.il2cpp->with_runtime(c.il2cpp->user, ReleaseWork, &c);
}

void CABBIRD_CALL Update(void* raw, double) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        Settings settings;
        std::uint64_t seq;
        {
            std::scoped_lock lock(c.mutex);
            settings = c.settings;
            seq = c.resetSeq.load();
        }
        const bool pendingReset = seq != c.appliedReset;
        const bool active = settings.enabled || pendingReset;
        if (c.running.load() && (active || c.ticked)) {
            Tick tick{c, settings, seq};
            static_cast<void>(c.il2cpp->with_runtime(c.il2cpp->user, GameWork, &tick));
        }
        if (!active) {
            c.ticked = false;
            c.failed.store(false);
        }
    } catch (...) { Log(c, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, "update failed"); }
}

void CABBIRD_CALL Draw(void* raw, const CabbirdUiServiceV1* ui) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        if (!ui || ui->struct_size < sizeof(*ui) || !ui->checkbox || !ui->text) return;
        const WindowFrame frame(c.windows, c.window);
        if (!frame) return;
        Settings settings;

        std::string status;
        { std::scoped_lock lock(c.mutex); settings = c.settings; status = c.status; }
        const auto before = settings;
        const auto toggle = [&](bool& value, const std::string& label) {
            int v = value;
            if (ui->checkbox(ui->user, StringView(label), &v)) value = v != 0;
        };
        toggle(settings.enabled, c.text.Text("enabled", "Enable auto rotation"));
        toggle(settings.bossOnly, c.text.Text("bossonly", "Boss battles only"));
        toggle(settings.verbose, c.text.Text("verbose", "Verbose logging"));

        float range = settings.triggerRange;
        if (ui->slider_float && ui->slider_float(ui->user, StringView(c.text.Text("range", "Trigger range (m)")), &range, 2, 20)
            && std::isfinite(range)) settings.triggerRange = std::clamp(range, 2.f, 20.f);
        const bool reset = ui->button && ui->button(ui->user, StringView(c.text.Text("reset", "Reset / stop this round")), 0, 0);
        if (reset) { settings.enabled = false; status.clear(); }
        const char phase = status.empty() ? '0' : status.front();
        auto label = !settings.enabled ? c.text.Text("off", "Disarmed") :
            phase == 'G' ? c.text.Text("active", "Active rotation") :
            phase == 'B' ? c.text.Text("burst", "Burst handoff") :
            phase == 'D' ? c.text.Text("done", "Paused or done, auto-resumes when idle or leave battle") :
            phase >= '1' && phase <= '7' ? c.text.Format("step", "Step {0}", std::array{std::string_view(&phase, 1)}) :
            c.text.Text("idle", "Waiting for combat");
        ui->text(ui->user, StringView(label));
        const bool locked = status.size() > 1 && status[1] == '|';
        if (locked) ui->text(ui->user, StringView(c.text.Text("coop", "Co-op safe lock")));
        const auto offset = locked ? 2U : 1U;
        if (status.find_first_not_of(" \t\r\n\f\v", offset) != std::string::npos) {
            ui->text(ui->user, StringView(c.text.Text("details", "Current hero / current target / party slots")));
            ui->text(ui->user, StringView(status.substr(offset)));
        }
        if (c.failed.load()) ui->text(ui->user, StringView(c.text.Text("error.lua", "Lua module failed, see the runtime log")));
        if (reset || !(settings == before)) {
            std::scoped_lock lock(c.mutex);
            if (reset) { ++c.resetSeq; c.status.clear(); }
            c.settings = settings;
            c.config.Queue(Encode(settings));
        }
    } catch (...) { Log(c, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, "draw failed"); }
}

CabbirdStatusV1 CABBIRD_CALL Load(const CabbirdHostApiV1* host, void** output) noexcept {
    if (!host || !output) return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *output = nullptr;
    try {
        auto c = std::make_unique<Context>(host);
        c->core = Query<CabbirdCoreServiceV1>(host, CABBIRD_CORE_SERVICE_V1_ID);
        c->il2cpp = Query<CabbirdIl2CppServiceV1>(host, CABBIRD_IL2CPP_SERVICE_V1_ID);
        c->windows = Query<CabbirdWindowServiceV1>(host, CABBIRD_WINDOW_SERVICE_V1_ID);
        c->ui = Query<CabbirdUiServiceV1>(host, CABBIRD_UI_SERVICE_V1_ID);
        c->lifecycle = Query<CabbirdGameLifecycleServiceV1>(host, CABBIRD_GAME_LIFECYCLE_SERVICE_V1_ID);
        if (!c->core || !c->core->log || !c->core->plugin_directory || !c->il2cpp || !c->il2cpp->with_runtime ||
            !c->windows || !c->windows->register_window || !c->windows->release_window || !c->windows->begin ||
            !c->windows->end || !c->ui || !c->lifecycle || !c->lifecycle->register_stop_cleanup ||
            !c->lifecycle->unregister_stop_cleanup) return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        std::size_t size{};
        auto status = c->core->plugin_directory(c->core->user, nullptr, &size);
        if (!Succeeded(status) && status.code != CABBIRD_STATUS_V1_BUFFER_TOO_SMALL) return status;
        std::string directory(size, '\0');
        status = c->core->plugin_directory(c->core->user, directory.data(), &size);
        if (!Succeeded(status)) return status;
        while (!directory.empty() && directory.back() == '\0') directory.pop_back();
        c->pluginDir = directory;
        const auto path = std::filesystem::path(std::u8string_view(
            reinterpret_cast<const char8_t*>(directory.data()), directory.size())) / "assets" / "chiyo_team_auto.lua";
        LoadPlans(*c, path.parent_path().parent_path());
        std::ifstream file(path, std::ios::binary);
        if (file.is_open()) c->module.assign(std::istreambuf_iterator<char>(file), {});
        if (c->module.empty() || c->module.size() > kMaximumModule) {
            const auto shown = path.u8string();
            Log(*c, CABBIRD_CORE_LOG_LEVEL_V1_ERROR, "cannot read the Lua module: " +
                std::string(reinterpret_cast<const char*>(shown.data()), shown.size()));
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        }
        status = c->config.Bind(host, "chiyo-team-auto-settings", ObjectSchema({
            {"enabled", {{"type", "boolean"}}},
            {"bossOnly", {{"type", "boolean"}}},
            {"verbose", {{"type", "boolean"}}},
            {"triggerRange", {{"type","number"},{"minimum",2},{"maximum",20}}}}));
        if (!Succeeded(status)) return status;
        try {
            if (const auto saved = c->config.Read()) {
                Settings read;
                read.enabled = saved->value("enabled", read.enabled);
                read.bossOnly = saved->value("bossOnly", read.bossOnly);
                read.verbose = saved->value("verbose", read.verbose);
                read.triggerRange = std::clamp(saved->value("triggerRange", 12.f), 2.f, 20.f);
                c->settings = read;
            }
        } catch (...) { Log(*c, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, "saved settings are invalid, using defaults"); }
        status = c->lifecycle->register_stop_cleanup(c->lifecycle->user, Cleanup, c.get(), &c->cleanup);
        if (!Succeeded(status)) return status;
        *output = c.release();
        return Ok();
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}

CabbirdStatusV1 CABBIRD_CALL Start(void* raw) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        const auto title = c.text.Text("window.title", "Adaptive Team Rotation");
        CabbirdWindowSpecV1 spec{sizeof(spec)};
        spec.id = StringView("chiyo-team-auto"); spec.title = StringView(title);
        spec.initial_width = 360; spec.initial_height = 380;
        spec.minimum_width = 100; spec.minimum_height = 60;
        spec.maximum_width = 8192; spec.maximum_height = 8192;
        const auto result = c.windows->register_window(c.windows->user, &spec, &c.window);
        if (Succeeded(result)) c.running.store(true);
        return result;
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}

CabbirdStatusV1 CABBIRD_CALL Stop(void* raw, std::uint32_t) noexcept {
    try {
        auto& c = *static_cast<Context*>(raw);
        c.running.store(false);
        auto status = c.config.Stop() ? Ok() : Status(CABBIRD_STATUS_V1_FAILED);
        const auto released = [&](const CabbirdStatusV1 result) {
            const bool done = Succeeded(result) || result.code == CABBIRD_STATUS_V1_NOT_FOUND;
            if (!done && Succeeded(status)) status = result;
            return done;
        };
        if (c.cleanup.id && released(c.lifecycle->unregister_stop_cleanup(c.lifecycle->user, c.cleanup))) c.cleanup = {};
        if (c.window.id && released(c.windows->release_window(c.windows->user, c.window))) c.window = {};
        return status;
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}

void CABBIRD_CALL Unload(void* raw) noexcept { try { delete static_cast<Context*>(raw); } catch (...) {} }
}

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1* descriptor) {
    if (!descriptor || descriptor->struct_size < sizeof(*descriptor) || descriptor->api_major != CABBIRD_PLUGIN_API_V1_MAJOR)
        return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *descriptor = {sizeof(*descriptor), CABBIRD_PLUGIN_API_V1_MAJOR, CABBIRD_PLUGIN_API_V1_MINOR,
        StringView("qingsiweisan.chiyo-team-auto"), StringView("Adaptive Team Rotation"), StringView("qingsiweisan"),
        StringView("0.2.0"), Load, Start, Stop, Unload, Update, Draw};
    return Ok();
}
