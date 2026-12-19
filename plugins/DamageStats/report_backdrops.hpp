// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace damage_stats {
// One atomic snapshot travels with each cached page. Transparency describes
// the picture, not the numbers: 0 = full color, 100 = plain paper.
struct GlassStyle {
    enum Material : std::uint8_t { Original, Frost, Acrylic };
    std::uint8_t material=Original, transparency=30, blur=24, focus=50, cards=36;
    bool operator==(const GlassStyle&) const = default;
    int Blur() const { return material==Original ? 0 : blur; }
    float Scale() const {
        const float b=float(Blur());
        return 1.f/(1.f+b*.034f+b*b*.00055f);
    }
    unsigned Tint(unsigned rgb,int extra=0) const {
        const auto a=std::clamp(int(transparency)+extra,0,100);
        return (unsigned((a*255+50)/100)<<24)|rgb;
    }
};

// Preserve the whole composition, not a center strip. Divide long lists
// evenly so the final subject is never cut off by a partial last tile.
struct BackdropFit {
    int x,y,w,h;
    static int Bands(int width,int height) {
        return height<=width*2.4f ? 1 : std::max(1,int(height/(width*1.35f)+.5f));
    }
    static BackdropFit Inside(int width,int height,float aspect,unsigned focus) {
        const int w=std::clamp(int(height*aspect+.5f),1,width);
        const int h=std::clamp(int(width/aspect+.5f),1,height);
        return {int((width-w)*focus/100),int((height-h)*focus/100),w,h};
    }
};

// Immutable video frames. The live player and the local MP4 exporter
// fit to the actual section, not the desktop or the first opened page.
struct ReportFilm {
    static constexpr unsigned fps=12;
    int width{},height{};
    std::vector<std::vector<std::uint32_t>> rgba;
    struct Size { int w,h; };
    // Sample a frame once per presentation/export, not per PNG strip.
    Size Sample(std::size_t frame,int w,int h,GlassStyle style,std::vector<std::uint32_t>& pixels) const;
};
std::shared_ptr<const ReportFilm> ReadReportFilm(const std::filesystem::path&,const std::atomic_bool&);

// Keys are stable across locale switches and list reordering.
enum class Gallery { Travel, Grade, Summon, Essence };
struct Backdrop {
    Gallery group;
    unsigned id, label, variant;
    std::string path,subject;
    std::string Key() const {
        constexpr const char* names[]{"travel/","grade/","summon/","essence/"};
        return names[static_cast<unsigned>(group)]+std::to_string(id);
    }
};

inline std::vector<Backdrop> ReportGallery() {
    std::vector<Backdrop> list;
    // tips_group.bg is shared across destinations. Assign each picture to
    // one of its real pools; the randomized tip text is not a picture title.
    const auto area=[&](unsigned scene,std::initializer_list<unsigned> pictures) {
        unsigned variant{};
        for (const auto id:pictures)
            list.push_back({Gallery::Travel,id,scene,pictures.size()>1 ? ++variant : 0u,
                "UI/Texture/Loading/tex_bg_loading_"+std::to_string(id)+".png"});
    };
    area(100,{101,103,105,119});
    area(101,{102,112,113,114,115,117});
    area(701,{106,107,109,110,118});
    area(102,{111});
    area(104,{104});
    list.push_back({Gallery::Travel,101010,101010,0,"UI/Texture/Loading/tex_bg_loading_cul101010.png"});
    list.push_back({Gallery::Travel,104001,104001,0,"UI/Texture/Loading/tex_bg_cul104001_loding_bg_01.png"});

    // HeroGrade unlocked background, not the locked or intermediate panels.
    // Standard clothing avatarTexture supplies the separate summon stills.
    constexpr unsigned heroes[]{101003,101007,101008,101010,101014,102001,103002,104001,
        107001,107002,107003,108001,108002,108003,108005,109001,109002,111001,112001,112002,
        199001,199002,199003,199008};
    for (const auto id:heroes)
        list.push_back({Gallery::Grade,id,id,0,"UI/Texture/HeroGrade/tex_hero_grade_"+std::to_string(id)+"_bg_unlock.png"});
    // The avatar table also lists two protagonist placeholders that are
    // absent from the shipped summon gallery. Their Grade pictures exist.
    for (const auto id:heroes) if (id!=199001 && id!=199002)
        list.push_back({Gallery::Summon,id,id,0,
            "UI/Texture/GachaHero/GachaHeroSR/tex_icon_hero_bgfull_"+std::to_string(id)+"__z81.png"});

    list.push_back({Gallery::Summon,1070011,1070011,0,
        "UI/Texture/GachaHero/GachaHeroSR/tex_icon_hero_bgfull_107001_p1__z81.png"});

    // soulessence.textureBg is the empty scenery. Only items with
    // textureFace have a separate large subject; 20 of them are stills
    // with no desktop menu animation. Do not offer a generic empty plate.
    constexpr struct {unsigned item,hero;} illustrations[]{
        {10001,199003},{10008,107003},{10011,101007},{10018,108003},{10021,101008},
        {10032,108002},{10037,109001},{10044,108001},{10071,109002},{10076,111001},
        {10078,109001},{10083,101014},{10084,107001},{10094,109002},{10095,102001},
        {10098,109002},{10101,111001},{10107,108002},{10120,101014},{10121,101010},
        {10122,101010},{10123,101010},{10130,112001},{10132,107002},{10146,107002},
        {10147,107003},{10149,101003},{10154,103002},{10155,103002},{10170,108005},
        {10175,112002},{10200,199008},{10248,101008},{10255,112001},
        {10196,1},{10197,1},{10198,0},{10216,1},{10217,1},{10218,1},{10219,1},{10220,1},
        {10221,1},{10222,1},{10223,1},{10224,1},{10225,1},{10237,1},{10238,1},
        {10239,1},{10240,1},{10241,1},{10252,1},{10253,199001}};
    for (const auto [item,hero]:illustrations) {
        const auto key=std::to_string(hero)+"_"+std::to_string(item).substr(2)+".png";
        list.push_back({Gallery::Essence,item,item,0,
            "UI/Texture/SoulEssenceBg/tex_icon_soulessence_bg_"+key,
            "UI/Texture/SoulEssenceFace/tex_icon_soulessence_face_"+key});
    }
    return list;
}
} // namespace damage_stats
