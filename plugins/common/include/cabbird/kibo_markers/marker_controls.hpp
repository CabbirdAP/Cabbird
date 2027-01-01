#pragma once

#include "cabbird/plugin_support/feature_hotkeys.hpp"

#include <chrono>
#include <limits>
#include <stdexcept>

namespace special_kibo {

struct MarkerSettings {
    int custom{};
    float rangeMeters{5000.f}, scanSeconds{5.f};
    int scanOnEnter{1}, alwaysOn{};
    std::uint32_t scanHotkey{}, scanHotkeyModifiers{}, alwaysHotkey{}, alwaysHotkeyModifiers{};
    bool autoScan{true}, mapTeleport{};
    bool operator==(const MarkerSettings&) const = default;
};
NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(MarkerSettings, custom, rangeMeters, scanSeconds,
    scanOnEnter, alwaysOn, scanHotkey, scanHotkeyModifiers, alwaysHotkey, alwaysHotkeyModifiers, autoScan, mapTeleport)

// A zero outer distance asks the existing marker owner to restore the native display.
class MarkerDisplay final {
public:
    using Clock = std::chrono::steady_clock;
    float Tick(Clock::time_point now, bool ready, const MarkerSettings& settings, bool requested) {
        if (!ready || !settings.custom) {
            entered_ = false;
            until_ = {};
            return ready ? std::numeric_limits<float>::max() : 0.f;
        }
        if (settings.alwaysOn) until_ = {};
        else if (requested)
            until_ = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(settings.scanSeconds));
        else if (!entered_ && settings.scanOnEnter) until_ = now + std::chrono::seconds(3);
        entered_ = true;
        return settings.alwaysOn || now < until_ ? settings.rangeMeters * settings.rangeMeters : 0.f;
    }

private:
    bool entered_{};
    Clock::time_point until_{};
};

