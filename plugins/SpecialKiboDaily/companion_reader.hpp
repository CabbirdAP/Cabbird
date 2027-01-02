// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
// Included inside panel_reader. Inventory GUIDs only identify a live row
// on this device. Ship only the projection formed by PetData below.
inline std::string PetName(Runtime& r,int id){
    auto* species=SpeciesData(r,id);
    const auto name=species?TableName(r,species):std::string{};
    return name.empty()?"#"+std::to_string(id):name;
}
inline std::shared_ptr<skd_rank::BuildView> PetData(const CaptureEntry& e,
        const std::vector<int>& genes,std::string patch,std::string day) {
    if(e.configId<=0 || e.lv<=0 || e.lv>999 || e.special>5 || patch.size()>30 ||
       patch.find_first_not_of("0123456789.")!=std::string::npos || patch.find('.')==std::string::npos ||
       !std::ranges::all_of(e.gradeLevels,[](int v){return v>=1 && v<=9;}))return {};
    auto view=std::make_shared<skd_rank::BuildView>();
    view->data={{"species",e.configId},{"level",e.lv},{"form",e.special},{"day",std::move(day)},
        {"patch",std::move(patch)},{"axes",e.gradeLevels},{"work",skd_share::LaborSet(e.laborGrades)},
        {"genes",genes},{"traits",skd_share::TalentSet(e.talentIds)},{"factor",e.currentFactor.value_or(-1)}};
    return view;
}
// PetStore returns the final attribute (flat values or basis points), not
// a comprehension tier. Use the dictionary to distinguish absent from zero.
// Read only the chosen pet, never the whole inventory or an ally.
inline Json CompanionStats(Runtime& r,Object* pet,std::uint64_t guid) noexcept {
    try{
        if(!pet||!guid||!Peaceful(r)||r.Read<std::uint64_t>(pet,"guid","System.UInt64")!=guid)return nullptr;
        Object* mine{};
        if(CurrentPlayer(r,mine).empty()||!mine)return nullptr;
        auto* store=r.GetProperty(mine,"petData","Lens.Gameplay.UI.PetStore");
        if(!store)return nullptr;
        constexpr auto type="Lens.Gameplay.UI.PetAttrCalcContext";
        auto* ctx=r.Invoke(r.Method(type,"Create",type,{"Lens.Gameplay.UI.PetData"},true),nullptr,{pet});
        if(!ctx||r.Read<std::uint64_t>(ctx,"guid","System.UInt64")!=guid)return nullptr;
        auto* values=r.Invoke(r.Method(r.ClassOf(store),"GetPetAttrs",
            "System.Collections.Generic.Dictionary<System.Int32,System.Single>",{"System.UInt64",type}),store,{&guid,ctx});
        if(!values)return nullptr;
        auto* final=r.Method(r.ClassOf(store),"GetPetAttrFinalValue","System.Int32",{"System.UInt64","System.UInt32"});
        auto* get=r.Method(r.ClassOf(values),"get_Item","System.Single",{"System.Int32"});
        std::map<int,std::int64_t> result;
        for(auto* key:r.Keys(values,512)){
            int id=r.Value<int>(key);
            if(!std::binary_search(VisibleStats.begin(),VisibleStats.end(),id))continue;
            try{
            auto attr=static_cast<std::uint32_t>(id);
            const auto observed=r.Value<float>(r.Invoke(get,values,{&id}));
            if(!std::isfinite(observed))continue;
            // Formatting follows the same game getter as inventory_native.
            const auto shown=r.Value<std::int32_t>(r.Invoke(final,store,{&guid,&attr}));
            if(shown==0&&std::abs(observed)>=1.f)continue;
            const bool flat=id==1||id==3||id==5||id==229||id==230;
            const auto raw=std::int64_t(shown)*(flat?10000LL:1LL);
            if(ReadingAllowed(id,raw))result.emplace(id,raw);
            }catch(...){continue;}
        }
        if(!result.contains(5)||result.at(5)<=0||!result.contains(1)||!result.contains(3))return nullptr;
        Json rows=Json::array();
        for(const auto& [id,raw]:result)rows.push_back({id,raw});
        return rows;
    }catch(...){return nullptr;}
}

