#pragma once

#include <string>
#include <vector>

namespace cabbird::launcher {

struct ModHotkey final {
    std::string key, description, source;
};

struct ModUsage final {
    std::vector<std::string> engines;
    std::string engine_status{"unknown"}, engine_evidence;
    std::vector<ModHotkey> hotkeys;
    std::string hotkey_status{"unknown"};
    bool files_inspected{};
};

} // namespace cabbird::launcher