class MarkerControls final {
    using Hotkeys = cabbird::plugins::FeatureHotkeys;
    using Json = cabbird::plugins::Json;
public:
    CabbirdStatusV1 Bind(const CabbirdHostApiV1* host, cabbird::sdk::Localizer& text) {
        using namespace cabbird::plugins;
        text_ = &text;
        const Json key{{"type", "integer"}, {"minimum", 0}, {"maximum", 255}};
        const Json modifiers{{"type", "integer"}, {"minimum", 0}, {"maximum", 15}};
        auto schema = ObjectSchema({{"rangeMeters", NumberSchema(50, 10000)}, {"scanSeconds", NumberSchema(2, 60)},
            {"scanOnEnter", ToggleSchema()}, {"alwaysOn", ToggleSchema()},
            {"scanHotkey", key}, {"scanHotkeyModifiers", modifiers},
            {"alwaysHotkey", key}, {"alwaysHotkeyModifiers", modifiers}});
        schema["properties"]["custom"] = ToggleSchema(); // Absent in the old settings document.
        // The JP scanOnEnter option only controls the three-second HUD display.
        schema["properties"]["autoScan"] = {{"type", "boolean"}};
        schema["properties"]["mapTeleport"] = {{"type", "boolean"}};
        const auto status = config_.Bind(host, "special-kibo-markers-settings", schema);
        if (!Succeeded(status)) return status;
        try {
            if (const auto saved = config_.Read()) {
                // JSON arithmetic conversion would silently truncate fractional keys and toggles.
                if (!saved->is_object()) throw std::invalid_argument("Invalid marker settings");
                const auto integer = [&](const char* name, int maximum) {
                    const auto entry = saved->find(name);
                    return entry == saved->end() ||
                           (entry->is_number_integer() && *entry >= 0 && *entry <= maximum);
                };
                if (!integer("custom", 1) || !integer("scanOnEnter", 1) || !integer("alwaysOn", 1) ||
                    !integer("scanHotkey", 255) || !integer("alwaysHotkey", 255) ||
                    !integer("scanHotkeyModifiers", 15) || !integer("alwaysHotkeyModifiers", 15))
                    throw std::invalid_argument("Invalid marker options");
                if (const auto automatic = saved->find("autoScan"); automatic != saved->end() && !automatic->is_boolean())
                    throw std::invalid_argument("autoScan must be boolean");
                if (const auto click = saved->find("mapTeleport"); click != saved->end() && !click->is_boolean())
                    throw std::invalid_argument("mapTeleport must be boolean");
                auto value = saved->get<MarkerSettings>();
                // Upstream's old scan-only document used scanOnEnter for automatic scans.
                // Local documents also contain HUD settings, where it controls a short display.
                if (!saved->contains("autoScan") && saved->contains("scanOnEnter") &&
                    !saved->contains("custom") && !saved->contains("rangeMeters") && !saved->contains("scanSeconds") &&
                    !saved->contains("alwaysOn") && !saved->contains("scanHotkey") && !saved->contains("alwaysHotkey"))
                    value.autoScan = value.scanOnEnter != 0;
                if (!Range(value.rangeMeters, 50, 10000) || !Range(value.scanSeconds, 2, 60))
                    throw std::invalid_argument("Invalid marker display range");
                settings_ = value;
                if (saved->contains("riderSubject")) Save();
            }
        } catch (...) {
            const auto core = Query<CabbirdCoreServiceV1>(host, CABBIRD_CORE_SERVICE_V1_ID);
            if (core && core->log) core->log(core->user, CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                StringView(text.Text("log.settings", "Special Kibo Markers: invalid settings, using defaults")));
        }
        const auto bound = keys_.Bind(host, text, {
            {"scan", "action.scan", "Show temporarily", {}, {}, [this] {
                std::scoped_lock lock(mutex_);
                if (settings_.custom) requested_ = true;
            }},
            {"always", "action.always", "Toggle persistent markers", {}, {}, [this] {
                std::scoped_lock lock(mutex_);
                if (!settings_.custom) return;
                settings_.alwaysOn ^= 1;
                Save();
            }}
        });
        if (Succeeded(bound)) ApplyBindings();
        return bound;
    }