// These fields belong only to the explicitly selected current snapshot.
// A later level or work assignment cannot enrich a capture retroactively.
inline void ExtraCompanion(Runtime& r,Object* pet,const CaptureEntry& e,Json& doc){
    if(auto stats=CompanionStats(r,pet,e.guid);stats.is_array())doc["stats"]=std::move(stats);
    if(e.currentCrown>0 && e.currentCrown<=6)doc["crown"]=e.currentCrown;
    try{
        auto rank=r.Read<std::uint32_t>(pet,"rank","System.UInt32");
        if(rank<=100)doc["rank"]=rank;
        auto favor=r.Read<std::uint32_t>(pet,"favorLv","System.UInt32");
        if(favor<=1000)doc["favor"]=favor;
    }catch(...){}
    try{
        auto* list=r.Ref(pet,"comprehension","System.Collections.Generic.List<Protocal.Cs.Comprehension>");
        auto readings=Json::array({nullptr,nullptr,nullptr,nullptr,nullptr,nullptr});
        bool any=false;
        for(auto* row:r.Items(list,16))if(row){
            const auto id=r.PropertyValue<std::uint32_t>(row,"attrId");
            const auto at=std::ranges::find(skd_share::Axes,id);
            if(at==skd_share::Axes.end())continue;
            const auto v=r.PropertyValue<int>(row,"value");
            if(v<=0)continue;
            readings[std::size_t(at-skd_share::Axes.begin())]=v;
            any=true;
        }
        if(any)doc["potential"]=std::move(readings);
    }catch(...){}
    try{
        auto* list=Call(r,pet,"GetLaborInfoList","System.Collections.Generic.List<Protocal.Cs.laborInfo>");
        std::map<int,int> limits;
        for(auto* row:r.Items(list,32))if(row){
            const auto id=r.PropertyValue<std::uint32_t>(row,"laborId");
            const auto limit=r.PropertyValue<std::uint32_t>(row,"upperLaborGrade");
            for(const auto& w:doc.at("work"))
                if(w[0]==id&&limit>0&&limit<=10000&&w[1]<=limit)limits.emplace(int(id),int(limit));
        }
        for(const auto& [id,limit]:limits)doc["ceilings"].push_back({id,limit});
    }catch(...){}
}
inline std::shared_ptr<skd_rank::BuildView> SelectedPet(Runtime& r,
        const InventoryItem& item,const std::string& day) {
    CaptureEntry e{};
    e.guid=item.guid;e.special=item.special;
    e.configId=Int(r,item.pet,"configId");e.lv=Int(r,item.pet,"lv");
    std::vector<int> genes;
    ReadPetExtras(r,item.pet,SpeciesData(r,e.configId),e,false,&genes);
    auto patch=r.ReadString(Static(r,"UnityEngine.Application","get_version","System.String"));
    if(!patch)return {};
    auto view=PetData(e,genes,*patch,day);
    if(!view)return {};
    if(ReadSixStats(r,item.pet,e))view->data["values"]=MeasuredSix(e);
    ExtraCompanion(r,item.pet,e,view->data);
    PetGuide(r,item.pet,e.configId,*view);
    view->names[e.configId]=PetName(r,e.configId);
    view->localFactors=e.factorNames;
    view->localTalents=e.talentNames;
    return view;
}

// A read-only inventory count, scoped to the selected species and captured
// in the same two passes as the level and aptitudes. Incomplete enumerations
// stay unknown. Local instance keys never enter the wire representation.
template<class Rows,class Id>
inline int PetStock(const Rows& inventory,int selected,Id species) {
    if(inventory.size()>=4096)return 0;
    std::set<std::uint64_t> seen;
    int total=0;
    for(const auto& item:inventory) {
        if(!item.guid||!seen.insert(item.guid).second)return 0;
        const int id=species(item);
        if(id<=0)return 0;
        if(id==selected)++total;
    }
    return total;
}

