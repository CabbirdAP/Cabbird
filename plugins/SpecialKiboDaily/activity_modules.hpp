// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <array>
#include <string_view>

namespace skd_notice {

// Append-only codes. The low five bits identify the feature, zero means
// that the plugin exposed a live endpoint. Categories 0..11 are historic.
struct Module {
    int id;
    std::string_view endpoint;
    int group;
};
inline constexpr std::array<Module, 58> modules{{
    {1, "uiharu.always-crit.usage", 6},
    {2, "carolbicsi.appearance-suite.usage", 7},
    {3, "cabbird.auto-gift.usage", 5},
    {4, "cabbird.auto-loot.usage", 1},
    {5, "cabbird.auto-puzzle.usage", 1},
    {6, "cabbird.auto-shop.usage", 5},
    {7, "cabbird.background-mute.usage", -1},
    {8, "cabbird.better-pose.usage", 7},
    {9, "sakuya.boss-kibo.usage", 2},
    {10, "carolbicsi.buff-tools.usage", 6},
    {11, "research.butterfly-loop.usage", 6},
    {12, "cabbird.camera-tools.usage", 7},
    {13, "cabbird.capture-book.usage", 2},
    {14, "yinhua.capture-notify.usage", 2},
    {15, "cabbird.character-scale.usage", 7},
    {16, "local.chiyo-team-auto.usage", 6},
    {17, "cabbird.collectibles.usage", 1},
    {18, "cabbird.combat-tools.usage", 6},
    {19, "cabbird.damage-replay.usage", 6},
    {20, "carolbcsi.damage-stats.usage", 6},
    {21, "cabbird.easy-rotation.usage", 6},
    {22, "cabbird.egg-hud.usage", 3},
    {23, "cabbird.entity-overlay.usage", 1},
    {24, "cabbird.entity-teleport.usage", 1},
    {25, "sakuya.equip-helper.usage", -1},
    {26, "cabbird.exploration-tools.usage", 1},
    {27, "cabbird.fake-uid.usage", 7},
    {28, "cabbird.first-person.usage", 7},
    {29, "uiharu.fps-unlock.usage", -1},
    {30, "cabbird.free-flight.usage", 1},
    {31, "yandifei.global-extermination.usage", 6},
    {32, "uiharu.global-speed.usage", 6},
    {33, "cabbird.god-mode.usage", 6},
    {34, "cabbird.home-automation.usage", 5},
    {35, "cabbird.home-kibo-planner.usage", 5},
    {36, "laoyb114514.keep-one-hp.usage", 6},
    {37, "custom.kibo-egg-scanner.usage", 1},
    {38, "sixkn.kibo-organize.usage", 2},
    {39, "carolbicsi.kibo-release-suite.usage", 2},
    {40, "mayuzumi.kibo-skill-auto.usage", 6},
    {41, "carolbicsi.map-markers.usage", 1},
    {42, "cabbird.move-speed.usage", 1},
    {43, "initcool.no-camera-fade.usage", 7},
    {44, "nekohiko.no-skill-cd.usage", 6},
    {45, "cabbird.object-inspector.usage", -1},
    {46, "laoyb114514.performance-tuning.usage", -1},
    {47, "cabbird.player-teleport.usage", 1},
    {48, "carolbicsi.radar.usage", 1},
    {49, "carolbicsi.rarity-scan.usage", 1},
    {50, "sakuya.route-capture.usage", 2},
    {51, "cabbird.special-kibo-daily.usage", 0},
    {52, "b1ank.status-bar.usage", -1},
    {53, "cabbird.story-tools.usage", -1},
    {54, "wz.trial-kibo.usage", 2},
    {55, "cabbird.unity-dump.usage", -1},
    {56, "lienchu.work-kibo.usage", 2},
    {57, "cabbird.world-tools.usage", -1},
    {58, "cabbird.applied-energistics-2.usage", 5},
}};
inline constexpr std::array<int, modules.size()> featureCounts{{1,14,1,16,11,4,1,9,2,1,3,5,2,5,3,3,4,8,3,7,6,3,6,3,8,8,2,2,2,2,5,1,1,14,6,3,2,3,7,4,7,1,1,1,3,4,16,7,8,3,6,2,8,3,3,1,10,3}};
inline constexpr int daily = 51;
inline constexpr int Code(int id, int feature = 0) { return 128 + 32 * id + feature; }
inline constexpr int ModuleId(int code) { return code >= 160 ? (code - 128) / 32 : 0; }
inline constexpr bool KnownSignal(int code) {
    const auto id = ModuleId(code);
    return id > 0 && id <= static_cast<int>(modules.size()) && code % 32 <= featureCounts[id - 1];
}
inline int Category(int code) {
    constexpr int historical[]{0,1,2,3,4,5,6,7,6,2,2,3};
    if (code >= 0 && code < 12) return historical[code];
    if (!KnownSignal(code)) return -1;
    const int id = ModuleId(code), feature = code % 32;
    if (id == 40 && feature > 1) return feature == 4 ? 3 : 2;
    if (id == daily && feature) {
        constexpr int groups[]{0,0,1,2,3,4,4};
        return feature <= 6 ? groups[feature] : 0;
    }
    return modules[id-1].group;
}

} // namespace skd_notice
