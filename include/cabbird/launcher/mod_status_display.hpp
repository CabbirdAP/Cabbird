#pragma once

#include "cabbird/i18n.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace cabbird::launcher {
namespace mod_status_detail {

inline std::optional<std::string> KnownMessage(std::string_view text, const Translator& translator) {
    struct Exact { std::string_view source; MessageId id; };
    // Exact protocol/vendor messages only: user filenames and paths are never translated.
    constexpr Exact exact[] = {
        {"Select the game directory before reloading MODs", MessageId::LauncherModsStatusSelectGame},
        {"MODs are deployed and will load on the next MOD launch", MessageId::LauncherModsStatusNextLaunch},
        {"The selected game and this MOD loader could not be verified; restart with Cabbird + MOD to load the imported MODs", MessageId::LauncherModsStatusUnverifiedGame},
        {"The verified MOD game has no target window; return to the game and retry", MessageId::LauncherModsStatusNoWindow},
        {"MOD reload input could not be sent", MessageId::LauncherModsStatusReloadFailed},
        {"3DMigoto reload requested; AzurLua changes require restarting the game", MessageId::LauncherModsStatusLuaRestart},
        {"MOD reload requested; return to the game to check the result", MessageId::LauncherModsStatusReloadSent},
        {"The reload key could not be sent; try running the manager as administrator", MessageId::LauncherModsStatusSendFailed},
        {"The game is not running; start it before reloading MODs", MessageId::LauncherModsStatusNotRunning},
        {"MOD download cancelled", MessageId::LauncherModsStatusDownloadCancelled},
        {"GameBanana download failed or was cancelled", MessageId::LauncherModsStatusDownloadFailed},
        {"The downloaded attachment is incomplete; retry the download", MessageId::LauncherModsStatusDownloadIncomplete},
        {"The server did not return the requested archive", MessageId::LauncherModsStatusNotArchive},
        {"This attachment cannot be imported directly; open its original page", MessageId::LauncherModsStatusNotImportable},
        {"The selected MOD engine is not installed", MessageId::LauncherModsStatusEngineMissing},
        {"The selected MOD no longer exists in the repository", MessageId::LauncherModsStatusModMissing},
        {"This MOD requirement needs manual installation", MessageId::LauncherModsStatusManualRequirement},
        {"The selected engine has no bundled package for this requirement", MessageId::LauncherModsStatusRequirementMissing},
        {"The bundled requirement has no recognized MOD package", MessageId::LauncherModsStatusRequirementInvalid},
        {"The existing requirement could not be enabled", MessageId::LauncherModsStatusRequirementEnable},
        {"MOD operation cancelled", MessageId::LauncherModsStatusOperationCancelled},
        {"MOD launch cancelled", MessageId::LauncherModsStatusLaunchCancelled},
        {"MOD launch failed", MessageId::LauncherModsStatusLaunchFailed},
        {"The game exited during MOD launch", MessageId::LauncherModsStatusGameExited},
        {"AzurModManager did not return a valid result", MessageId::LauncherModsStatusInvalidResult},
        {"Cannot wait for AzurModManager", MessageId::LauncherModsStatusWaitFailed},
        {"Cannot read AzurModManager exit status", MessageId::LauncherModsStatusExitStatusFailed},
        {"GameBanana request cancelled", MessageId::LauncherModsStatusRequestCancelled},
        {"GameBanana returned no valid JSON response", MessageId::LauncherModsStatusInvalidResponse},
        {"GameBanana MOD list has no records array", MessageId::LauncherModsStatusInvalidCatalog},
        {"GameBanana repeated a page before the catalog was complete", MessageId::LauncherModsStatusRepeatedPage},
        {"This submission is unavailable or does not belong to Azur Promilia", MessageId::LauncherModsStatusUnavailable},
        {"Cannot open the original MOD page", MessageId::LauncherModsStatusOpenPageFailed},
        {"No recognized MOD was found; select a folder containing mod.ini", MessageId::LauncherModsStatusNoMod},
        {"Extracting RAR requires WinRAR or 7-Zip; neither was found", MessageId::LauncherModsStatusNoRarExtractor},
        {"Extracting 7z requires 7-Zip; it was not found", MessageId::LauncherModsStatusNo7zExtractor},
        {"The MOD directory is too deeply nested for engine compatibility inspection", MessageId::LauncherModsStatusNestedCompatibility},
        {"Close the game before changing the MOD engine", MessageId::LauncherModsEngineRestart},
        {"\u53d1\u9001\u6309\u952e\u5931\u8d25\u3002\u53ef\u80fd\u662f\u6743\u9650\u95ee\u9898\u2014\u2014\u8bd5\u8bd5\u7528\u7ba1\u7406\u5458\u8eab\u4efd\u8fd0\u884c\u7ba1\u7406\u5668\u3002", MessageId::LauncherModsStatusSendFailed},
        {"\u6e38\u620f\u6ca1\u6709\u5728\u8fd0\u884c\u3002\u542f\u52a8\u6e38\u620f\u540e\u624d\u80fd\u70ed\u91cd\u8f7d Mod\u3002", MessageId::LauncherModsStatusNotRunning},
        {"\u6ca1\u627e\u5230 mod\uff08\u9700\u8981\u4e00\u4e2a\u542b mod.ini \u7684\u6587\u4ef6\u5939\uff09", MessageId::LauncherModsStatusNoMod},
        {"\u6ca1\u627e\u5230 mod\uff08\u9700\u8981\u542b mod.ini \u7684\u6587\u4ef6\u5939\uff09", MessageId::LauncherModsStatusNoMod},
        {"\u89e3\u538b rar \u9700\u8981\u5b89\u88c5 WinRAR \u6216 7-Zip\uff0c\u5f53\u524d\u90fd\u6ca1\u627e\u5230", MessageId::LauncherModsStatusNoRarExtractor},
        {"\u89e3\u538b 7z \u9700\u8981\u5b89\u88c5 7-Zip\uff0c\u5f53\u524d\u6ca1\u627e\u5230", MessageId::LauncherModsStatusNo7zExtractor},
    };
    for (const auto& entry : exact) if (text == entry.source) return std::string(translator.Text(entry.id));
    constexpr std::pair<std::string_view, MessageId> framework_messages[] = {
        {"Bundled APMIv1 framework differs from the selected engine Core: ", MessageId::LauncherModsStatusFrameworkDiffers},
        {"The framework deployment contains an existing disabled copy: ", MessageId::LauncherModsStatusFrameworkCopy},
        {"The installed MOD engines do not support the enabled MOD configuration: ", MessageId::LauncherModsStatusEngineFeatures},
        {"Unresolved shared shader conflicts: ", MessageId::LauncherModsStatusShaderConflicts},
        {"Conflicting shared shader filter values: ", MessageId::LauncherModsStatusShaderTags},
        {"Enabled MOD requires the APMI v1 engine: ", MessageId::LauncherModsStatusNeedsApmiV1},
    };
    for (const auto& [prefix, id] : framework_messages) {
        if (text.starts_with(prefix)) {
            const std::array<std::string_view, 1> args{text.substr(prefix.size())};
            return translator.Format(id, args);
        }
    }
    struct Format { std::string_view prefix, suffix; MessageId id; };
    constexpr Format formats[] = {
        {"Cannot save the downloaded MOD (Windows error ", ")", MessageId::LauncherModsStatusSaveFailed},
        {"Cannot start AzurModManager (Windows error ", ")", MessageId::LauncherModsStatusStartFailed},
        {"Cannot open AzurModManager (Windows error ", ")", MessageId::LauncherModsStatusOpenFailed},
        {"Cannot open the MOD directory (Windows error ", ")", MessageId::LauncherModsStatusOpenDirectoryFailed},
    };
    for (const auto& entry : formats) {
        if (!text.starts_with(entry.prefix) || !text.ends_with(entry.suffix) ||
                text.size() < entry.prefix.size() + entry.suffix.size()) continue;
        const auto code = text.substr(entry.prefix.size(), text.size() - entry.prefix.size() - entry.suffix.size());
        if (code.empty() || !std::ranges::all_of(code, [](char c) { return c >= '0' && c <= '9'; })) continue;
        const std::array<std::string_view, 1> args{code};
        return translator.Format(entry.id, args);
    }
    return std::nullopt;
}

} // namespace mod_status_detail

// Resolve on display so changing language also updates an already completed import.
[[nodiscard]] inline std::string LocalizeModStatus(std::string_view text, const Translator& translator) {
    std::string result;
    while (!text.empty()) {
        const auto newline = text.find('\n');
        auto line = text.substr(0, newline);
        const bool cr = line.ends_with('\r');
        if (cr) line.remove_suffix(1);
        auto translated = mod_status_detail::KnownMessage(line, translator);
        if (!translated) {
            // Catalog errors prepend the untouched source filename/path and ": ".
            const auto separator = line.rfind(": ");
            if (separator != std::string_view::npos) {
                if (auto detail = mod_status_detail::KnownMessage(line.substr(separator + 2), translator))
                    translated = std::string(line.substr(0, separator + 2)) + *detail;
            }
        }
        result += translated ? *translated : std::string(line);
        if (cr) result += '\r';
        if (newline == std::string_view::npos) break;
        result += '\n';
        text.remove_prefix(newline + 1);
    }
    return result;
}

} // namespace cabbird::launcher
