// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "rank_sheet.hpp"
#include <cabbird/plugin_support/world_hud_data.hpp>
#include <cabbird/plugin_support/world_hud_icons.hpp>
#include <cabbird/sdk/services/game_lifecycle.h>

namespace skd_rank {

// Only fixed game paths or verified IDs are accepted. No filename, URL or
// portrait data comes from a browser, and no game texture leaves this PC.
struct Subject {
    enum Kind { None, Hero, Pet, Egg, HeroArt, PetArt, PetBackground, Area, Equipment, Soul, Ability, SoulArt, SmallSoulArt, HeroTile, PetVariant, Element, GradeItem, Labor, AttributeIcon, GradeBackdrop } kind{};
    int id{};
    bool operator==(const Subject&)const=default;
    static Subject ForScore(int id,bool large) {
        if(id>=6500000 && id<=6599999)return {PetArt,id-6000000};
        if(id>=7500000 && id<=7799999)return {PetVariant,id};
        if(id>=8000000 && id<8000010)return {Element,id-8000000};
        if(id>8100000 && id<8101000)return {AttributeIcon,id-8100000};
        if(id>=8800000 && id<8900000)return {GradeBackdrop,id-8700000};
        if(id>=8200001 && id<=8200099)return {Labor,id-8200000};
        if(id>=8400000 && id<8500000)return {GradeItem,id-8300000};
        if(id>=10000000 && id<20000000)return {Ability,id};
        if(id>=10000 && id<100000){
            // atlas_heroes_data uses the large icon where no banner is available.
            static constexpr int iconOnly[]={10098,10123,10148,10196,10197,10198,
                10216,10217,10218,10219,10220,10221,10222,10223,10224,10225,
                10237,10238,10239,10240,10241,10252,10253};
            return {std::ranges::find(iconOnly,id)==std::end(iconOnly)?SoulArt:SmallSoulArt,id};
        }
        if(id==198003 || (id>=500000 && id<600000))return {Pet,id};
        if(id>=100000 && id<200000)return {large?HeroArt:HeroTile,id};
        if(id>=1000000 && id<1500000)return {Equipment,id};
        if(id>0 && id<=99999999)return {Egg,id};
        return {};
    }
    static std::string Layer(cabbird::plugins::native::Runtime& rt,
                             cabbird::plugins::native::Object* row,std::string_view prefix,
                             const char* getter="get_kiboBoxCardIcon") {
        if(!row || !rt.Api().v1.il2cpp_array_length)return {};
        const auto* method=rt.TryMethod(rt.Api().v1.il2cpp_object_get_class(row),getter,"System.String[]");
        auto* layers=method?rt.Invoke(method,row):nullptr;
        if(!layers)return {};
        const auto count=(std::min)(std::size_t(rt.Api().v1.il2cpp_array_length(layers)),std::size_t(5));
        for(std::size_t i=0;i<count;++i){
            auto part=rt.View().ReadString(rt.ArrayGet(layers,i),256);
            if(part && part->starts_with(prefix) && part->ends_with(".png"))return *part;
        }
        return {};
    }
    std::string Path(cabbird::plugins::native::Runtime& rt) const {
        using namespace cabbird::plugins::world_hud;
        if(kind==Area)return "UI/Texture/KiboArea/tex_kibo_area_bg_100.png";
        if(kind==PetVariant){
            if(id<7500000 || id>7799999)return {};
            // Use the distinct costume's own card art. Never substitute
            // the standard icon when this asset isn't in the current game.
            const auto variant=1+(id-7500000)/100000;
            return "UI/Texture/PetBoxIcon/tex_pet_kibo_card_kibo_"+
                std::to_string(500000+id%100000)+"_s"+std::to_string(variant)+".png";
        }
        if(kind==GradeBackdrop&&id>=100000&&id<200000)
            return "UI/Texture/HeroGrade/tex_hero_grade_"+std::to_string(id)+"_bg_unlock.png";
        if(kind==AttributeIcon && id>0 && id<1000){
            constexpr auto cls="Azur.Gameplay.Table.TDBattleInfo";
            auto* row=TableRow(rt,"Azur.Gameplay.Table.TDBattleInfoTable",cls,id);
            if(row && Get<int>(rt,row,"get_attrVal")==id)
                return IconPath(rt,row,"get_icon","UI/Atlas/BSCommon/");
            return {};
        }
        if(kind==GradeItem&&id>=100000&&id<200000)
            return "UI/Icon/Item/tex_icon_item_hero_grade_"+std::to_string(id)+".png";
        if((id<=0 && !(kind==Element && id==0)) || id>99999999)return {};
        if(kind==Hero || kind==HeroArt || kind==HeroTile){
            if(id<100000 || id>=200000)return {};
            if(id==199001 || id==199002)return "UI/Texture/HeroGet/tex_icon_hero_get_"+std::to_string(id)+".png";
            if(kind==HeroArt || kind==HeroTile)return "UI/Texture/HeroL/tex_icon_hero_l_"+std::to_string(id)+".png";
            return "UI/Icon/HeroHeadBig/tex_hero_head_big_"+std::to_string(id)+".png";
        }
        const auto table=[&](const char* name){
            const auto type=std::string("Azur.Gameplay.Table.TD")+name;
            auto* row=TableRow(rt,type+"Table",type,id);
            return row && Get<int>(rt,row,"get_id")==id?row:nullptr;
        };
        if(kind==Element && id<10)return IconPath(rt,table("ElementType"),"get_petElem","UI/Icon/PetElem/");
        if(kind==Labor && id<100)return IconPath(rt,table("HomeLaborType"),"get_icon","UI/Icon/HomeTalentItem/");
        if(kind==Equipment)return IconPath(rt,table("Accessory"),"get_texture","UI/Icon/EquipmentItem/");
        if(kind==SoulArt || kind==SmallSoulArt){
            auto* row=table("Soulessence");
            // Both CN and JP expose get_icon as a string array. Prefer the
            // same banner art as the public atlas, then B and S icons.
            const bool big=kind==SoulArt;
            std::string path;
            if(big)path=Layer(rt,row,"UI/Texture/SoulEssence/SoulEssenceGachaM/","get_icon");
            if(path.empty())path=Layer(rt,row,"UI/Icon/SoulEssenceB/","get_icon");
            return path.empty()?IconPath(rt,row,"get_icon","UI/Icon/SoulEssenceS/"):path;
        }
        if(kind==Soul)return IconPath(rt,table("Soulessence"),"get_icon","UI/Icon/SoulEssenceS/");
        if(kind==Ability)return IconPath(rt,table("Skill"),"get_icon","UI/Icon/SkillIcon/");
        if(kind==Egg)return IconPath(rt,table("PetEgg"),"get_eggImg","UI/Icon/PetEgg/");
        if(kind==Pet || kind==PetArt || kind==PetBackground){
            auto* row=table("Pet");
            if(!row)return {};
            if(kind==Pet)return IconPath(rt,row,"get_petIcon","UI/Icon/Pet/");
            return Layer(rt,row,kind==PetArt?"UI/Texture/PetBoxIcon/tex_pet_kibo_card_kibo_":
                "UI/Texture/PetBoxIcon/tex_pet_kibo_card_background_");
        }
        return {};
    }
};

using ArtList=std::array<Subject,skd_export::Images::Count>;
inline std::pair<Subject,ArtList> ScoreArt(const skd_export::ScorePage& page) {
    std::pair<Subject,ArtList> out{};
    if(page.ids.empty())return out;
    out.first=Subject::ForScore(page.ids[0],true);
    for(std::size_t i=1;i<page.ids.size() && i<=out.second.size();++i)
        out.second[i-1]=Subject::ForScore(page.ids[i],false);
    return out;
}

// Mutex protects selection and the immutable published image. The reader,
// current target and all Unity references stay on the Game lane.
struct CardArt {
    using Reader=cabbird::plugins::world_hud::HudIcons;
    Reader reader{Reader::Surface::Card};
    CabbirdGenerationHandleV1 cleanup{};
    const CabbirdGameLifecycleServiceV1* lifecycle{};
    Subject wanted,started;
    std::shared_ptr<const skd_export::Portrait> ready;
    std::string path;
    std::atomic<bool> work{};
    ULONGLONG deadline{};
    ArtList extras{};
    skd_export::Images images;
    std::size_t cursor{};
    std::uint64_t generation{};
    bool fallback{};
    void Select(Subject selection,const ArtList& list={}) {
        if(!cleanup.id || (selection==wanted && extras==list))return;
        wanted=selection;
        extras=list;
        ++generation;
        ready.reset();
        images={};
        cursor=0;
        fallback=false;
        deadline=GetTickCount64()+(list==ArtList{}?1800:list[14].kind==Subject::None?2600:4800);
        work.store(true);
    }
    // One readback at a time. Always prefer the subject over optional art.
    // The entire batch has a fixed deadline, including any fallback.
    Subject Next()const {
        auto s=cursor?extras[cursor-1]:wanted;
        if(fallback)s.kind=(s.kind==Subject::HeroArt||s.kind==Subject::HeroTile)?Subject::Hero:Subject::Pet;
        return s;
    }
    void Complete(std::uint64_t batch, std::shared_ptr<const skd_export::Portrait> bitmap) {
        if(batch!=generation || !work.load())return;
        auto kind=Next().kind;
        if(!bitmap && (kind==Subject::HeroArt || kind==Subject::HeroTile || kind==Subject::PetArt) && GetTickCount64()<deadline){
            fallback=true;
            return;
        }
        fallback=false;
        if(cursor)images.slots[cursor-1]=std::move(bitmap);
        else ready=std::move(bitmap);
        while(cursor<extras.size()){
            if(extras[cursor++].kind!=Subject::None && GetTickCount64()<deadline)return;
        }
        work.store(false);
    }
    static std::shared_ptr<const skd_export::Portrait> Copy(const CabbirdTextureRequestV1& source){
        const auto w=source.width,h=source.height;
        if(!w||!h||w>768||h>768||source.format!=CABBIRD_TEXTURE_FORMAT_V1_RGBA8||
            !source.encoded_bytes.data||source.encoded_bytes.size!=std::size_t(w)*h*4)return {};
        auto frame=std::make_shared<skd_export::Portrait>();
        frame->width=w;frame->height=h;
        frame->pixels.resize(w*h);
        auto* ptr=source.encoded_bytes.data;
        bool visible{};
        for(auto& color:frame->pixels) {
            const auto a=static_cast<std::uint32_t>(ptr[3]);
            color=a?((a<<24)|(std::uint32_t(ptr[0])<<16)|(std::uint32_t(ptr[1])<<8)|ptr[2]):0;
            visible|=a>12;
            ptr+=4;
        }
        return visible?frame:nullptr;
    }
};
}
