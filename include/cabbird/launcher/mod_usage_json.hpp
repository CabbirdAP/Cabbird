#pragma once

#include "cabbird/launcher/mod_usage.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <string_view>

namespace cabbird::launcher {

inline ModUsage ReadModUsage(const nlohmann::json& value) {
    ModUsage result;
    if (!value.is_object()) return result;
    const auto text = [&value](const char* key) {
        const auto found = value.find(key);
        return found != value.end() && found->is_string() ? found->get<std::string>() : std::string{};
    };
    const auto engines = value.find("engines");
    if (engines != value.end() && engines->is_array()) {
        for (const auto& entry : *engines) {
            if (!entry.is_string()) continue;
            const auto id = entry.get<std::string>();
            if ((id == "bundled" || id == "ssmt-apmi" || id == "apmiv1" || id == "reshade-apmi") &&
                std::find(result.engines.begin(), result.engines.end(), id) == result.engines.end()) {
                result.engines.push_back(id);
            }
        }
    }
    const auto engine_status = text("engineStatus");
    if (engine_status == "author" || engine_status == "config") result.engine_status = engine_status;
    result.engine_evidence = text("engineEvidence");
    const auto hotkeys = value.find("hotkeys");
    if (hotkeys != value.end() && hotkeys->is_array()) {
        for (const auto& entry : *hotkeys) {
            if (!entry.is_object()) continue;
            const auto field = [&entry](const char* key) {
                const auto found = entry.find(key);
                return found != entry.end() && found->is_string() ? found->get<std::string>() : std::string{};
            };
            ModHotkey key{field("key"), field("description"), field("source")};
            if (!key.key.empty()) result.hotkeys.push_back(std::move(key));
        }
    }
    const auto hotkey_status = text("hotkeyStatus");
    for (const std::string_view known : {"verified", "author", "none", "partial", "unknown"}) {
        if (hotkey_status == known) result.hotkey_status = hotkey_status;
    }
    const auto inspected = value.find("filesInspected");
    result.files_inspected = inspected != value.end() && inspected->is_boolean() && inspected->get<bool>();
    return result;
}

inline nlohmann::json WriteModUsage(const ModUsage& value) {
    auto hotkeys = nlohmann::json::array();
    for (const auto& key : value.hotkeys) {
        hotkeys.push_back({{"key", key.key}, {"description", key.description}, {"source", key.source}});
    }
    return {{"engines", value.engines}, {"engineStatus", value.engine_status},
        {"engineEvidence", value.engine_evidence}, {"hotkeys", std::move(hotkeys)},
        {"hotkeyStatus", value.hotkey_status}, {"filesInspected", value.files_inspected}};
}

} // namespace cabbird::launcher
