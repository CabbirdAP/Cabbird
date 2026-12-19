// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <cstdint>
#include <cmath>

namespace damage_stats {
constexpr bool IsAlternate(unsigned form) { return form==1 || form==3; }
constexpr bool IsShiny(unsigned form) { return form==2 || form==3 || form==5; }
constexpr bool IsStarlit(unsigned form) { return form==4 || form==5; }

// Coordinates shared by the animated UI overlay and its still PNG frame.
// The report animates only the orbit; the individual sprite stays untouched.
template<class Stroke,class Spark>
void KiboOrbit(float cx,float cy,float r,unsigned form,float phase,Stroke stroke,Spark spark) {
    constexpr float tau=6.2831853f;
    if (IsStarlit(form)) {
        // A wider, bright near arc and a shorter arc as the star recedes.
        // Pigment stays in the trail, never on the pet texture.
        constexpr std::uint32_t spectrum[]{0xb4ffff,0x78d8ff,0xa59aff,0xf1aeff,0xffbddd,0xffef96,0x77ffd7};
        const auto position=[&](float a) {
            const float x=std::cos(a)*r*1.06f,y=std::sin(a)*r*.77f;
            struct Point { float x,y; };
            return Point{cx+.91f*x+.415f*y,cy+.91f*y-.415f*x};
        };
        for (int comet=0;comet<2;++comet) {
            const float angle=tau*(phase+.5f*comet)-.78f;
            const float front=.5f+.5f*std::sin(angle);
            const auto head=position(angle);
            auto last=head;
            for (unsigned i=0;i<14;++i) {
                const auto next=position(angle-(i+1)*(.085f+.051f*front));
                const float t=1.f-i/14.f;
                const auto hue=spectrum[(i/2+comet*4)%7];
                const float width=.46f+r*(.037f+.046f*front)*t;
                stroke(last.x,last.y,next.x,next.y,hue|(unsigned(45+196*t)<<24),width);
                last=next;
            }
            const float pulse=.5f+.5f*std::sin(tau*phase*4+comet*2.f);
            spark(head.x,head.y,(3.2f+.11f*r)*(.74f+.36f*front+.24f*pulse),
                  comet ? 0xff71f6ff : 0xffc694ff);
        }
    }
    if (IsShiny(form)) for (int i=0;i<4;++i) {
        // Gold crosses pulse independently of the rainbow and do not rotate.
        const float a=tau*(.125f+i*.25f);
        const float t=.5f+.5f*std::cos(2*tau*phase+i*1.57f);
        const float burst=t*t*t;
        spark(cx+r*.93f*std::cos(a),cy+r*(.95f-.10f*t)*std::sin(a),
              1.1f+(5.f+.105f*r)*burst,0xffffcf42);
    }
}

// The protocol reports a single special type. The illustration index and
// rainbow material are independent fields, not two ranges of a shared ID.
// Keep the raw special type in the archive and combine only for display.
struct KiboColors {
    unsigned alternate{}, material{};
    bool operator==(const KiboColors&) const = default;

    static constexpr KiboColors From(unsigned special,std::uint64_t color,std::uint64_t star) {
        if (!IsAlternate(special) && !IsStarlit(special)) return {};
        return {color>=1 && color<=3 ? static_cast<unsigned>(color) : 0,
                star>=1001 && star<=1015 ? static_cast<unsigned>(star) : 0};
    }
    constexpr bool Alternate(unsigned special) const {
        return IsAlternate(special) || (IsStarlit(special) && alternate!=0);
    }
    constexpr bool Combined(unsigned special) const {
        return Alternate(special) && (IsStarlit(special) || material!=0);
    }
    constexpr unsigned Effects(unsigned special) const {
        return IsAlternate(special) && material ? (IsShiny(special) ? 5u : 4u) : special;
    }
};
}
