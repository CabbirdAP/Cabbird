// Easy Rotation: makes Faranta's normal attacks always chain into her follow-up. When a click asks
// for the next normal attack after her Attack-slot skill or a follow-up hit, the next follow-up hit
// is queued instead. Chiyo's first two normal attacks are cut short with her back dodge, which keeps her
// chain, so the third comes sooner. Quick charge runs a charge skill's opening step forward to full charge
// for the heroes the module finds in the game's hero table. Auto evade/parry presses the hero's real block and dodge skills: block the
// lead slider's number of ticks before each parryable enemy hit (read from the attack's skill
// timeline or a projectile's course), dodge the hits the game does not let the hero parry, unparryable
// projectiles, ground markers and the game's own perfect-evade pre-check. The hero's
// Skill1/Skill2/Ultimate is interrupted only with that option on.
// Developer mode adds a log of actions and misses.
// Game work lives in the game's own Lua VM (assets/easy_rotation.lua, installed through LuaBridge);
// this file owns settings, the window and log forwarding. Lua is only entered inside with_runtime.
// A game-lifecycle stop cleanup removes the module's UI hook before the plugin stops.
#include "cabbird/plugin_support/lua.hpp"
#include "cabbird/sdk/services/game_lifecycle.h"
#include "cabbird/plugin_support/automation.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {
using namespace cabbird::sdk;
using namespace cabbird::plugins;
using cabbird::plugins::automation::WindowFrame;
using Clock = std::chrono::steady_clock;

constexpr std::size_t kMaximumModule = 256 * 1024;
constexpr auto kInstallRetry = std::chrono::seconds(5);
constexpr int kMinimumParryLead = 1;
// Ticks (1/60 s of game time) the block skill's parry window lasts, from the live log. A block cast earlier
// than this before a hit has closed by then, so it is also the longest lead; the module gets it through configure.
constexpr int kParryWindowTicks = 30;
constexpr int kMaximumParryLead = kParryWindowTicks;
constexpr int kDefaultParryLead = 4;
// Dodge options: lead in ticks, projectile distance in tenths of a metre, marker fill in percent.
constexpr int kMinimumDodgeLead = 0, kMaximumDodgeLead = 15, kDefaultDodgeLead = 2;
constexpr int kMinimumReach = 5, kMaximumReach = 40, kDefaultReach = 10;
constexpr int kMinimumMarkerFill = 50, kMaximumMarkerFill = 99, kDefaultMarkerFill = 95;
constexpr float kSubOptionIndent = 28.0f;
constexpr auto kRequiredUiSize = offsetof(CabbirdUiServiceV1, developer_mode_enabled)
    + sizeof(decltype(CabbirdUiServiceV1::developer_mode_enabled));

// Game data IDs, matched against the hero config ID and skill IDs the game reports at runtime.
// Faranta (hero 111001): her follow-up skill 11100105 has three hits, indexes 0 to 2.
struct FollowUp { std::int32_t hero, skill, hits; };
constexpr FollowUp kFaranta{111001, 11100105, 3};
// Chiyo (hero 104001, 源千代 in the game's hero table): her dodge does not reset her normal-attack chain.
constexpr std::int32_t kChiyoHero = 104001;

// Quick charge: the module finds the heroes it can act on in the game's hero table; the user switches single
// heroes off. Hero config IDs, 0 for an unused slot: a fixed array so copying the settings each frame allocates nothing.
constexpr std::size_t kMaximumChargeOff = 64;
using ChargeOff = std::array<std::int32_t, kMaximumChargeOff>;
constexpr std::size_t kMaximumChargeHeroes = 256;                 // bound on the module's list
constexpr auto kChargeListPoll = std::chrono::milliseconds(500);  // between two asks for that list
struct ChargeHero { std::int32_t id; std::string label; };        // label: the game's name, ###, the widget ID
using ChargeHeroes = std::vector<ChargeHero>;

