// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "journal_card.hpp"
#include <cabbird/plugin_support/world_hud_data.hpp>
#include <cabbird/plugin_support/world_hud_icons.hpp>
#include <cabbird/sdk/services/game_lifecycle.h>

namespace skd_rank {

// Only fixed game paths or verified IDs are accepted. No filename, URL or
// portrait data comes from a browser, and no game texture leaves this PC.
struct Subject {
    enum Kind { None, Hero, Pet, Egg, Memory, HeroArt, PetArt, PetBackground, Area, Equipment, Soul, Ability } kind{};
    int id{};
    bool operator==(const Subject&)const=default;
    static Subject From(const nlohmann::json& row) {
        const auto& data=row.at("summary");
        const auto number=[](const nlohmann::json& value){
            return value.is_number_integer() && value>0 && value<=99999999?value.get<int>():0;
        };
        auto get=[&](const char* key){const auto v=data.find(key);return v==data.end()?0:number(*v);};
        const auto name=row.value("code","");
        if(name.size()!=3)return {};
        if(name[0]=='B'||name[0]=='C'){
            if(const auto id=get("species"))return {Pet,id};
            if(name[0]=='C'&&get("egg"))return {Egg,get("egg")};
        }
        if(name[0]=='D')return {Memory,0};
        int hero=name[0]=='E'?get("hero"):name[0]=='A'?get("item"):0;
        if(!hero && name=="A09"){
            const auto a=data.find("awards");
            if(a!=data.end() && a->is_array() && a->size()==1)hero=number(a->front());
        }
        return hero>=100000&&hero<200000?Subject{Hero,hero}:Subject{};
    }
    static std::string Layer(cabbird::plugins::native::Runtime& rt,
                             cabbird::plugins::native::Object* row,std::string_view prefix) {
        if(!rt.Api().v1.il2cpp_array_length)return {};
        const auto* method=rt.TryMethod(rt.Api().v1.il2cpp_object_get_class(row),"get_kiboBoxCardIcon","System.String[]");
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
        if(kind==Memory)return "UI/Icon/SystemIcon/tex_unlock_soulessence_icon.png";
        if(kind==Area)return "UI/Texture/KiboArea/tex_kibo_area_bg_100.png";
        if(id<=0 || id>99999999)return {};
        if(kind==Hero || kind==HeroArt){
            if(id<100000 || id>=200000)return {};
            if(id==199001 || id==199002)return "UI/Texture/HeroGet/tex_icon_hero_get_"+std::to_string(id)+".png";
            if(kind==HeroArt)return "UI/Texture/HeroL/tex_icon_hero_l_"+std::to_string(id)+".png";
            return "UI/Icon/HeroHeadBig/tex_hero_head_big_"+std::to_string(id)+".png";
        }
        const auto table=[&](const char* name){
            const auto type=std::string("Azur.Gameplay.Table.TD")+name;
            auto* row=TableRow(rt,type+"Table",type,id);
            return row && Get<int>(rt,row,"get_id")==id?row:nullptr;
        };
        if(kind==Equipment)return IconPath(rt,table("Accessory"),"get_texture","UI/Icon/EquipmentItem/");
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
        deadline=GetTickCount64()+(list==ArtList{}?1800:2600);
        work.store(true);
    }
    // One readback at a time. Always prefer the subject over optional art.
    // The entire batch has a fixed deadline, including any fallback.
    Subject Next()const {
        auto s=cursor?extras[cursor-1]:wanted;
        if(fallback)s.kind=s.kind==Subject::HeroArt?Subject::Hero:Subject::Pet;
        return s;
    }
    void Complete(std::uint64_t batch, std::shared_ptr<const skd_export::Portrait> bitmap) {
        if(batch!=generation || !work.load())return;
        auto kind=Next().kind;
        if(!bitmap && (kind==Subject::HeroArt || kind==Subject::PetArt) && GetTickCount64()<deadline){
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
