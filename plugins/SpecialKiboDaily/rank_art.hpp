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
    enum Kind { None, Hero, Pet, Egg, Memory } kind{};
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
    std::string Path(cabbird::plugins::native::Runtime& rt) const {
        using namespace cabbird::plugins::world_hud;
        if(kind==Hero){
            if(id==199001 || id==199002)return "UI/Texture/HeroGet/tex_icon_hero_get_"+std::to_string(id)+".png";
            return "UI/Icon/HeroHeadBig/tex_hero_head_big_"+std::to_string(id)+".png";
        }
        if(kind==Memory)return "UI/Icon/SystemIcon/tex_unlock_soulessence_icon.png";
        if(kind==Egg||kind==Pet){
            auto* row=kind==Egg?TableRow(rt,"Azur.Gameplay.Table.TDPetEggTable","Azur.Gameplay.Table.TDPetEgg",id):
                TableRow(rt,"Azur.Gameplay.Table.TDPetTable","Azur.Gameplay.Table.TDPet",id);
            if(!row||Get<int>(rt,row,"get_id")!=id)return {};
            return kind==Egg?IconPath(rt,row,"get_eggImg","UI/Icon/PetEgg/"):IconPath(rt,row,"get_petIcon","UI/Icon/Pet/");
        }
        return {};
    }
};

// Mutex protects selection and the immutable published image. The reader,
// current target and all Unity references stay on the Game lane.
struct CardArt {
    using Reader=cabbird::plugins::world_hud::HudIcons;
    Reader reader{Reader::Surface::Emblem};
    CabbirdGenerationHandleV1 cleanup{};
    const CabbirdGameLifecycleServiceV1* lifecycle{};
    Subject wanted,started;
    std::shared_ptr<const skd_export::Portrait> ready;
    std::string path;
    std::atomic<bool> work{};
    ULONGLONG deadline{};
    void Select(Subject selection) {
        if(!cleanup.id||selection==wanted)return;
        wanted=selection;
        ready.reset();
        deadline=GetTickCount64()+1800;
        work.store(true);
    }
    static std::shared_ptr<const skd_export::Portrait> Copy(const CabbirdTextureRequestV1& source){
        const auto w=source.width,h=source.height;
        if(!w||!h||w>256||h>256||source.format!=CABBIRD_TEXTURE_FORMAT_V1_RGBA8||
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