// Only the two observations of a selected row may reach the save path.
// A confirmation is revalidated on the game callback, never on Render.
inline bool SamePreview(const skd_rank::BuildView& a,const skd_rank::BuildView& b){
    return a.data==b.data && a.boundGuid==b.boundGuid;
}
inline void ConfirmSelection(Context& c,skd_rank::Builds& b,
                            const std::shared_ptr<skd_rank::BuildView>& now){
    b.verify=false;b.request=0;
    if(!b.preview||!now||!SamePreview(*now,*b.preview)||GetTickCount64()>=b.expires){
        b.preview.reset();b.confirm=false;b.stale=true;
        return;
    }
    if(!RequestRank(c,RankCommand::SavePanel))b.confirm=false;
}

inline int LocalPoints(Runtime& r,Object* pet,std::array<int,6>& grades) noexcept {
    try{
        AxisReadings axes;
        auto* list=r.Ref(pet,"comprehension","System.Collections.Generic.List<Protocal.Cs.Comprehension>");
        for(auto* item:r.Items(list,16u))if(item)
            axes.Add(r.PropertyValue<std::uint32_t>(item,"attrId"),r.PropertyValue<std::uint32_t>(item,"level"),0);
        if(!axes.current.Complete())return 0;
        int points{};
        std::copy(axes.current.levels.begin(),axes.current.levels.end(),grades.begin());
        for(const int grade:grades)points+=grade;
        return points;
    }catch(...){return 0;}
}


struct PetLookup {
    Runtime& r;
    Object* dict{};
    decltype(std::declval<Runtime&>().Method(std::declval<rt::ClassInfo*>(),"","",{})) contains{},get{};
    PetLookup(Runtime& runtime,Object* mine):r(runtime){
        auto* store=r.GetProperty(mine,"petData","Lens.Gameplay.UI.PetStore");
        if(!store)throw std::runtime_error("Pet store unavailable");
        auto* method=r.Method(r.ClassOf(store),"GetOwnPetDic",
            "System.Collections.Generic.Dictionary<System.UInt64,Lens.Gameplay.UI.PetData>");
        dict=r.Invoke(method,store);
        if(!dict)throw std::runtime_error("Pet dictionary unavailable");
        contains=r.Method(r.ClassOf(dict),"ContainsKey","System.Boolean",{"System.UInt64"});
        get=r.Method(r.ClassOf(dict),"get_Item","Lens.Gameplay.UI.PetData",{"System.UInt64"});
    }
    InventoryItem Find(std::uint64_t guid) const {
        if(guid&&r.Value<bool>(r.Invoke(contains,dict,{&guid}))){
            auto* pet=r.Invoke(get,dict,{&guid});
            if(pet&&r.TypeName(pet)=="Lens.Gameplay.UI.PetData"&&r.Read<std::uint64_t>(pet,"guid","System.UInt64")==guid){
                auto form=r.Read<std::int32_t>(pet,"special","Protocal.Cs.PetSpecialType");
                if(form>=0&&form<=5)return {guid,static_cast<unsigned>(form),pet};
            }
        }
        return {guid,0,nullptr};
    }
};

