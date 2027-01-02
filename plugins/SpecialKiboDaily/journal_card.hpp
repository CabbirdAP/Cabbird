// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <array>
#include <filesystem>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>
#include <string>
#include <string_view>

namespace skd_export {
struct ScorePage;
struct Portrait {
    unsigned width{},height{};
    std::vector<std::uint32_t> pixels;
};
// Text is already localized and selected on Render. The file worker needs
// neither the account identifiers nor the underlying roster or request.
struct PanelSection {
    std::string heading;
    bool paired{};
    std::vector<std::pair<std::string,std::string>> rows;
};
// Additional game textures are used only by the local file writer. Do not
// persist their lookup keys, inventory data or player identity in the card.
struct Images {
    enum : std::size_t { Background, Partner, Gear, Skill=Gear+6, Count=43 };
    std::array<std::shared_ptr<const Portrait>,Count> slots;
};
struct Card {
    std::string title, date, variants, battle, note;
    std::array<std::string,6> stats, labels;
    std::array<std::string,5> names, amounts;
    std::shared_ptr<const Portrait> portrait;
    bool ranking{};
    std::vector<std::pair<std::string,std::string>> additional;
    std::vector<PanelSection> panel;
    Images images;
    bool actor{};
    std::size_t companionAt{};
    std::string partnerName,partnerLevel;
    std::shared_ptr<const ScorePage> sheet;
};
bool SaveDailyCard(const std::filesystem::path&, const Card&, std::string_view) noexcept;
} // namespace skd_export
