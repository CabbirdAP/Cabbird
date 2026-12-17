#pragma once

// Shared responsive card grid for the workshop, cooking and mill tabs.
#include "cabbird/plugin_support/spatial.hpp"
#include "cabbird/sdk/services/ui.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>

namespace cabbird::plugins::ui_items {
// A target is seven digits wide whatever the window is: the field no longer stretches.
inline constexpr float kNumberWidth = 88.f;

// As many columns as the window has room for, never one long list on a wide window.
inline int Columns(const CabbirdUiServiceV1* ui, float card_width) {
    float width = 760.f, height = 0.f;
    if (ui->get_window_size) ui->get_window_size(ui->user, &width, &height);
    if (!(width > 0.f)) width = 760.f;
    return std::max(1, static_cast<int>((width - 48.f) / std::max(160.f, card_width)));
}
// A plain digit-only field, seven digits wide, without the step buttons of input_uint32 so the
// number itself stays visible in a narrow card.
inline bool NumberField(const CabbirdUiServiceV1* ui, const std::string& id, int& value,
                        std::int64_t maximum, float width = kNumberWidth) {
    char buffer[16]{};
    std::snprintf(buffer, sizeof(buffer), "%d", std::max(0, value));
    ui->set_next_item_width(ui->user, width);
    if (!ui->input_text(ui->user, StringView(id), buffer, sizeof(buffer), CABBIRD_UI_TEXT_INPUT_V1_DIGITS))
        return false;
    int parsed{};
    const auto* begin = buffer;
    const auto* end = buffer + std::strlen(buffer);
    const auto result = std::from_chars(begin, end, parsed);
    value = result.ec == std::errc{} ? std::clamp(parsed, 0, static_cast<int>(maximum)) : 0;
    return true;
}

template<class Body>
void Grid(const CabbirdUiServiceV1* ui, const char* id, float card_width, std::size_t count, Body&& body) {
    const auto columns = static_cast<std::size_t>(Columns(ui, card_width));
    if (!ui->begin_table(ui->user, StringView(id), static_cast<int>(columns), CABBIRD_UI_TABLE_V1_SIZING_STRETCH_PROP, 0, 0))
        return;
    for (std::size_t start = 0; start < count; start += columns) {
        ui->table_next_row(ui->user);
        for (std::size_t column = 0; column < columns; ++column) {
            if (!ui->table_next_column(ui->user)) continue;
            const auto index = start + column;
            if (index < count) body(index);
        }
    }
    ui->end_table(ui->user);
}

// Star grade shown next to a mill product; the mill's product quality is the star level.
inline std::string Stars(int quality) {
    std::string result;
    for (int i = 0; i < std::clamp(quality, 0, 5); ++i) result += "\xE2\x98\x85";
    return result;
}
} // namespace cabbird::plugins::ui_items
