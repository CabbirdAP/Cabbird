#pragma once

#include "cabbird/i18n.hpp"

#include <array>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

namespace cabbird::launcher {
namespace mod_usage_display_detail {

using Phrase = std::pair<std::string_view, MessageId>;

inline std::string Format(const Translator& translator, MessageId id, std::string_view value) {
    const std::array arguments{value};
    return translator.Format(id, arguments);
}

inline std::string Exact(std::string_view text, const Translator& translator,
    std::initializer_list<Phrase> phrases) {
    for (const auto& [source, id] : phrases) {
        if (text == source) return std::string(translator.Text(id));
    }
    return std::string(text);
}

inline std::string KeyAtom(std::string_view text, const Translator& translator) {
    if (text.size() == 4 && text.starts_with("XB_") &&
            std::string_view("ABXY").find(text.back()) != std::string_view::npos) {
        return Format(translator, MessageId::LauncherModsTextKeyXboxButton, text.substr(3));
    }
    if (text.starts_with("not ")) {
        return Format(translator, MessageId::LauncherModsTextKeyWithout, KeyAtom(text.substr(4), translator));
    }
    if (text.starts_with("Numpad") && text.size() > 6) {
        auto number = text.substr(6);
        while (number.starts_with(' ')) number.remove_prefix(1);
        return Format(translator, MessageId::LauncherModsTextKeyNumpad, number);
    }
    return Exact(text, translator, {
        {"Right", MessageId::LauncherModsTextKeyRight}, {"Left", MessageId::LauncherModsTextKeyLeft},
        {"Up", MessageId::LauncherModsTextKeyUp}, {"Down", MessageId::LauncherModsTextKeyDown},
        {"Space", MessageId::LauncherModsTextKeySpace}, {"Enter", MessageId::LauncherModsTextKeyEnter},
        {"Esc", MessageId::LauncherModsTextKeyEsc}, {"Tab", MessageId::LauncherModsTextKeyTab},
        {"Backspace", MessageId::LauncherModsTextKeyBackspace}, {"Delete", MessageId::LauncherModsTextKeyDelete},
        {"Insert", MessageId::LauncherModsTextKeyInsert}, {"Home", MessageId::LauncherModsTextKeyHome},
        {"End", MessageId::LauncherModsTextKeyEnd}, {"PageUp", MessageId::LauncherModsTextKeyPageUp},
        {"PageDown", MessageId::LauncherModsTextKeyPageDown}, {"LeftShift", MessageId::LauncherModsTextKeyLeftShift},
        {"Left Shift", MessageId::LauncherModsTextKeyLeftShift}, {"Right Shift", MessageId::LauncherModsTextKeyRightShift},
        {"Left Ctrl", MessageId::LauncherModsTextKeyLeftCtrl}, {"Right Ctrl", MessageId::LauncherModsTextKeyRightCtrl},
        {"Left Alt", MessageId::LauncherModsTextKeyLeftAlt}, {"Right Alt", MessageId::LauncherModsTextKeyRightAlt},
        {"RightShift", MessageId::LauncherModsTextKeyRightShift}, {"LeftCtrl", MessageId::LauncherModsTextKeyLeftCtrl},
        {"RightCtrl", MessageId::LauncherModsTextKeyRightCtrl}, {"LeftAlt", MessageId::LauncherModsTextKeyLeftAlt},
        {"RightAlt", MessageId::LauncherModsTextKeyRightAlt}, {"Mouse", MessageId::LauncherModsTextKeyMouse},
        {"Mouse1", MessageId::LauncherModsTextKeyMouse1}, {"Mouse2", MessageId::LauncherModsTextKeyMouse2},
        {"Mouse3", MessageId::LauncherModsTextKeyMouse3}, {"Mouse4", MessageId::LauncherModsTextKeyMouse4},
        {"Mouse5", MessageId::LauncherModsTextKeyMouse5},
    });
}

inline std::string DescriptionPart(std::string_view text, const Translator& translator) {
    if (text.starts_with("if ")) return Format(translator, MessageId::LauncherModsTextCondition, text.substr(3));
    if (text.ends_with(" (default)")) {
        return Format(translator, MessageId::LauncherModsTextDefault, text.substr(0, text.size() - 10));
    }
    constexpr std::string_view unity_modifier = "Unity InputSystem modifier condition: ";
    constexpr std::string_view unity_component = "Unity InputSystem input component: ";
    if (text.starts_with(unity_modifier)) {
        return Format(translator, MessageId::LauncherModsTextUnityModifier, text.substr(unity_modifier.size()));
    }
    if (text.starts_with(unity_component)) {
        return Format(translator, MessageId::LauncherModsTextUnityComponent, text.substr(unity_component.size()));
    }
    // These are known labels produced by the scanner or recorded from the
    // public package. Unknown section identifiers and author wording stay intact.
    return Exact(text, translator, {
        {"cycle", MessageId::LauncherModsTextCycle}, {"reverse cycle", MessageId::LauncherModsTextReverseCycle},
        {"hold", MessageId::LauncherModsTextHold}, {"activate", MessageId::LauncherModsTextActivate},
        {"toggle", MessageId::LauncherModsTextToggle}, {"Lua input", MessageId::LauncherModsTextLuaInput},
        {"Lua modifier condition; not an independent switch key", MessageId::LauncherModsTextLuaModifier},
        {"Lua input component (mouse button); action depends on MOD logic", MessageId::LauncherModsTextLuaMouse},
        {"Cycle MOD appearance", MessageId::LauncherModsTextCycleAppearance},
        {"Toggle all UI; default configurable in MOD settings", MessageId::LauncherModsTextToggleAllUi},
        {"Toggle free camera", MessageId::LauncherModsTextFreeCamera},
        {"Move forward / back / left / right", MessageId::LauncherModsTextMoveHorizontal},
        {"Move up", MessageId::LauncherModsTextMoveUp}, {"Move down", MessageId::LauncherModsTextMoveDown},
        {"Look around", MessageId::LauncherModsTextLookAround}, {"Open toggle panel", MessageId::LauncherModsTextOpenPanel},
        {"Pull skirt lightly / drag chest in character outfit preview", MessageId::LauncherModsTextPullSkirtChest},
        {"Pull skirt strongly", MessageId::LauncherModsTextPullSkirtStrong},
        {"Pull hips lightly", MessageId::LauncherModsTextPullHipsLight},
        {"ToggleMods", MessageId::LauncherModsTextToggleMods},
        {"XYSWToggle", MessageId::LauncherModsTextToggleMods},
        {"XYB3UIOpen", MessageId::LauncherModsTextToggleUi}, {"XYB3UIClick", MessageId::LauncherModsTextClickUi},
        {"SSMTUIToggle", MessageId::LauncherModsTextToggleUi}, {"SSMTUIMouse", MessageId::LauncherModsTextClickUi},
        {"LurukaJPswimsuitSSMTUIToggle", MessageId::LauncherModsTextToggleUi},
        {"LurukaJPswimsuitSSMTUIMouse", MessageId::LauncherModsTextClickUi},
        {"LurukaBunnySSMTUIToggle", MessageId::LauncherModsTextToggleUi},
        {"LurukaBunnySSMTUIMouse", MessageId::LauncherModsTextClickUi},
        {"Stockings", MessageId::LauncherModsTextStockings}, {"Gem", MessageId::LauncherModsTextGem},
        {"LeftGlove", MessageId::LauncherModsTextLeftGlove}, {"RightGlove", MessageId::LauncherModsTextRightGlove},
        {"Tail", MessageId::LauncherModsTextTail}, {"tail", MessageId::LauncherModsTextTail},
        {"DairyTail", MessageId::LauncherModsTextTail}, {"Boots", MessageId::LauncherModsTextBoots},
        {"Liner", MessageId::LauncherModsTextLiner}, {"Gloves", MessageId::LauncherModsTextGloves},
        {"Top", MessageId::LauncherModsTextTop}, {"Neck", MessageId::LauncherModsTextNeck},
        {"HideMajorNotification", MessageId::LauncherModsTextHideMajorNotification},
        {"ToggleUserGuide", MessageId::LauncherModsTextToggleUserGuide},
        {"ToggleHuntingModeGuide", MessageId::LauncherModsTextToggleHuntingGuide},
        {"HideNotification", MessageId::LauncherModsTextHideNotification},
        {"MapleMaster", MessageId::LauncherModsTextToggleMods}, {"MapleCoat", MessageId::LauncherModsTextCoat},
        {"MaplePumps", MessageId::LauncherModsTextPumps}, {"MaplePonytail", MessageId::LauncherModsTextPonytail},
        {"MapleHips", MessageId::LauncherModsTextHips},
        {"MapleSilk", MessageId::LauncherModsTextGloss},
        {"CPL719_mode", MessageId::LauncherModsTextMode}, {"CPL719_top", MessageId::LauncherModsTextTop},
        {"CPL719_pants", MessageId::LauncherModsTextPants}, {"CPL719_gloves", MessageId::LauncherModsTextGloves},
        {"CPL719_boots", MessageId::LauncherModsTextBoots}, {"CPL719_jacket", MessageId::LauncherModsTextJacket},
        {"CPL719_skirt", MessageId::LauncherModsTextSkirt}, {"CPL719_arms", MessageId::LauncherModsTextArms},
        {"CPL719_heels", MessageId::LauncherModsTextHeels}, {"CPL719_liner", MessageId::LauncherModsTextLiner},
        {"CPL719_left", MessageId::LauncherModsTextLeftAccessory}, {"CPL719_right", MessageId::LauncherModsTextRightAccessory},
        {"CPL719_sync", MessageId::LauncherModsTextSync}, {"CPL719_palette", MessageId::LauncherModsTextPalette},
        {"CPL719_Menu", MessageId::LauncherModsTextToggleUi}, {"CPL719_Mouse", MessageId::LauncherModsTextClickUi},
    });
}

} // namespace mod_usage_display_detail

// Localization is applied only at display time. Imports, source metadata,
// key matching and expressions retain the original package text.
inline std::string ModKeyDisplay(std::string_view text, const Translator& translator) {
    using namespace mod_usage_display_detail;
    constexpr std::string_view exact_suffix = " (no modifiers)";
    if (text.ends_with(exact_suffix)) {
        return Format(translator, MessageId::LauncherModsTextKeyExact,
            ModKeyDisplay(text.substr(0, text.size() - exact_suffix.size()), translator));
    }
    // Split only the scanner's delimiters; '+' and '/' can themselves be keys.
    for (const auto separator : {std::string_view(" + "), std::string_view(" / ")}) {
        const auto split = text.find(separator);
        if (split != std::string_view::npos) {
            return ModKeyDisplay(text.substr(0, split), translator) + std::string(separator) +
                ModKeyDisplay(text.substr(split + separator.size()), translator);
        }
    }
    if (text.ends_with(" drag")) {
        return Format(translator, MessageId::LauncherModsTextKeyDrag,
            ModKeyDisplay(text.substr(0, text.size() - 5), translator));
    }
    return KeyAtom(text, translator);
}

inline std::string ModDescriptionDisplay(std::string_view text, const Translator& translator) {
    using namespace mod_usage_display_detail;
    const auto context_end = text.find(": ");
    if (context_end != std::string_view::npos) {
        const auto context = text.substr(0, context_end);
        if (context.ends_with(".zip") || context.ends_with(".rar") || context.ends_with(".7z")) {
            return std::string(text.substr(0, context_end + 2)) + ModDescriptionDisplay(text.substr(context_end + 2), translator);
        }
    }
    std::string result;
    constexpr std::string_view separator = " | ";
    while (!text.empty()) {
        const auto split = text.find(separator);
        result += DescriptionPart(text.substr(0, split), translator);
        if (split == std::string_view::npos) break;
        result += separator;
        text.remove_prefix(split + separator.size());
    }
    return result;
}

inline std::string ModEngineEvidenceDisplay(std::string_view text, const Translator& translator) {
    using namespace mod_usage_display_detail;
    constexpr Phrase phrases[] = {
        {"Author specifies ReShade-Launcher built-in Azur Promilia loader", MessageId::LauncherModsTextEngineReShade},
        {"Author requires AzurLua; each listed engine includes AzurLua", MessageId::LauncherModsTextEngineAzurLuaAuthor},
        {"Author specifies SSMT / APMI standalone framework; see original page", MessageId::LauncherModsTextEngineSsmtAuthor},
        {"Standalone CameraFadeFix executable; no Cabbird loader-engine profile applies", MessageId::LauncherModsTextEngineStandalone},
        {"3DMigoto INI package; no engine-specific namespace requirement found", MessageId::LauncherModsTextEngineMigoto},
        {"APMIv1 namespace referenced by MOD configuration", MessageId::LauncherModsTextEngineApmiV1},
        {"APMI framework namespace referenced by MOD configuration", MessageId::LauncherModsTextEngineApmi},
        {"AzurLua package; AzurLua bootstrap is included in each listed engine", MessageId::LauncherModsTextEngineAzurLuaConfig},
        {"Client resource replacement package; not a loader-engine MOD (see original page)", MessageId::LauncherModsTextEngineResource},
        {"APMI (no specific engine profile stated)", MessageId::LauncherModsTextEngineApmiUnspecified},
        {"Engine requirement not confirmed from available package text", MessageId::LauncherModsTextEngineUnconfirmed},
    };
    std::string result;
    for (std::size_t offset = 0; offset < text.size();) {
        bool matched = false;
        const bool phrase_start = offset == 0 || text[offset - 1] == '\n' ||
            (offset >= 2 && (text.substr(offset - 2, 2) == ": " || text.substr(offset - 2, 2) == "; "));
        if (phrase_start) {
            for (const auto& [source, id] : phrases) {
                if (!text.substr(offset).starts_with(source)) continue;
                result += translator.Text(id);
                offset += source.size();
                matched = true;
                break;
            }
        }
        if (!matched) result += text[offset++];
    }
    return result;
}

} // namespace cabbird::launcher