// Index only on demand. No SDK objects survive the callback. Publish an
// immutable slice to the UI so browsing and filtering can start immediately.
inline void IndexPets(Context& c,Runtime& r,Object* mine,const std::string& key,
                      const std::vector<InventoryItem>& inventory,std::uint64_t epoch){
    std::shared_ptr<const skd_rank::RosterIndex> prior;
    {
        std::scoped_lock lock(c.mutex);
        prior=c.ranks.builds.scan;
    }
    auto scan=prior?std::make_shared<skd_rank::RosterIndex>(*prior):std::make_shared<skd_rank::RosterIndex>();
    std::map<std::uint64_t,const InventoryItem*> lookup;
    bool valid=true;
    try{
        if(!prior){
            for(auto& item:inventory)if(item.guid&&!lookup.emplace(item.guid,&item).second)
                lookup[item.guid]=nullptr;
            for(auto i=lookup.rbegin();i!=lookup.rend();++i)if(i->second)scan->ids.push_back(i->first);
        }
        std::optional<PetLookup> direct;
        if(prior)direct.emplace(r,mine);
        const auto start=std::chrono::steady_clock::now();
        const auto begin=scan->next;
        while(scan->next<scan->ids.size()&&scan->next-begin<96){
            if(scan->next>begin&&std::chrono::steady_clock::now()-start>std::chrono::milliseconds(4))break;
            const auto idKey=scan->ids[scan->next++];
            try{
                const auto item=direct?direct->Find(idKey):*lookup.at(idKey);
                if(!item.pet)continue;
                const auto id=Int(r,item.pet,"configId"),level=Int(r,item.pet,"lv");
                if(id<=0||level<=0)continue;
                auto& name=scan->labels[id];
                if(name.empty())name=PetName(r,id);
                std::array<int,6> grades{};
                const int points=LocalPoints(r,item.pet,grades);
                scan->rows.push_back({item.guid,name,level,item.special,id,points,grades});
            }catch(...){}
        }
        Object* again{};
        valid=CurrentPlayer(r,again)==key&&again==mine;
    }catch(...){valid=false;}
    std::scoped_lock lock(c.mutex);
    auto& p=c.ranks;auto& b=p.builds;
    if(!b.open||!b.pets||b.request!=-2||b.scan!=prior||c.shareEpoch!=epoch||
       !SessionReady(c)||c.account!=key||p.owner!=PlayerKey(c,key))return;
    if(!valid){b.error=true;b.request=0;return;}
    b.scan=scan;
    b.petList=std::shared_ptr<const std::vector<skd_rank::PetOption>>(scan,&scan->rows);
    b.matches=std::make_shared<const std::vector<std::size_t>>(skd_rank::FilterPets(scan->rows,b.picker));
    b.petTotal=b.matches->size();
    b.petMore=scan->next<scan->ids.size();
    if(!b.petMore){b.request=0;b.error=scan->rows.empty()&&!scan->ids.empty();}
}
inline void PollPet(Context& c,Runtime& r,Object* mine,const std::string& key,
                    const std::vector<InventoryItem>& inventory,int wanted,
                    std::uint64_t epoch,std::uint64_t guid,std::size_t offset,const std::string& day) {
    if(wanted==-2){IndexPets(c,r,mine,key,inventory,epoch);return;}
    std::shared_ptr<skd_rank::BuildView> view;
    try {
        if(wanted==-3&&guid){
            auto it=std::ranges::find(inventory,guid,&InventoryItem::guid);
            if(it!=inventory.end()&&std::ranges::count(inventory,guid,&InventoryItem::guid)==1)
                view=SelectedPet(r,*it,day);

        }
        Object* again{};
        if(CurrentPlayer(r,again)!=key||again!=mine)view.reset();
    }catch(...){view.reset();}
    std::scoped_lock lock(c.mutex);
    auto& p=c.ranks;auto& b=p.builds;
    if(!b.open||!b.pets||b.request!=wanted||b.petGuid!=guid||b.petOffset!=offset||
       c.shareEpoch!=epoch||!SessionReady(c)||c.account!=key||p.owner!=PlayerKey(c,key)||c.ledger.date!=day)return;
    if(b.verify){ConfirmSelection(c,b,view);return;}
    if(view&&b.scan&&!b.petMore&&b.scan->rows.size()==b.scan->ids.size()){
        const int species=view->data.at("species").get<int>();
        view->sameSpecies=PetStock(b.scan->rows,species,[](const auto& item){return item.id;});
    }
    if(view&&(!b.checking||!SamePreview(*b.checking,*view))){
        if(++b.retries<4){b.checking=view;return;}
        b.error=true;
    }else{
        b.preview=view;b.error=!view;
        b.expires=GetTickCount64()+300000;
    }
    b.request=0;b.checking.reset();b.retries=0;
}