bool IsChargeOff(const ChargeOff& off, std::int32_t hero) { return std::ranges::find(off, hero) != off.end(); }
// False when the hero cannot be switched off because every slot is taken.
bool SetChargeOff(ChargeOff& off, std::int32_t hero, bool value) {
    const auto found = std::ranges::find(off, hero);
    if (!value) {
        if (found != off.end()) *found = 0;
        return true;
    }
    if (found != off.end()) return true;
    const auto unused = std::ranges::find(off, 0);
    if (unused == off.end()) return false;
    *unused = hero;
    return true;
}

struct Settings {
    bool faranta{}, chiyo{}, chiyoSkill{}, quickCharge{}, autoParry{}, logging{};
    int parryLead{kDefaultParryLead};
    int dodgeLead{kDefaultDodgeLead}, reach{kDefaultReach}, markerFill{kDefaultMarkerFill};
    bool dodgeRange{true}, dodgeProjectiles{true}, dodgeRings{true}, dodgeMarkers{true}, interrupt{};
    ChargeOff chargeOff{};  // heroes quickCharge leaves alone
    bool operator==(const Settings&) const = default;
};

struct Context {
    explicit Context(const CabbirdHostApiV1* host) : text(host) {}
    Localizer text;
    ConfigStore config;
    const CabbirdCoreServiceV1* core{};
    const CabbirdIl2CppServiceV1* il2cpp{};
    const CabbirdWindowServiceV1* windows{};
    const CabbirdUiServiceV1* ui{};     // developer mode is read in Update, so logging does not need the window open
    const CabbirdGameLifecycleServiceV1* lifecycle{};
    CabbirdGenerationHandleV1 window{};
    CabbirdGenerationHandleV1 cleanup{};
    std::string module;                 // read once in Load, immutable afterwards
    LuaBridge lua;                      // Game-owned
    bool installed{};                   // Game-owned: cleared to have the module installed again
    bool loaded{};                      // Game-owned: this generation put a module in the VM and has not released it
    bool ticked{};                      // Game-owned: the module was ticked on the last update
    bool configured{};                  // Game-owned: the module holds `sent`
    bool listed{};                      // Game-owned: this install's quick-charge hero list has been read
    Clock::time_point pollList{};       // Game-owned: when to ask for that list again
    Settings sent;                      // Game-owned: settings last passed to the module; logging is the effective flag
    Clock::time_point retryInstall{};   // Game-owned
    std::string lastFailure;            // Game-owned, suppresses repeated identical warnings
    std::atomic_bool running{};
    std::atomic_bool failed{};          // the Lua module could not be installed or ticked
    std::mutex mutex;                   // guards settings and chargeHeroes
    Settings settings;
    std::shared_ptr<const ChargeHeroes> chargeHeroes;  // the module's list, replaced whole; null until it is read
};

void Log(Context& c, std::uint32_t level, std::string_view message) noexcept {
    try {
        if (c.core && c.core->log)
            c.core->log(c.core->user, level, StringView(std::string("EasyRotation: ").append(message)));
    } catch (...) {}
}

// fresh: the module was not ticked on the last update, so it drops the state it remembers.
constexpr std::string_view kTickFresh =
    "local m = rawget(_G, \"CabbirdEasyRotation\") if not m then return \"missing\" end return m.tick(true)";
constexpr std::string_view kTick =
    "local m = rawget(_G, \"CabbirdEasyRotation\") if not m then return \"missing\" end return m.tick(false)";

