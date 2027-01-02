#pragma once

#include <cstdint>

namespace skd_wild {

// Local identifiers only. The high half of world is zero for a raw
// scene/UUID pair and holds the variant for map observations.
struct Seen {
    std::uint64_t world{}, uuid{};
    std::int32_t configId{};
    std::uint32_t special{};
    std::uint64_t spawn{};
    int source{3}; // 3 undated, 7 death, 8 first sweep, 9 verified renewal
    std::uint64_t actor{}; // Actual monster UUID, never sent to the server.
    bool boss{}; // Live MonsterData reported boss type during this observation.
};

constexpr std::uint64_t MapObject(std::uint64_t uuid) {
    return uuid & 0xffffffff00000000ULL;
}

constexpr bool IsMapPoint(std::uint64_t world, std::uint64_t uuid, std::uint32_t special) {
    return special && (world >> 32) == special && static_cast<std::uint32_t>(world) && MapObject(uuid);
}

inline Seen MapSighting(std::uint64_t scene, std::uint32_t objectId, std::int32_t species,
                        std::uint32_t special, std::uint64_t spawn = 0) {
    if (!scene || !objectId || species < 0 || !special || special > 5) return {};
    return {(std::uint64_t{special} << 32) | scene,
            (std::uint64_t{objectId} << 32) | static_cast<std::uint32_t>(species), species, special, spawn};
}

} // namespace skd_wild
