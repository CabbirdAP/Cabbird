#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace player_teleport {

struct MapClick {
    struct Pixel { float x, y; };
    // Sample once per Game update. A drag returning to its origin is still a drag.
    std::optional<Pixel> Sample(bool down, float x, float y, bool captured) {
        if (down && !held) {
            origin = {x, y};
            armed = !captured && std::isfinite(x) && std::isfinite(y);
        }
        const float dx = x - origin.x, dy = y - origin.y;
        if (captured || !(dx * dx + dy * dy <= 25.f)) armed = false;
        const bool clicked = held && !down && armed;
        held = down;
        if (!down) armed = false;
        return clicked ? std::optional{origin} : std::nullopt;
    }
    Pixel origin{};
    bool held{}, armed{};
};

struct SelectedDestination {
    std::array<double, 3> position{};
    std::int32_t world{};
    float searchHeight{};
    std::uint64_t generation{}, player{};
    bool Matches(std::int32_t activeWorld, std::uint64_t currentGeneration, std::uint64_t entity) const {
        return world > 0 && activeWorld == world && generation == currentGeneration && player == entity;
    }
};

} // namespace player_teleport
