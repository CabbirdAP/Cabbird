// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

// Included inside panel_reader. Only resolve selected, live rows through
// typed CN / JP getters. None of the catalogue or localized text is saved.
using Guide=skd_rank::LocalGuide;
inline std::string DisplayText(Runtime& r,Object* row,const char* field) {
    auto* lang=r.GetProperty(row,field,"Lens.Gameplay.Modules.BigWorld.Config.LangString");
    auto text=r.ReadString(r.GetProperty(lang,"value","System.String"));
    if(!text || text->empty() || text->size()>1400)return {};
    std::string plain;
    bool tag=false;
    for(char ch:*text){
        if(ch=='<')tag=true;
        else if(ch=='>')tag=false;
        else if(!tag)plain+=static_cast<unsigned char>(ch)<32?' ':ch;
    }
    if(tag || plain.find("##")!=plain.npos || plain.find("://")!=plain.npos)return {};
    return plain;
}

inline Object* PairRecord(Runtime& r,std::string_view table,const char* getter,int key,int index,bool list=false) {
    auto name="Azur.Gameplay.Table.TD"+std::string(table);
    return r.Invoke(r.Method(name+"Table",getter,list?"@ref":name,{"System.Int32","System.Int32"},true),
                    nullptr,{&key,&index});
}

inline void AddAttribute(Runtime& r,Guide::Part& item,int stat,int value) noexcept {
    try{
        if(stat<=0 || item.attrs.size()>=6)return;
        bool warn=false;
        constexpr auto info="Azur.Gameplay.Table.TDBattleInfo";
        auto* data=r.Invoke(r.Method("Azur.Gameplay.Table.TDBattleInfoTable","GetData",info,
            {"System.Int32","System.Boolean"},true),nullptr,{&stat,&warn});
        if(!data || r.PropertyValue<int>(data,"attrVal")!=stat)return;
        auto title=DisplayText(r,data,"name");
        const bool percent=r.PropertyValue<int>(data,"isRatio")!=0;
        if(!title.empty())item.attrs.push_back({std::move(title),value,percent});
    }catch(...){}
}
inline void BaseAttributes(Runtime& r,Guide::Part& target,int id,int level) {
    if(id<=0 || id>2000000 || level<=0 || level>250)return;
    auto* record=Definition(r,"SoulessenceValue",id*1000+level);
    const auto source=r.ReadString(r.GetProperty(record,"baseAttribute","System.String"));
    if(!source||source->size()>480)return;
    std::string_view text=*source;
    while(!text.empty()){
        const auto end=text.find('|');
        const auto entry=text.substr(0,end);
        const auto sep=entry.find('#');
        if(sep!=entry.npos){
            int stat{},value{};
            const char* first=entry.data(),*last=first+entry.size();
            const auto a=std::from_chars(first,first+sep,stat);
            const auto b=std::from_chars(first+sep+1,last,value);
            if(a.ec==std::errc{}&&a.ptr==first+sep&&b.ec==std::errc{}&&b.ptr==last)
                AddAttribute(r,target,stat,value);
        }
        if(end==text.npos)break;
        text.remove_prefix(end+1);
    }
}

inline void GearGuide(Runtime& r,const Json& gear,Guide& guide,std::map<int,int>& sets) {
    if(!gear.is_array()||gear.size()!=4)return;
    const int id=gear[0].get<int>(),level=gear[1].get<int>(),stars=gear[2].get<int>(),q=gear[3].get<int>();
    auto* piece=Definition(r,"Accessory",id);
    auto& target=guide.parts[id];
    const int family=r.PropertyValue<int>(piece,"setId");
    if(family>0)++sets[family];
    try{if(q>0)target.quality=DisplayText(r,Definition(r,"AccessoryQuality",q),"name");}catch(...){}
    for(auto field:{"mainAttr","elementAttr"})try{
        const int group=r.PropertyValue<int>(piece,field);
        if(group<=0)continue;
        auto* list=PairRecord(r,"AccessoryMain","GetTplsByGroupIdAndLevel",group,level,true);
        for(auto* row:r.Items(list,6)){
            if(!row || r.PropertyValue<int>(row,"groupId")!=group || r.PropertyValue<int>(row,"level")!=level)continue;
            const auto stats=r.Ints(r.GetProperty(row,"battleInfo","@ref"),8);
            if(stats.size()==1)AddAttribute(r,target,stats.front(),r.PropertyValue<int>(row,"value"));
        }
    }catch(...){}
    const int group=r.PropertyValue<int>(piece,"subAttr");
    if(group<=0 || stars<0 || stars>12)return;
    // A skill's later tier replaces its previous level in that slot.
    // The getter can return only the unlocks for one specific tier.
    std::map<int,std::array<int,3>> slots;
    for(int tier=0;tier<=stars;++tier)try{
        auto* list=PairRecord(r,"AccessorySkillEntry","GetTplsByAccessoryIdAndStar",id,tier,true);
        for(auto* row:r.Items(list,16)){
            if(!row || r.PropertyValue<int>(row,"groupId")!=group)continue;
            const int pos=r.PropertyValue<int>(row,"subAttrId"),at=r.PropertyValue<int>(row,"star");
            if(pos<1 || pos>6 || at<0 || at>stars || (slots.contains(pos)&&slots.at(pos)[0]>=at))continue;
            slots[pos]={at,r.PropertyValue<int>(row,"skillId"),r.PropertyValue<int>(row,"skillLv")};
        }
    }catch(...){}
    for(const auto& [pos,data]:slots)try{
        auto* row=PairRecord(r,"SkillEntry","GetTplBySkillEntryIdAndLv",data[1],data[2]);
        if(!row||r.PropertyValue<int>(row,"skillEntryId")!=data[1]||r.PropertyValue<int>(row,"skillLv")!=data[2])continue;
        auto key=DisplayText(r,row,"skillName");
        if(!key.empty())target.skills[pos]={std::move(key),data[2]};
    }catch(...){}
}

