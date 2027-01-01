// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

// Accept seconds or milliseconds only when the elapsed clock agrees with
// the same completed server interval. We never export either timestamp.
inline int ClearSeconds(std::int64_t now,std::int64_t start,std::int64_t end,
                        std::int64_t passed) noexcept {
    if (now<1500000000 || now>4102444800 || start<=0 || end<=start || passed<=0) return 0;
    const bool ms=end>=1000000000000;
    const auto unit=ms?1000:1;
    if (end<(now-600)*unit || end>(now+3)*unit ||
        end-start>21600*unit || passed>21600000) return 0;
    const auto span=(end-start)*(1000/unit);
    const auto exact=[&](std::int64_t t) {
        return t>=1000 && t<=21600000 && std::abs(t-span)<=(ms?100:999);
    };
    const bool seconds=exact(passed*1000),milliseconds=exact(passed);
    if (seconds==milliseconds) return 0;
    return static_cast<int>(seconds?passed:passed/1000);
}

inline Json Settlement(Runtime& r,std::uint32_t owner,Object* actor,int id,int level,
                       std::int64_t now) noexcept {
    try {
        constexpr auto ui="Azur.Gameplay.UI.UIManager";
        constexpr auto kind="Lens.Gameplay.UI.EBattleStatScope";
        constexpr auto stage="Protocal.Cs.MultiCampaignStatus";
        constexpr auto table="Azur.Gameplay.Table.TDDungeonTable";
        constexpr auto dungeon="Azur.Gameplay.Table.TDDungeon";
        auto* name=r.String("PageMultiBattleStat");
        const auto* shown=r.Method(ui,"IsPageOpeningOrOpened","System.Boolean",{"System.String"},true);
        if (!owner || !now || !r.Value<bool>(r.Invoke(shown,nullptr,{name}))) return nullptr;
        const auto* current=r.Method(ui,"GetPage","Azur.Gameplay.UI.Page",{"System.String"},true);
        auto* page=r.Invoke(current,nullptr,{name});
        if(!page || r.TypeName(page)!="Lens.Gameplay.UI.PageMultiBattleStat")return nullptr;
        const auto scope=r.Read<std::int32_t>(page,"m_CurScope",kind);
        if(scope!=r.Enum(kind,"Global") && scope!=r.Enum(kind,"Boss"))return nullptr;

        auto* mgr=Static(r,"Lens.Gameplay.Modules.Azur.AzurWorld","get_MultipleDungeonMgr",
                         "Azur.Gameplay.Dungeon.MultipleDungeonManager");
        if(!r.Value<bool>(Call(r,mgr,"get_IsBattleSceneActive","System.Boolean")) ||
           !r.Value<bool>(Call(r,mgr,"CheckIsWin","System.Boolean")))return nullptr;
        auto* data=Call(r,mgr,"GetMultiplePlayingData","Azur.Gameplay.Dungeon.MultiplePlayingData");
        auto key=r.Value<int>(Call(r,mgr,"GetDungeonID","System.Int32"));
        const int count=r.Value<int>(Call(r,mgr,"GetTeamMemberCount","System.Int32"));
        if (key<=0 || !data || count<1 || count>12 || Int(r,data,"dungeonId")!=key ||
            Int(r,data,"teamMemberCount")!=count ||
            r.PropertyValue<int>(data,"GetServerStage",stage)!=r.Enum(stage,"McstWin"))return nullptr;
        const int seconds=ClearSeconds(now,r.PropertyValue<std::int64_t>(data,"GetDungeonStartTimeStamp"),
            r.PropertyValue<std::int64_t>(data,"GetDungeonEndTimeStamp"),
            r.PropertyValue<std::int64_t>(data,"GetDungeonPassTime"));
        if (!seconds)return nullptr;
        auto* scene=Call(r,data,"GetDungeonScene","Azur.Gameplay.Table.TDDungeonScene");
        const int sceneId=r.PropertyValue<int>(scene,"id");
        if (sceneId<=0 || r.PropertyValue<bool>(scene,"HasTrialFormation"))return nullptr;
        auto* config=Definition(r,"Dungeon",key);
        const int difficulty=r.PropertyValue<int>(config,"diffType");
        const int mode=r.PropertyValue<int>(config,"dungeonSystemType");
        if(difficulty<0 || difficulty>10000 || mode<=0)return nullptr;
        int boss{};
        if(!r.Value<bool>(r.Invoke(r.Method(table,"IsRandomDungeon","System.Boolean",{dungeon},true),
                                    nullptr,{r.Payload(config)}))) {
            boss=r.Value<int>(r.Invoke(r.Method(table,"GetDungeonEnemyBoss","System.Int32",{"System.Int32"},true),
                                       nullptr,{&key}));
        }
        // Do not traverse other members' heroes, or read even the local name.
        auto rows=r.Items(Call(r,page,"get_m_CurData","@ref"),13);
        if(rows.size()!=static_cast<std::size_t>(count))return nullptr;
        Object* mine{};
        for (auto* row:rows) {
            if(!row || r.TypeName(row)!="Lens.Gameplay.UI.BattleStatPlayerData")return nullptr;
            if(r.Read<std::uint64_t>(row,"playerId","System.UInt64")!=owner)continue;
            if(mine)return nullptr;
            mine=row;
        }
        if(!mine)return nullptr;
        const auto guid=r.Read<std::uint64_t>(actor,"guid","System.UInt64");
        auto* heroes=r.Read<Object*>(mine,"Heroes","System.Collections.Generic.List<Lens.Gameplay.UI.BattleStatHeroData>");
        Object* result{};
        for(auto* entry:r.Items(heroes,12)){
            if(!entry || r.TypeName(entry)!="Lens.Gameplay.UI.BattleStatHeroData")return nullptr;
            if(r.Read<std::uint64_t>(entry,"HeroGuid","System.UInt64")!=guid)continue;
            if(result || Int(r,entry,"HeroId")!=id || Int(r,entry,"HeroLevel")!=level)return nullptr;
            result=entry;
        }
        if(!result || !guid || r.Invoke(current,nullptr,{name})!=page ||
           r.Read<std::int32_t>(page,"m_CurScope",kind)!=scope)return nullptr;
        const auto amount=[&](std::string_view field){
            const float n=r.Read<float>(result,field,"System.Single");
            if(!std::isfinite(n)||n<0 || static_cast<double>(n)>=1e12)throw std::runtime_error("Invalid settlement");
            return static_cast<std::int64_t>(n);
        };
        return {{"dungeon",key},{"difficulty",difficulty},{"scene",sceneId},{"mode",mode},
                {"enemy",(std::max)(0,boss)},{"party",count},{"seconds",seconds},
                {"scope",scope==r.Enum(kind,"Global")?0:1},
                {"damage",amount("HeroDamage")},{"healing",amount("HeroHeal")}};
    } catch (...) {return nullptr;}
}
