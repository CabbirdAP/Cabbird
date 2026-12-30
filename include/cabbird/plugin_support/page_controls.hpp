#pragma once

#include "cabbird/sdk/localization.hpp"
#include "cabbird/sdk/services/ui.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace cabbird::plugins {

// Page numbers in the model are zero-based. The field and caption use the player's numbering.
inline bool DrawPageControls(const CabbirdUiServiceV1* ui, const sdk::Localizer& text,
                             std::size_t count, std::size_t pageSize, std::size_t& index,
                             std::string_view scope = {}) {
    const auto last = count ? (count - 1) / pageSize : 0;
    index = (std::min)(index, last);
    if (last == 0) return false;
    const auto before = index;
    const auto suffix = scope.empty() ? std::string{} : "##" + std::string(scope);
    const auto current = std::to_string(index + 1), pages = std::to_string(last + 1), total = std::to_string(count);
    const std::string_view args[]{current, pages, total};
    const bool extended = ui->struct_size >= offsetof(CabbirdUiServiceV1, text_wrapped) + sizeof(ui->text_wrapped);
    const auto line = extended && ui->text_wrapped ? ui->text_wrapped : ui->text;
    line(ui->user, sdk::StringView(text.Format("list.page", "Page {0}/{1} · {2} entries", args)));
    if (extended && ui->input_uint32) {
        if (ui->struct_size >= offsetof(CabbirdUiServiceV1, set_next_item_width) + sizeof(ui->set_next_item_width) &&
            ui->set_next_item_width) ui->set_next_item_width(ui->user, 90.0f);
        auto jump = static_cast<std::uint32_t>(index + 1);
        if (ui->input_uint32(ui->user, sdk::StringView(text.Text("list.jump", "Go to page") + suffix), &jump, 0, 0))
            index = std::clamp<std::size_t>(jump, 1, last + 1) - 1;
        if (ui->same_line) ui->same_line(ui->user, 0, -1);
    }
    const auto step = [&](const std::string& label, bool enabled) {
        if (extended && ui->button_enabled)
            return ui->button_enabled(ui->user, sdk::StringView(label), 0, 0, enabled) != 0;
        return ui->button(ui->user, sdk::StringView(label), 0, 0) && enabled;
    };
    if (step(text.Text("list.previous", "Previous") + suffix, index > 0)) --index;
    if (extended && ui->same_line) ui->same_line(ui->user, 0, -1);
    if (step(text.Text("list.next", "Next") + suffix, index < last)) ++index;
    return index != before;
}

}  // namespace cabbird::plugins