inline void HeroGuide(Runtime& r,int id,skd_rank::BuildView& view) {
    auto& guide=view.guide;
    try{
        auto* base=Definition(r,"Hero",id);
        for(auto field:{"element","subElement"}){
            const auto elem=r.PropertyValue<int>(base,field);
            if(elem>0 && elem<10 && (guide.elements.empty()||guide.elements.front()!=elem))
                guide.elements.push_back(elem);
        }
    }catch(...){}
    guide.stages.resize(6);
    for(int stage=1;stage<=6;++stage)try{
        auto* entry=PairRecord(r,"HeroGrade","GetDataByHero",id,stage);
        if(entry&&r.PropertyValue<int>(entry,"heroId")==id&&r.PropertyValue<int>(entry,"grade")==stage)
            guide.stages[stage-1]=DisplayText(r,entry,"title");
    }catch(...){}
    std::map<int,int> active;
    for(const auto& gear:view.data.at("gear"))try{GearGuide(r,gear,guide,active);}catch(...){}
    const auto& soul=view.data.at("soul");
    if(soul.is_array()&&soul.size()==3)try{
        const int item=soul[0].get<int>();
        BaseAttributes(r,guide.parts[item],item,soul[1].get<int>());
    }catch(...){}
    for(auto [set,count]:active)try{
        auto* entry=Definition(r,"AccessorySet",set);
        auto name=DisplayText(r,entry,"name");
        if(name.empty())continue;
        for(auto* row:r.Items(r.GetProperty(entry,"skill","@ref"),6)){
            const auto spec=r.Ints(row,4);
            if(spec.size()!=2||spec.front()<1||spec.front()>count)continue;
            auto* tier=PairRecord(r,"SkillLevel","GetSkillLevel",spec[1],1);
            if(!tier || r.PropertyValue<int>(tier,"skillId")!=spec[1] || r.PropertyValue<int>(tier,"level")!=1)continue;
            auto detail=DisplayText(r,tier,"skillDescribe");
            if(!detail.empty())guide.sets.push_back({name,spec[0],std::move(detail)});
        }
    }catch(...){}
}

inline void PetGuide(Runtime& r,Object* pet,int id,skd_rank::BuildView& view) {
    try{
        auto* row=Definition(r,"Pet",id);
        for(int el:r.Ints(r.GetProperty(row,"element","@ref"),6))
            if(el>=0&&el<10&&view.guide.elements.size()<2)view.guide.elements.push_back(el);
        const auto form=view.data.at("form").get<int>();
        if(form!=1&&form!=3)return;
        const auto keys=r.Ints(r.GetProperty(row,"petSpecial","@ref"),12);
        const auto layers=r.Items(r.GetProperty(row,"kiboBoxCardIconSp","@ref"),12);
        if(keys.empty()||keys.size()!=layers.size())return;
        const int chosen=keys.size()==1?keys[0]:r.Value<int>(Call(r,pet,"GetSpecialParam","System.Int32"));
        if(chosen<1||chosen>3||std::ranges::count(keys,chosen)!=1)return;
        const auto n=static_cast<std::size_t>(std::ranges::find(keys,chosen)-keys.begin());
        const auto wanted="UI/Texture/PetBoxIcon/tex_pet_kibo_card_kibo_"+std::to_string(id)+"_s"+std::to_string(chosen)+".png";
        for(auto* layer:r.Items(layers[n],16)){
            const auto path=r.ReadString(layer);
            if(path&&*path==wanted){view.data["variant"]=chosen;return;}
        }
    }catch(...){}
}

