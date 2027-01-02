// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

// Run on the SDK game thread only while the player has an
// outstanding preview request. No inventory change, network operation,
// replay reader, account name or instance ID crosses this interface.
namespace panel_reader {
using Object=rt::Object;
using Runtime=rt::Runtime;
using Json=nlohmann::json;
constexpr auto heroType="Azur.Gameplay.PlayerModule.HeroData";

inline int Int(Runtime& r,Object* o,std::string_view field) {
    return r.Read<std::int32_t>(o,field,"System.Int32");
}
inline Object* Call(Runtime& r,Object* o,std::string_view name,std::string_view type) {
    if (!o) throw std::runtime_error("No panel source");
    return r.Invoke(r.Method(r.ClassOf(o),name,type),o);
}
inline Object* Static(Runtime& r,std::string_view cls,std::string_view name,std::string_view type) {
    return r.Invoke(r.Method(cls,name,type,{},true));
}
inline bool Peaceful(Runtime& r) noexcept {
    try {
        constexpr auto entity="Lens.Gameplay.Modules.BigWorld.EntityHandle";
        constexpr auto battle="Lens.Gameplay.Modules.BigWorld.BattleManager";
        auto* h=Static(r,"Lens.Gameplay.Modules.BigWorld.EntityManager","get_ControllingEntity",entity);
        if (!h || r.Value<bool>(r.Invoke(r.Method(battle,"IsInBattle","System.Boolean",{entity},true),nullptr,{h}))) return false;
        for (auto mode:{"IsInFieldBattle","IsInKiBoBattle","IsInBossBattle"})
            if (r.Value<bool>(Static(r,battle,mode,"System.Boolean"))) return false;
        return !r.Value<bool>(Static(r,"Lens.Gameplay.Modules.BigWorld.BattleRelationUtil","IsInMyBusinessBattle","System.Boolean"));
    } catch (...) {return false;}
}
inline Object* Definition(Runtime& r,std::string_view name,int id) {
    const auto cls=std::string("Azur.Gameplay.Table.TD")+std::string(name);
    bool warn=false;
    auto* record=r.Invoke(r.Method(cls+"Table","GetData",cls,{"System.Int32","System.Boolean"},true),nullptr,{&id,&warn});
    if (!record || r.PropertyValue<int>(record,"id")!=id) throw std::runtime_error("Unverified configuration");
    return record;
}
inline std::string Name(Runtime& r,Object* row,int id) noexcept {
    try {
        auto* word=r.GetProperty(row,"name","Lens.Gameplay.Modules.BigWorld.Config.LangString");
        auto text=r.ReadString(r.GetProperty(word,"value","System.String"));
        if (text && !text->empty() && text->size()<160) return *text;
    } catch (...) {}
    return "#"+std::to_string(id);
}
// Resolve a static definition on the SDK tick only. Names are local preview
// labels, excluded from the serialized snapshot and its comparison key.
inline void RememberTitle(Runtime& r,skd_rank::BuildView& view,std::string_view type,int id) {
    if (id<=0 || view.names.contains(id)) return;
    try { view.names.emplace(id,Name(r,Definition(r,type,id),id)); } catch (...) {}
}

inline int Identity(Runtime& r,Object* actor,std::uint32_t player) noexcept {
    try {
        if (!actor || !player || r.TypeName(actor)!=heroType ||
            r.Read<std::uint32_t>(actor,"playerId","System.UInt32")!=player ||
            !r.Read<std::uint64_t>(actor,"guid","System.UInt64") ||
            !r.Value<bool>(Call(r,actor,"GetIsNormalHero","System.Boolean")) ||
            r.Value<bool>(Call(r,actor,"GetIsTrialHero","System.Boolean"))) return 0;
        const int hero=Int(r,actor,"serverConfigId");
        if (hero>0 && hero==Int(r,actor,"configId")) return hero;
    } catch (...) {}
    return 0;
}

inline void Equipment(Runtime& r, Object* hero,std::uint64_t owner,skd_rank::BuildView& dest) {
    auto& out=dest.data;
    auto get=[&](int guid,bool soul,int& slot) {
        constexpr auto world="Lens.Gameplay.Modules.Azur.AzurWorld";
        auto* mgr=soul?Static(r,world,"get_SoulEssenceMgr","Lens.Gameplay.Modules.BigWorld.SoulEssenceManager"):
                       Static(r,world,"get_AccessoryMgr","Azur.Gameplay.PlayerModule.AccessoryManager");
        if(!mgr) throw std::runtime_error("No item manager");
        auto* o=r.Invoke(r.Method(r.ClassOf(mgr),soul?"getsoulessenceItem":"getAccessory","@ref",{"System.Int32"}),mgr,{&guid});
        if (!o || Int(r,o,"guid")!=guid || r.Read<std::uint64_t>(o,"wearHero","System.UInt64")!=owner)
            throw std::runtime_error("Equipment ownership changed");
        const int id=Int(r,o,soul?"soulEssenceId":"accessoryId");
        auto* row=Definition(r,soul?"Soulessence":"Accessory",id);
        dest.names[id]=Name(r,row,id);
        const int level=Int(r,o,"level");
        if (soul) return Json::array({id,level,Int(r,o,"star")});
        slot=r.PropertyValue<int>(row,"type");
        return Json::array({id,level,r.Read<std::uint32_t>(o,"grade","System.UInt32"),r.Read<std::uint32_t>(o,"quality","System.UInt32")});
    };
    out["soul"]=nullptr;
    try {
        const int soul=Int(r,hero,"soulEssenceGuid");
        int slot{};
        if (!soul) out["soul"]=Json::array();
        else if (soul>0) out["soul"]=get(soul,true,slot);
    } catch (...) {}
    std::array<Json,5> gear{};
    try {
        auto* list=r.Read<Object*>(hero,"accessoryGuidList","System.Collections.Generic.List<System.Int32>");
        if (list) {
            const auto entries=r.Items(list,5);
            int known{};
            std::set<int> seen;
            for (auto* entry:entries) {
                const int guid=r.Value<std::int32_t>(entry);
                if (guid==0) {++known;continue;}
                if (guid<0 || !seen.insert(guid).second) throw std::runtime_error("Duplicate slot");
                int slot{};
                auto item=get(guid,false,slot);
                if (slot<1 || slot>5 || !gear[slot-1].is_null()) throw std::runtime_error("Invalid gear");
                gear[slot-1]=std::move(item);
                ++known;
            }
            if (known==5) for (auto& e:gear) if (e.is_null()) e=Json::array();
        }
    } catch (...) {gear={};}
    out["gear"]=gear;
}

// All externally shown entries in the CN and JP battle catalogues, plus
// permanent defensive, cooldown and element-specific modifiers. No flags,
// temporary fight modules or hidden internal counters are copied.
inline constexpr std::array VisibleStats{1,3,5,6,7,8,21,22,23,24,29,31,32,33,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,101,102,105,115,118,122,123,124,125,127,129,131,133,222,227,228,229,230,231};
inline bool ReadingAllowed(int id,std::int64_t value){
    if(!std::binary_search(VisibleStats.begin(),VisibleStats.end(),id))return false;
    if(id==1||id==3||id==5||id==229||id==230)return value>=0&&value<=100000000000LL;
    return value>=(id>=51&&id<=70?-10000:0)&&value<=1000000;
}
inline Json Standing(Runtime& r,Object* hero) noexcept {
    try {
        if (!Peaceful(r)) return nullptr;
        auto* info=r.Read<Object*>(hero,"attrModuleInfo","Azur.Gameplay.PlayerModule.AttrModuleInfo");
        if (!info) return nullptr;
        auto* modules=r.GetProperty(info,"moduels","@ref");
        if (!modules) return nullptr;
        for(auto* key:r.Keys(modules,64))
            if(r.Value<int>(key)==7)return nullptr;
        auto* displayed=r.GetProperty(hero,"displayAttrInfoDic","@ref");
        if (!displayed)return nullptr;
        std::map<int,std::int64_t> attrs;
        for(auto* a:r.Items(displayed,512)) {
            if (!a || r.TypeName(a)!="Azur.Gameplay.PlayerModule.AttrInfo")return nullptr;
            const auto id=Int(r,a,"id");
            if(!std::binary_search(VisibleStats.begin(),VisibleStats.end(),id))continue;
            if(Int(r,a,"deadTime")>0 || Int(r,a,"extraLimit")>0)continue;
            const auto v=r.Read<std::int64_t>(a,"attrValue","System.Int64");
            if(!ReadingAllowed(id,v))continue;
            if(!attrs.emplace(id,v).second)return nullptr;
        }
        if(!attrs.contains(1)||!attrs.contains(3)||!attrs.contains(5))return nullptr;
        Json result=Json::array();
        for(const auto& [id,value]:attrs)result.push_back({id,value});
        return result;
    } catch (...) {return nullptr;}
}

#include "panel_details.hpp"
#include "companion_reader.hpp"

inline std::shared_ptr<skd_rank::BuildView> Capture(Runtime& r,Object* actor,int id,
        const std::vector<InventoryItem>& inventory,const std::string& day,Object* selectedOwner) {
    auto view=std::make_shared<skd_rank::BuildView>();
    auto& out=view->data;
    auto version=r.ReadString(Static(r,"UnityEngine.Application","get_version","System.String"));
    if(!version || version->size()>30 || version->find_first_not_of("0123456789.")!=std::string::npos ||
       version->find('.')==std::string::npos)return {};
    out={{"hero",id},{"level",Int(r,actor,"lv")},{"rank",Int(r,actor,"heroRank")},
         {"star",Int(r,actor,"heroStar")},{"grade",Int(r,actor,"heroGrade")},{"patch",*version},
         {"pet",nullptr},{"skills",Json::array()},{"stats",Json::array()},{"stable",false}};
    view->names[id]=Name(r,Definition(r,"Hero",id),id);
    const auto guid=r.Read<std::uint64_t>(actor,"guid","System.UInt64");
    Equipment(r,actor,guid,*view);
    try {
        const auto pet=r.Read<std::uint64_t>(actor,"petId","System.UInt64");
        if(!pet)out["pet"]=0;
        else {
            InventoryItem row;
            if(selectedOwner)row=PetLookup(r,selectedOwner).Find(pet);
            else if(std::ranges::count(inventory,pet,&InventoryItem::guid)==1)
                row=*std::ranges::find(inventory,pet,&InventoryItem::guid);
            if(!row.pet)throw std::runtime_error("Unresolved partner");
            const int cfg=Int(r,row.pet,"configId");
            if(cfg>0){
                out["pet"]=cfg;view->boundGuid=pet;RememberTitle(r,*view,"Pet",cfg);
                auto bound=SelectedPet(r,row,day);
                if(bound&&bound->data.at("species")==cfg&&bound->data.at("patch")==*version){
                    out["companion"]=std::move(bound->data);
                    view->boundFactors=std::move(bound->localFactors);
                    view->boundTalents=std::move(bound->localTalents);
                }
            }
        }
    } catch (...) {}
    try {
        auto* list=r.Read<Object*>(actor,"skillDic","System.Collections.Generic.Dictionary<System.Int32,System.Int32>");
        if (list) {
            auto* get=r.Method(r.ClassOf(list),"get_Item","System.Int32",{"System.Int32"});
            std::map<int,int> skills;
            for(auto* k:r.Keys(list,128)) {
                int skill=r.Value<std::int32_t>(k);
                int lv=r.Value<std::int32_t>(r.Invoke(get,list,{&skill}));
                if(skill>0 && skill/100==id && lv>0 && lv<=100)skills[skill]=lv;
            }
            if(skills.size()<=18)
                for(auto [key,lv]:skills) {
                    out["skills"].push_back({key,lv});
                    RememberTitle(r,*view,"Skill",key);
                }
        }
    } catch (...) {}
    if(auto stats=Standing(r,actor);stats.is_array()){
        out["stable"]=true;
        out["stats"]=std::move(stats);
    }
    HeroGuide(r,id,*view);
    return view;
}


inline void Poll(Context& c,Runtime& r,Object* mine,const std::string& key,
                 const std::vector<InventoryItem>& inventory,bool direct=false,int pending=0,
                 std::shared_ptr<const skd_rank::RosterIndex> prior={}) noexcept {
    int wanted{};std::uint64_t epoch{},guid{};
    std::size_t offset{};
    std::string day;
    {
        std::scoped_lock lock(c.mutex);
        const auto& p=c.ranks;
        if(!p.builds.open || !p.builds.request || !SessionReady(c) || c.account!=key ||
           p.owner!=PlayerKey(c,key))return;
        wanted=p.builds.request;epoch=c.shareEpoch;
        if(direct&&(pending!=wanted||prior!=p.builds.scan))return;
        day=c.ledger.date;
        if(p.builds.pets){guid=p.builds.petGuid;offset=p.builds.petOffset;}
    }
    std::shared_ptr<skd_rank::BuildView> view;
    if(wanted==-2||wanted==-3){
        try{PollPet(c,r,mine,key,inventory,wanted,epoch,guid,offset,day);}catch(...){}
        return;
    }
    auto names=std::make_shared<std::map<int,std::string>>();
    auto levels=std::make_shared<std::map<int,int>>();
    try {
        auto* store=r.Read<Object*>(mine,"heroData","Azur.Gameplay.PlayerModule.HeroStore");
        auto* actors=Call(r,store,"GetAllHero","@ref");
        const auto who=r.PropertyValue<std::uint32_t>(mine,"playerId");
        for(auto* actor:r.Items(actors,300)) {
            const int id=Identity(r,actor,who);
            if(!id)continue;
            if(wanted<0) {
                try {names->emplace(id,Name(r,Definition(r,"Hero",id),id));(*levels)[id]=Int(r,actor,"lv");} catch(...) {}
            } else if (id==wanted) {
                if(view)throw std::runtime_error("Ambiguous character");
                view=Capture(r,actor,id,inventory,day,direct?mine:nullptr);
            }
        }
        Object* again{};
        if(CurrentPlayer(r,again)!=key || again!=mine)throw std::runtime_error("Account changed");
    } catch (...) {view.reset();names->clear();}
    std::scoped_lock lock(c.mutex);
    auto& p=c.ranks;auto& b=p.builds;
    if(!b.open || b.request!=wanted || epoch!=c.shareEpoch || !SessionReady(c) ||
       c.account!=key || p.owner!=PlayerKey(c,key))return;
    if(b.selectedLevel && wanted>0) {
        if(!view || view->data.value("level",0)!=b.selectedLevel)view.reset();
        else {
            const auto it=view->names.find(wanted);
            names->emplace(wanted,it==view->names.end()?"#"+std::to_string(wanted):it->second);
            b.actors=names;
        }
    }
    if(b.verify){ConfirmSelection(c,b,view);return;}
    if(wanted<0) { b.actors=names;b.actorLevels=levels;b.error=names->empty(); }
    else if(view && (!b.checking || !SamePreview(*b.checking,*view))) {
        // Selection and equipment must be stable across two scan callbacks.
        if(++b.retries<4) {b.checking=view;return;}
        b.error=true;
    } else {
        b.preview=view;b.error=!view;
        b.attachPet=false; // opt in again for every new preview
        b.expires=GetTickCount64()+300000;
    }
    b.request=0;b.checking.reset();b.retries=0;
}

// Short on-demand callback on Update. Keep the daily sampler at its own
// cadence. Reacquire the live dictionary each time, never pin game objects.
inline CabbirdStatusV1 CABBIRD_CALL ReadSelection(void* raw,const CabbirdIl2CppApiV2* api) noexcept {
    auto& c=*static_cast<Context*>(raw);
    try{
        if(!api||api->api_version!=2u)return Ok();
        Runtime r(*api);Object* mine{};
        const auto key=CurrentPlayer(r,mine);
        if(!mine||key.empty())return Ok();
        int wanted{};
        std::shared_ptr<const skd_rank::RosterIndex> scan;
        std::uint64_t guid{};
        {
            std::scoped_lock lock(c.mutex);
            auto& b=c.ranks.builds;
            if(!b.open||!b.request||!SessionReady(c)||key!=c.account||c.ranks.owner!=PlayerKey(c,key))return Ok();
            wanted=b.request;scan=b.scan;guid=b.petGuid;
        }
        std::vector<InventoryItem> slice;
        if(wanted==-2&&!scan)return Ok(); // The ordinary scan supplies the keys once.
        if(wanted==-3){
            if(auto pet=PetLookup(r,mine).Find(guid);pet.pet)slice.push_back(pet);
        }
        Poll(c,r,mine,key,slice,true,wanted,scan);
    }catch(...){}
    return Ok();
}
} // namespace panel_reader
