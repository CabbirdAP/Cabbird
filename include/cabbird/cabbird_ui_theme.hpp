#pragma once
#include <abc/platform_ui_theme.hpp>
#include <utility>
namespace cabbird {
using CabbirdUiPalette = abc::PlatformUiPalette;
using CabbirdUiColor = abc::PlatformUiColor;
using CabbirdUiCustomColors = abc::PlatformUiCustomColors;
using CabbirdUiThemeColors = abc::PlatformUiThemeColors;
using CabbirdUiFontBake = abc::PlatformUiFontBake;
using CabbirdUiFontRetention = abc::PlatformUiFontRetention;
inline constexpr float kCabbirdUiSurfaceAlphaMinimum = abc::kPlatformUiSurfaceAlphaMinimum;
inline void SetCabbirdUiPalette(CabbirdUiPalette palette) noexcept { abc::SetPlatformUiPalette(palette); }
inline CabbirdUiPalette GetCabbirdUiPalette() noexcept { return abc::GetPlatformUiPalette(); }
inline void SetCabbirdUiCustomColors(const CabbirdUiCustomColors& colors) noexcept { abc::SetPlatformUiCustomColors(colors); }
inline const CabbirdUiCustomColors& GetCabbirdUiCustomColors() noexcept { return abc::GetPlatformUiCustomColors(); }
inline void SetCabbirdUiSurfaceAlpha(float alpha) noexcept { abc::SetPlatformUiSurfaceAlpha(alpha); }
inline float GetCabbirdUiSurfaceAlpha() noexcept { return abc::GetPlatformUiSurfaceAlpha(); }
inline CabbirdUiColor CabbirdUiSurfaceColor() noexcept { return abc::PlatformUiSurfaceColor(); }
inline const CabbirdUiThemeColors& CabbirdUiTheme() noexcept { return abc::PlatformUiTheme(); }
inline CabbirdUiPalette ParseCabbirdUiPalette(std::string_view value) noexcept { return abc::ParsePlatformUiPalette(value); }
using abc::ToString;
inline void SetCabbirdUiRuntimeRoot(std::filesystem::path root) noexcept { abc::SetPlatformUiRuntimeRoot(root); }
inline const std::filesystem::path& CabbirdUiRuntimeRoot() noexcept { return abc::PlatformUiRuntimeRoot(); }
inline void ApplyCabbirdUiStyle() noexcept { abc::ApplyPlatformUiStyle(); }
inline bool ConfigureCabbirdUiFontAtlas(
    const std::filesystem::path& runtime_root = {}) noexcept { return abc::ConfigurePlatformUiFontAtlas(runtime_root); }
inline bool ConfigureCabbirdUiFontAtlas(
    const std::filesystem::path& runtime_root, const CabbirdUiFontBake& bake) noexcept { return abc::ConfigurePlatformUiFontAtlas(runtime_root, bake); }
inline bool PrepareCabbirdUiFontSources(
    const std::filesystem::path& runtime_root = {}) noexcept { return abc::PreparePlatformUiFontSources(runtime_root); }
inline bool ConfigureCabbirdUiFontAtlasFromMemory(
    const std::filesystem::path& runtime_root = {},
    const CabbirdUiFontBake& bake = {}) noexcept { return abc::ConfigurePlatformUiFontAtlasFromMemory(runtime_root, bake); }
inline void ReleaseCabbirdUiFontAtlas(CabbirdUiFontRetention retention) noexcept { abc::ReleasePlatformUiFontAtlas(retention); }
inline bool ApplyCabbirdUiFontScale(float scale) noexcept { return abc::ApplyPlatformUiFontScale(scale); }
inline float CabbirdUiBaseFontSize() noexcept { return abc::PlatformUiBaseFontSize(); }
inline ::ImFont* CabbirdUiFontForScale(float scale) noexcept { return abc::PlatformUiFontForScale(scale); }
inline ::ImFont* CabbirdUiFontForPixelSize(float size_pixels) noexcept { return abc::PlatformUiFontForPixelSize(size_pixels); }
}
