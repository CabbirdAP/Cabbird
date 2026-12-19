#pragma once
#include <array>
namespace special_dorm {
// Player/adapter generations also change on hero switches. Use the actual
// world and active scene instead; a new scene distinguishes repeated visits.
class RegionReload {
    std::array<int,2> region_{};
    bool observed_{};
public:
    bool Observe(bool live,int scene,int world) noexcept {
        if(!live)return false;
        const std::array<int,2> next{scene,world};
        const bool changed=observed_&&region_!=next;
        region_=next;observed_=true;
        return changed;
    }
};
}