// Built only when a setting changed; settings.logging is the effective flag (the switch and developer mode).
std::string ConfigureChunk(const Settings& settings) {
    const bool enabled = settings.faranta;
    const auto flag = [](bool value) { return value ? "true" : "false"; };
    std::string chunk = "local m = rawget(_G, \"CabbirdEasyRotation\") if not m then return \"missing\" end return m.configure(";
    chunk += enabled ? "true," : "false,";
    chunk += settings.logging ? "true,{" : "false,{";
    if (enabled) {
        const auto skill = std::to_string(kFaranta.skill);
        chunk += "[" + std::to_string(kFaranta.hero) + "]={entry={" + skill + ",0},";
        for (std::int32_t hit = 0; hit < kFaranta.hits; ++hit)
            chunk += "[\"" + skill + "#" + std::to_string(hit) + "\"]=true,";
        chunk += "},";
    }
    chunk += "},";
    chunk += settings.autoParry ? "true," : "false,";
    chunk += std::to_string(settings.parryLead);
    // Whole numbers only: the module's metres and fill fraction are divided out in Lua.
    chunk += ",{dodgeLead=" + std::to_string(settings.dodgeLead) + ",bulletReach=" + std::to_string(settings.reach) + "/10";
    chunk += ",markerFill=" + std::to_string(settings.markerFill) + "/100,area=" + flag(settings.dodgeRange);
    chunk += std::string(",bullets=") + flag(settings.dodgeProjectiles) + ",rings=" + flag(settings.dodgeRings);
    chunk += std::string(",markers=") + flag(settings.dodgeMarkers) + ",interrupt=" + flag(settings.interrupt);
    chunk += ",parryWindow=" + std::to_string(kParryWindowTicks);
    chunk += ",cancelHero=" + std::to_string(settings.chiyo ? kChiyoHero : 0);
    chunk += std::string(",chiyoSkill=") + flag(settings.chiyoSkill);
    chunk += std::string(",quickCharge=") + flag(settings.quickCharge) + ",chargeOff={";
    for (const auto hero : settings.chargeOff)
        if (hero != 0) chunk += "[" + std::to_string(hero) + "]=true,";
    return chunk + "}})";
}

constexpr std::string_view kChargeHeroes =
    "local m = rawget(_G, \"CabbirdEasyRotation\") if not m then return \"missing\" end return m.chargeHeroes()";

void Fail(Context& c, std::string message, bool visible) {
    if (message != c.lastFailure) Log(c, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, message);
    c.lastFailure = std::move(message);
    if (visible) c.failed.store(true);
}

// Each line starts with its level: W warning, I info, T trace.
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

// lines: the module's "id=name" lines, the names being game data in the client's language.
void StoreChargeHeroes(Context& c, std::string_view lines) {
    auto heroes = std::make_shared<ChargeHeroes>();
    while (!lines.empty() && heroes->size() < kMaximumChargeHeroes) {
        const auto end = lines.find('\n');
        const auto line = lines.substr(0, end);
        std::int32_t id{};
        if (const auto split = line.find('='); split != line.npos &&
                std::from_chars(line.data(), line.data() + split, id).ec == std::errc{} && id > 0)
            heroes->push_back({id, std::string(line.substr(split + 1)) + "###quick-charge-" + std::to_string(id)});
        if (end == lines.npos) break;
        lines.remove_prefix(end + 1);
    }
    std::scoped_lock lock(c.mutex);
    c.chargeHeroes = std::move(heroes);
}

