#pragma once

#include "cabbird/sdk/services/ui.h"

#include <cstddef>
#include <cstdint>

namespace cabbird::plugins {

// The v1.7.0 UI table ends at item_pointer. Later optional operations,
// including window bounds and HUD layering, check their own fields at use.
inline constexpr std::size_t kUiPrefixBytes =
    offsetof(CabbirdUiServiceV1, item_pointer) + sizeof(CabbirdUiServiceV1::item_pointer);

// Hosts predating get_window_rect reject the extended table flag entirely.
template<class Ui>
inline constexpr std::uint32_t DataTableFlags(const Ui& ui, std::uint32_t fallback = 0) noexcept {
    if constexpr (requires { ui.get_window_rect; }) {
        if (ui.struct_size >= offsetof(Ui, get_window_rect) + sizeof(ui.get_window_rect))
            return 1u << 2u; // CABBIRD_UI_TABLE_V1_SCROLLABLE_DATA on extended hosts only
    }
    return fallback;
}

// Keep the existing full size requirement for all other service types.
template<class Service>
inline constexpr std::size_t kRequiredServiceBytes = sizeof(Service);
template<>
inline constexpr std::size_t kRequiredServiceBytes<CabbirdUiServiceV1> = kUiPrefixBytes;

} // namespace cabbird::plugins
