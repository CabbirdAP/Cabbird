#pragma once

#include "cabbird/sdk/cpp.hpp"
#include "cabbird/sdk/services/ui.h"

#include <cstddef>
#include <string_view>

namespace cabbird::plugins {

// Let the host account for controls above the list, including wrapped labels.
// Reserve room for closing tab bars and any controls that follow. When those
// already fill the window, the parent still scrolls to a usable child.
// As with begin_child, always call end_child, even when the return is false.
inline bool BeginResponsiveList(const CabbirdUiServiceV1* ui, std::string_view id, int tabDepth = 2,
                                float footerHeight = 0.f) {
    constexpr float minHeight = 192.f;
    const bool constrained = ui->struct_size >= offsetof(CabbirdUiServiceV1, set_next_window_size_constraints)
                                             + sizeof(ui->set_next_window_size_constraints)
                          && ui->set_next_window_size_constraints;
    if (constrained) ui->set_next_window_size_constraints(ui->user, 0, minHeight, 0, 0);
    const float reserved = (tabDepth > 0 ? 15.f * tabDepth : 1.f) + footerHeight;
    return ui->begin_child(ui->user, sdk::StringView(id), 0, constrained ? -reserved : minHeight, 0) != 0;
}

} // namespace cabbird::plugins