struct Tick { Context& context; Settings settings; };  // settings.logging is the effective flag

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
        if (!c.installed) {
            if (now < c.retryInstall) return Ok();
            c.retryInstall = now + kInstallRetry;
            if (!c.lua.Evaluate(runtime, c.module, values, error) || values.empty() || values.front() != "installed") {
                Fail(c, "module install failed: " + (error.empty() ? std::string("unexpected result") : error), true);
                return Status(CABBIRD_STATUS_V1_FAILED);
            }
            c.installed = true;
            c.loaded = true;
            c.configured = false;
            c.listed = false;
            c.pollList = now;
            Log(c, CABBIRD_CORE_LOG_LEVEL_V1_INFO, "Lua module installed");
        }
        if (!c.configured || !(c.sent == tick.settings)) {
            if (!c.lua.Evaluate(runtime, ConfigureChunk(tick.settings), values, error)) {
                c.installed = false;
                Fail(c, "configure failed: " + error, true);
                return Status(CABBIRD_STATUS_V1_FAILED);
            }
            if (values.size() != 1 || values.front() != "configured") {
                c.installed = false;  // "missing": the game restarted its Lua VM.
                c.retryInstall = now;
                return Ok();
            }
            c.sent = tick.settings;
            c.configured = true;
        }
        if (!c.lua.Evaluate(runtime, fresh ? kTickFresh : kTick, values, error)) {
            // Reinstalling resets the module; retrying a faulting tick every frame would only repeat it.
            c.installed = false;
            Fail(c, "tick failed: " + error, true);
            return Status(CABBIRD_STATUS_V1_FAILED);
        }
        if (values.size() == 1 && values.front() == "missing") {
            c.installed = false;  // The game restarted its Lua VM.
            c.retryInstall = now;
            return Ok();
        }
        if (values.size() != 2) {
            Fail(c, "tick returned " + std::to_string(values.size()) + " values", true);
            return Status(CABBIRD_STATUS_V1_FAILED);
        }
        Forward(c, values[1]);
        c.ticked = true;
        c.lastFailure.clear();
        c.failed.store(false);
        // The module scans the hero table over many ticks, and only with a hero in the scene.
        if (tick.settings.quickCharge && !c.listed && now >= c.pollList) {
            c.pollList = now + kChargeListPoll;
            if (!c.lua.Evaluate(runtime, kChargeHeroes, values, error)) {
                c.listed = true;  // not asked again for this install
                Log(c, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, "quick charge hero list not read: " + error);
            } else if (values.size() == 2 && values.front() == "listed") {
                c.listed = true;
                StoreChargeHeroes(c, values[1]);
            }
        }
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
        // Without a running Lua VM the module and anything it added are gone already.
        if (!c.lua.Bind(runtime, error) || !c.lua.Started(runtime, error)) return Ok();
        if (!c.lua.Evaluate(runtime,
                "local m = rawget(_G, \"CabbirdEasyRotation\") if not m or not m.release then return \"missing\" end return m.release()",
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

// Runs on Game before Stop, after the host has frozen Update and Draw.
CabbirdStatusV1 CABBIRD_CALL Cleanup(void* raw) noexcept {
    auto& c = *static_cast<Context*>(raw);
    c.running.store(false);
    // Not `installed`: a failed configure or tick clears that while the module, its UI hook and a held block remain.
    if (!c.loaded) return Ok();
    return c.il2cpp->with_runtime(c.il2cpp->user, ReleaseWork, &c);
}

void CABBIRD_CALL Update(void* raw, double) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        Settings settings;
        { std::scoped_lock lock(c.mutex); settings = c.settings; }
        const bool developer = c.ui->developer_mode_enabled && c.ui->developer_mode_enabled(c.ui->user) != 0;
        settings.logging = settings.logging && developer;
        Tick tick{c, settings};
        const bool active = settings.faranta || settings.chiyo || settings.chiyoSkill || settings.quickCharge || settings.autoParry || settings.logging;
        // One more tick after everything is switched off lets the module release a block it is holding.
        if (c.running.load() && (active || c.ticked)) static_cast<void>(c.il2cpp->with_runtime(c.il2cpp->user, GameWork, &tick));
        if (!active) {
            c.ticked = false;
            c.failed.store(false);  // nothing is switched on, so no failure is left to show
        }
    } catch (...) { Log(c, CABBIRD_CORE_LOG_LEVEL_V1_WARNING, "update failed"); }
}

