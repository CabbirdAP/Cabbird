// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <array>
#include <filesystem>
#include <string>
#include <string_view>

namespace skd_export {
struct Card {
    std::string title, date, variants, battle, note;
    std::array<std::string,6> stats, labels;
    std::array<std::string,5> names, amounts;
};
bool SaveDailyCard(const std::filesystem::path&, const Card&, std::string_view) noexcept;
} // namespace skd_export