    void Update() {
        // Run one last pass after disabling the mode to release registered keys.
        if (keysActive_.load() || releaseKeys_.exchange(false)) keys_.Update();
    }
    bool MapTeleport() {
        std::scoped_lock lock(mutex_);
        return settings_.mapTeleport;
    }
    bool AutomaticScan() {
        std::scoped_lock lock(mutex_);
        return settings_.autoScan;
    }
    float DesiredRange(bool ready, bool refresh) {
        std::scoped_lock lock(mutex_);
        const bool once = std::exchange(requested_, false);
        return policy_.Tick(MarkerDisplay::Clock::now(), ready, settings_, refresh || once);
    }
    void CancelCapture() { keys_.CancelCapture(); }
    bool Stop() noexcept {
        requested_ = false;
        const bool keys = keys_.Stop();
        return config_.Stop() && keys;
    }
    void Draw(const CabbirdUiServiceV1* ui) {
        using cabbird::sdk::StringView;
        std::scoped_lock lock(mutex_);
        const auto previous = settings_;
        int automatic = settings_.autoScan;
        if (ui->checkbox(ui->user, StringView(text_->Text("option.auto",
                "Scan automatically on map entry")), &automatic))
            settings_.autoScan = automatic != 0;
        int teleport = settings_.mapTeleport;
        if (ui->checkbox(ui->user, StringView(text_->Text("option.map-teleport",
                "Big map click teleport (Alt + left click)")), &teleport))
            settings_.mapTeleport = teleport != 0;
        if (ui->checkbox(ui->user, StringView(text_->Text("settings.custom", "Custom marker display")), &settings_.custom)) {
            requested_ = false;
            ApplyBindings();
        }
        if (settings_.custom) {
            ui->slider_float(ui->user, StringView(text_->Text("settings.range", "Marker distance (m)")),
                             &settings_.rangeMeters, 50.f, 10000.f);
            ui->checkbox(ui->user, StringView(text_->Text("settings.always-on", "Keep markers visible")), &settings_.alwaysOn);
            if (!settings_.alwaysOn) {
                ui->slider_float(ui->user, StringView(text_->Text("settings.scan-seconds", "Display time (s)")),
                                 &settings_.scanSeconds, 2.f, 60.f);
                ui->checkbox(ui->user, StringView(text_->Text("settings.scan-on-enter", "Show for 3 seconds on world entry")),
                             &settings_.scanOnEnter);
                if (ui->button(ui->user, StringView(text_->Text("action.scan", "Show temporarily")), 0, 0))
                    requested_ = true;
            }
            ui->separator(ui->user);
            keys_.Draw(ui);
            ReadBinding("scan", settings_.scanHotkey, settings_.scanHotkeyModifiers);
            ReadBinding("always", settings_.alwaysHotkey, settings_.alwaysHotkeyModifiers);
        }
        if (settings_ != previous) Save();
        if (saveFailed_) {
            ui->text(ui->user, StringView(text_->Text("error.save", "Could not save marker settings")));
            if (ui->button(ui->user, StringView(text_->Text("action.retry-save", "Retry saving")), 0, 0)) Save();
        }
    }

private:
    // The legacy document orders Ctrl, Alt, Shift. The input ABI orders Shift, Ctrl, Alt.
    static Hotkeys::Binding LegacyBinding(std::uint32_t key, std::uint32_t mask) {
        const auto modifiers = ((mask & 1) ? CABBIRD_INPUT_MODIFIER_V1_CONTROL : 0u) |
            ((mask & 2) ? CABBIRD_INPUT_MODIFIER_V1_ALT : 0u) |
            ((mask & 4) ? CABBIRD_INPUT_MODIFIER_V1_SHIFT : 0u) |
            ((mask & 8) ? CABBIRD_INPUT_MODIFIER_V1_SUPER : 0u);
        const Hotkeys::Binding value{key, modifiers};
        return key && Hotkeys::ValidBinding(value, false) ? value : Hotkeys::Binding{};
    }
    void ReadBinding(std::string_view id, std::uint32_t& key, std::uint32_t& mask) {
        if (const auto binding = keys_.GetBinding(id)) {
            key = binding->virtual_key;
            const auto mods = binding->modifiers;
            mask = ((mods & CABBIRD_INPUT_MODIFIER_V1_CONTROL) ? 1u : 0u) |
                ((mods & CABBIRD_INPUT_MODIFIER_V1_ALT) ? 2u : 0u) |
                ((mods & CABBIRD_INPUT_MODIFIER_V1_SHIFT) ? 4u : 0u) |
                ((mods & CABBIRD_INPUT_MODIFIER_V1_SUPER) ? 8u : 0u);
        }
    }
    void ApplyBindings() {
        keys_.CancelCapture();
        keys_.SetBinding("scan", settings_.custom ? LegacyBinding(settings_.scanHotkey, settings_.scanHotkeyModifiers)
                                                  : Hotkeys::Binding{});
        keys_.SetBinding("always", settings_.custom ? LegacyBinding(settings_.alwaysHotkey, settings_.alwaysHotkeyModifiers)
                                                    : Hotkeys::Binding{});
        keysActive_.store(settings_.custom != 0);
        if (!settings_.custom) releaseKeys_.store(true);
    }
    void Save() { saveFailed_ = !config_.Queue(Json(settings_)); }

    cabbird::sdk::Localizer* text_{};
    cabbird::plugins::ConfigStore config_;
    Hotkeys keys_;
    std::mutex mutex_;
    MarkerSettings settings_;
    MarkerDisplay policy_;
    std::atomic_bool keysActive_{}, releaseKeys_{};
    bool requested_{}, saveFailed_{};
};
} // namespace special_kibo
