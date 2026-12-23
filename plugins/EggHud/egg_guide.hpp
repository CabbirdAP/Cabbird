// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "cabbird/plugin_support/world_hud.hpp"
#include <cstddef>
#include <cstdint>
#include <span>

namespace egg_hud {
struct Guide {
    using Matches = std::span<const cabbird::plugins::world_hud::Candidate>;

    void Reset() noexcept { *this = {}; }

    // Game domain. Only the ID survives a scan; each sorted span belongs to its caller.
    Matches Select(Matches matches, std::int32_t scene, const CabbirdUnityPlayerSnapshotV1& player,
                   bool next) noexcept {
        if (matches.empty()) {
            Reset();
            return {};
        }

        // A same-map teleport can leave both the world ID and player generation unchanged.
        constexpr double jumpMetres = 50;
        double movedSquared{};
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const double delta = player.position[axis] - position_[axis];
            movedSquared += delta * delta;
            position_[axis] = player.position[axis];
        }

        std::size_t selected{};
        if (scene == scene_ && player.generation == generation_ && movedSquared < jumpMetres * jumpMetres) {
            for (std::size_t i = 0; i < matches.size(); ++i) {
                if (matches[i].mark->id != target_) continue;
                selected = next ? (i + 1) % matches.size() : i;
                break;
            }
        }
        scene_ = scene;
        generation_ = player.generation;
        target_ = matches[selected].mark->id;
        return matches.subspan(selected, 1);
    }

private:
    std::int32_t scene_{}, target_{};
    std::uint64_t generation_{};
    double position_[3]{};
};
} // namespace egg_hud