void CABBIRD_CALL Draw(void* raw, const CabbirdUiServiceV1* ui) noexcept {
    auto& c = *static_cast<Context*>(raw);
    try {
        if (!ui || ui->struct_size < kRequiredUiSize || !ui->checkbox || !ui->text) return;
        const bool developer = ui->developer_mode_enabled && ui->developer_mode_enabled(ui->user) != 0;
        const WindowFrame frame(c.windows, c.window);
        if (!frame) return;
        Settings settings;
        std::shared_ptr<const ChargeHeroes> chargeHeroes;
        { std::scoped_lock lock(c.mutex); settings = c.settings; chargeHeroes = c.chargeHeroes; }
        bool changed = false;
        const auto indent = [&] {
            if (ui->struct_size >= offsetof(CabbirdUiServiceV1, set_cursor_pos_x) + sizeof(ui->set_cursor_pos_x)
                && ui->set_cursor_pos_x) ui->set_cursor_pos_x(ui->user, kSubOptionIndent);
        };
        int faranta = settings.faranta ? 1 : 0, chiyo = settings.chiyo ? 1 : 0, chiyoSkill = settings.chiyoSkill ? 1 : 0;
        int autoParry = settings.autoParry ? 1 : 0;
        int quickCharge = settings.quickCharge ? 1 : 0;
        int logging = settings.logging ? 1 : 0;
        if (ui->checkbox(ui->user, StringView(c.text.Text("toggle.faranta", "Faranta - Normal attacks always follow up")),
                &faranta)) {
            settings.faranta = faranta != 0;
            changed = true;
        }
        if (ui->checkbox(ui->user, StringView(c.text.Text("toggle.chiyo", "Chiyo - Dodge-cancel into the third normal attack")),
                &chiyo)) {
            settings.chiyo = chiyo != 0;
            changed = true;
        }
        if (ui->checkbox(ui->user, StringView(c.text.Text("toggle.chiyo-skill", "Chiyo - Auto Skill2 and fire refill (S0 only)")),
                &chiyoSkill)) {
            settings.chiyoSkill = chiyoSkill != 0;
            changed = true;
        }
        if (ui->checkbox(ui->user, StringView(c.text.Text("toggle.quick-charge", "Quick charge attack")), &quickCharge)) {
            settings.quickCharge = quickCharge != 0;
            changed = true;
        }
        if (settings.quickCharge && chargeHeroes)
            for (const auto& hero : *chargeHeroes) {
                int shown = IsChargeOff(settings.chargeOff, hero.id) ? 0 : 1;
                indent();
                if (ui->checkbox(ui->user, StringView(hero.label), &shown) && SetChargeOff(settings.chargeOff, hero.id, shown == 0))
                    changed = true;
            }
        if (ui->checkbox(ui->user, StringView(c.text.Text("toggle.auto-parry", "Auto evade/parry")), &autoParry)) {
            settings.autoParry = autoParry != 0;
            changed = true;
        }
        if (settings.autoParry) {
            // value counts whole steps of `unit` (ticks, tenths of a metre, percent); the slider shows value * unit.
            const auto slider = [&](std::string_view key, std::string_view fallback, int& value, int minimum, int maximum,
                                    float unit) {
                if (!ui->slider_float) return;
                auto shown = static_cast<float>(value) * unit;
                indent();
                if (!ui->slider_float(ui->user, StringView(c.text.Text(key, fallback)), &shown,
                        static_cast<float>(minimum) * unit, static_cast<float>(maximum) * unit)) return;
                if (!std::isfinite(shown)) return;  // typed input such as 1e999
                const int steps = std::clamp(static_cast<int>(std::lround(shown / unit)), minimum, maximum);
                if (steps != value) {
                    value = steps;
                    changed = true;
                }
            };
            const auto toggle = [&](std::string_view key, std::string_view fallback, bool& value) {
                int shown = value ? 1 : 0;
                indent();
                if (ui->checkbox(ui->user, StringView(c.text.Text(key, fallback)), &shown)) {
                    value = shown != 0;
                    changed = true;
                }
            };
            slider("slider.parry-lead", "Block lead (ticks)", settings.parryLead, kMinimumParryLead, kMaximumParryLead, 1.0f);
            slider("slider.dodge-lead", "Dodge lead (ticks)", settings.dodgeLead, kMinimumDodgeLead, kMaximumDodgeLead, 1.0f);
            slider("slider.projectile-distance", "Projectile distance (m)", settings.reach, kMinimumReach, kMaximumReach, 0.1f);
            slider("slider.marker-fill", "Marker fill (%)", settings.markerFill, kMinimumMarkerFill, kMaximumMarkerFill, 1.0f);
            toggle("toggle.dodge-range", "Dodge: perfect-evade range", settings.dodgeRange);
            toggle("toggle.dodge-projectiles", "Dodge: projectiles", settings.dodgeProjectiles);
            toggle("toggle.dodge-rings", "Dodge: unparryable attacks", settings.dodgeRings);
            toggle("toggle.dodge-markers", "Dodge: ground markers", settings.dodgeMarkers);
            toggle("toggle.interrupt", "Allow interrupting skills", settings.interrupt);
        }
        if (developer && ui->checkbox(ui->user, StringView(c.text.Text("toggle.logging", "Log skill state")), &logging)) {
            settings.logging = logging != 0;
            changed = true;
        }
        if (c.failed.load()) ui->text(ui->user, StringView(c.text.Text("error.lua", "Lua module failed, see the runtime log")));
        if (changed) {
            std::scoped_lock lock(c.mutex);
            c.settings = settings;
            Json chargeOff = Json::array();
            for (const auto hero : settings.chargeOff)
                if (hero != 0) chargeOff.push_back(hero);
            c.config.Queue(Json{{"faranta", settings.faranta}, {"chiyo", settings.chiyo}, {"chiyoSkill", settings.chiyoSkill},
                {"quickCharge", settings.quickCharge},
                {"quickChargeOff", std::move(chargeOff)}, {"autoParry", settings.autoParry},
                {"parryLead", settings.parryLead}, {"logging", settings.logging}, {"dodgeLead", settings.dodgeLead},
                {"projectileDistance", settings.reach / 10.0}, {"markerFill", settings.markerFill},
                {"dodgeRange", settings.dodgeRange}, {"dodgeProjectiles", settings.dodgeProjectiles},
                {"dodgeRings", settings.dodgeRings}, {"dodgeMarkers", settings.dodgeMarkers},
                {"interruptSkills", settings.interrupt}});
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
        c->ui = Host(host).Query<CabbirdUiServiceV1>(CABBIRD_UI_SERVICE_V1_ID).get();
        c->lifecycle = Query<CabbirdGameLifecycleServiceV1>(host, CABBIRD_GAME_LIFECYCLE_SERVICE_V1_ID);
        if (!c->core || !c->core->log || !c->core->plugin_directory || !c->il2cpp || !c->il2cpp->with_runtime ||
            !c->windows || !c->windows->register_window || !c->windows->release_window || !c->windows->begin ||
            !c->windows->end || !c->ui || c->ui->struct_size < kRequiredUiSize ||
            !c->lifecycle || !c->lifecycle->register_stop_cleanup ||
            !c->lifecycle->unregister_stop_cleanup) return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        std::size_t size{};
        auto status = c->core->plugin_directory(c->core->user, nullptr, &size);
        if (!Succeeded(status) && status.code != CABBIRD_STATUS_V1_BUFFER_TOO_SMALL) return status;
        std::string directory(size, '\0');
        status = c->core->plugin_directory(c->core->user, directory.data(), &size);
        if (!Succeeded(status)) return status;
        while (!directory.empty() && directory.back() == '\0') directory.pop_back();
        const auto path = std::filesystem::path(std::u8string_view(
            reinterpret_cast<const char8_t*>(directory.data()), directory.size())) / "assets" / "easy_rotation.lua";
        std::ifstream file(path, std::ios::binary);
        if (file.is_open()) c->module.assign(std::istreambuf_iterator<char>(file), {});
        if (c->module.empty() || c->module.size() > kMaximumModule) {
            const auto shown = path.u8string();
            Log(*c, CABBIRD_CORE_LOG_LEVEL_V1_ERROR, "cannot read the Lua module: " +
                std::string(reinterpret_cast<const char*>(shown.data()), shown.size()));
            return Status(CABBIRD_STATUS_V1_UNAVAILABLE);
        }
        status = c->config.Bind(host, "easy-rotation-settings", ObjectSchema({
            {"faranta", {{"type", "boolean"}}},
            {"chiyo", {{"type", "boolean"}}},
            {"chiyoSkill", {{"type", "boolean"}}},
            {"quickCharge", {{"type", "boolean"}}},
            {"quickChargeOff", {{"type", "array"}, {"maxItems", kMaximumChargeOff}, {"uniqueItems", true},
                {"items", {{"type", "integer"}, {"minimum", 1}, {"maximum", std::numeric_limits<std::int32_t>::max()}}}}},
            {"autoParry", {{"type", "boolean"}}},
            {"parryLead", {{"type", "integer"}, {"minimum", kMinimumParryLead}, {"maximum", kMaximumParryLead}}},
            {"logging", {{"type", "boolean"}}},
            {"dodgeLead", {{"type", "integer"}, {"minimum", kMinimumDodgeLead}, {"maximum", kMaximumDodgeLead}}},
            {"projectileDistance", {{"type", "number"}, {"minimum", kMinimumReach / 10.0}, {"maximum", kMaximumReach / 10.0}}},
            {"markerFill", {{"type", "integer"}, {"minimum", kMinimumMarkerFill}, {"maximum", kMaximumMarkerFill}}},
            {"dodgeRange", {{"type", "boolean"}}},
            {"dodgeProjectiles", {{"type", "boolean"}}},
            {"dodgeRings", {{"type", "boolean"}}},
            {"dodgeMarkers", {{"type", "boolean"}}},
            {"interruptSkills", {{"type", "boolean"}}}}));
        if (!Succeeded(status)) return status;
        try {
            if (const auto saved = c->config.Read()) {
                // Older settings may omit optional switches, including chiyoSkill added in 1.2.0.
                Settings read;
                read.faranta = saved->at("faranta").get<bool>();
                read.logging = saved->at("logging").get<bool>();
                read.chiyo = saved->value("chiyo", false);
                read.chiyoSkill = saved->value("chiyoSkill", false);
                read.quickCharge = saved->value("quickCharge", false);
                if (const auto off = saved->find("quickChargeOff"); off != saved->end())
                    for (const auto& hero : *off) SetChargeOff(read.chargeOff, hero.get<std::int32_t>(), true);
                read.autoParry = saved->value("autoParry", false);
                read.parryLead = std::clamp(saved->value("parryLead", kDefaultParryLead), kMinimumParryLead, kMaximumParryLead);
                read.dodgeLead = std::clamp(saved->value("dodgeLead", kDefaultDodgeLead), kMinimumDodgeLead, kMaximumDodgeLead);
                read.reach = std::clamp(static_cast<int>(std::lround(saved->value("projectileDistance", kDefaultReach / 10.0) * 10.0)),
                    kMinimumReach, kMaximumReach);
                read.markerFill = std::clamp(saved->value("markerFill", kDefaultMarkerFill), kMinimumMarkerFill, kMaximumMarkerFill);
                read.dodgeRange = saved->value("dodgeRange", true);
                read.dodgeProjectiles = saved->value("dodgeProjectiles", true);
                read.dodgeRings = saved->value("dodgeRings", true);
                read.dodgeMarkers = saved->value("dodgeMarkers", true);
                read.interrupt = saved->value("interruptSkills", false);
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
        const auto title = c.text.Text("window.title", "Easy Rotation");
        CabbirdWindowSpecV1 spec{sizeof(spec)};
        spec.id = StringView("easy-rotation"); spec.title = StringView(title);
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
        // Every step runs; Stop reports the first one that failed.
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
} // namespace

CABBIRD_SDK_EXPORT CabbirdStatusV1 CABBIRD_CALL CabbirdPluginEntryV1(CabbirdPluginDescriptorV1* descriptor) {
    if (!descriptor || descriptor->struct_size < sizeof(*descriptor) || descriptor->api_major != CABBIRD_PLUGIN_API_V1_MAJOR)
        return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    *descriptor = {sizeof(*descriptor), CABBIRD_PLUGIN_API_V1_MAJOR, CABBIRD_PLUGIN_API_V1_MINOR,
        StringView("cabbird.easy-rotation"), StringView("Easy Rotation"), StringView("Cabbird / Compeador"),
        StringView("1.2.1"), Load, Start, Stop, Unload, Update, Draw};
    return Ok();
}
