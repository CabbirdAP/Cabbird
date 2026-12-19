// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "live_meter.hpp"
#include "cabbird/plugin_support/automation.hpp"

namespace damage_stats {
namespace managed = cabbird::plugins::automation;
// battle_info distinguishes display ratios from combat fractions. CRI and
// cooldown reductions are already in basis points. Lookup uses enum names,
// while labelId only selects the existing localized build attribute.
enum class StatGroup { Base, Advanced, Recovery, Elements };
struct CombatField {
    const char* name;
    const char* key;
    unsigned labelId;
    bool ratio, fractional;
    StatGroup group;
};
inline constexpr CombatField combatFields[]{
    {"ATK", "attack", 1, false, false, StatGroup::Base},
    {"DEF", "defense", 3, false, false, StatGroup::Base},
    {"CRI", "crit_rate_bp", 7, true, false, StatGroup::Base},
    {"CRI_DMG", "crit_dmg_bp", 8, true, true, StatGroup::Base},
    {"SHOOT_DMGUP", "bonus_bp", 21, true, true, StatGroup::Base},
    {"SUFFER_DMGDOWN", "reduction_bp", 22, true, true, StatGroup::Base},
    {"MASTERY", "ex_intensity", 229, false, false, StatGroup::Advanced},
    {"BREAK_VALUE", "break_value", 230, false, false, StatGroup::Advanced},
    {"MASTERY_INC", "ex_crit_bp", 231, true, false, StatGroup::Advanced},
    {"WDM_TAG_HEAVYATTACK", "stagger_bp", 222, true, true, StatGroup::Advanced},
    {"PERPIERCING", "penetration_bp", 29, true, true, StatGroup::Advanced},
    {"PIERCING", "penetration", 107, false, false, StatGroup::Advanced},
    {"CD_SKILL", "skill_cd_bp", 115, true, false, StatGroup::Advanced},
    {"CD_SKILL_3", "chime_cd_bp", 118, true, false, StatGroup::Advanced},
    {"SHOOT_HEALUP", "healing_bp", 23, true, true, StatGroup::Recovery},
    {"SUFFER_HEALUP", "received_bp", 24, true, true, StatGroup::Recovery},
    {"SPGETUP", "energy_bp", 105, true, true, StatGroup::Recovery},
    {"SPGETUP_ATK", "attack_energy_bp", 228, true, true, StatGroup::Recovery},
    {"SPR_SEC", "sp_sec", 110, false, false, StatGroup::Recovery},
    {"NORMAL_SHOOTDMGUP", "normal_damage_bp", 51, true, true, StatGroup::Elements},
    {"FIRE_SHOOTDMGUP", "fire_damage_bp", 52, true, true, StatGroup::Elements},
    {"WIND_SHOOTDMGUP", "wind_damage_bp", 53, true, true, StatGroup::Elements},
    {"EARTH_SHOOTDMGUP", "earth_damage_bp", 54, true, true, StatGroup::Elements},
    {"WOOD_SHOOTDMGUP", "wood_damage_bp", 55, true, true, StatGroup::Elements},
    {"ICE_SHOOTDMGUP", "ice_damage_bp", 56, true, true, StatGroup::Elements},
    {"WATER_SHOOTDMGUP", "water_damage_bp", 57, true, true, StatGroup::Elements},
    {"ELEC_SHOOTDMGUP", "elec_damage_bp", 58, true, true, StatGroup::Elements},
    {"LIGHT_SHOOTDMGUP", "light_damage_bp", 59, true, true, StatGroup::Elements},
    {"DARK_SHOOTDMGUP", "dark_damage_bp", 60, true, true, StatGroup::Elements},
};
// Publish the owner and the game's default hero as a single snapshot. The
// profile picture and the currently controlled party member are unrelated.
struct AccountHero {
    std::uint32_t player{};
    int config{};
    bool operator==(const AccountHero&) const = default;
};
class LiveReader {
    using Runtime = managed::Runtime;
    using Object = managed::Object;
    using Root = managed::Root;
    using Clock = Meter::Clock;
    struct Target {
        HitWindow ring;
        bool initialized{};
        int frame{-1}, tail{-1};
        Clock::time_point seen{};
    };
    managed::Metadata m;
    std::map<std::uint64_t, Target> targets;
    std::size_t cursor{};
    int scene{};
    Clock::time_point next{};
    Meter meter;
    struct PlayerLabel {
        std::string name;
        Clock::time_point nextLookup{};
        bool local{};
    };
    std::map<int, PlayerLabel> names;
    Clock::time_point nextPetCheck{};
    unsigned petEncounter{};
    Root MyPlayer(const Runtime& r) {
        constexpr auto world="Lens.Gameplay.Modules.Azur.AzurWorld";
        Root manager(r,m.Invoke(r,m.Resolve(r,m.Find(r,world),"get_playerMgr",
            "Azur.Gameplay.PlayerModule.PlayerManager",{},true)));
        return Get(r,manager.get(),"get_myPlayerData","Azur.Gameplay.PlayerModule.MyPlayerData");
    }
    // Only look up our own deployed Kibo. A teammate may own an identically
    // named Kibo, so neither a name nor a species ID is a sufficient join.
    PetBuild PetDetails(const Runtime& r,Object* data,int config) {
        PetBuild result;
        auto id=m.Field<std::uint64_t>(r,data,"UUID","System.UInt64");
        if (!id) return result;
        auto player=MyPlayer(r);
        auto store=Get(r,player.get(),"get_petData","Lens.Gameplay.UI.PetStore");
        bool ownOnly=true;
        void* args[]{&id,&ownOnly};
        Root pet(r,m.Invoke(r,m.Member(r,store.get(),"GetPet","Lens.Gameplay.UI.PetData",
            {"System.UInt64","System.Boolean"}),store.get(),args));
        if (!pet.get() || m.Field<std::uint64_t>(r,pet.get(),"guid","System.UInt64")!=id ||
            m.Field<int>(r,pet.get(),"configId","System.Int32")!=config) return result;
        result.identified=true;
        const auto items=[&](const char* field,const char* type) {
            auto list="System.Collections.Generic.List<"+std::string(type)+">";
            return m.List(r,m.Field<Object*>(r,pet.get(),field,list.c_str()),type);
        };
        const auto value=[&](Object* object,const char* method) {
            return m.Value<std::uint32_t>(r,object,method,"System.UInt32");
        };
        const auto field=[&](Object* object,const char* key) {
            return m.Field<std::uint32_t>(r,object,key,"System.UInt32");
        };
        // Each optional component is independent; a missing skill list must
        // not discard the already sampled aptitudes or combat attributes.
        try {
            for (const auto& item:items("comprehension","Protocal.Cs.Comprehension")) if (auto* a=item.get())
                result.aptitudes.push_back({value(a,"get_attrId"),value(a,"get_level"),value(a,"get_initLevel"),
                    m.Value<int>(r,a,"get_value","System.Int32")});
        } catch (const std::exception&) { ++sampleErrors; }
        try {
            for (const auto& item:items("talentIds","System.UInt32"))
                result.talents.push_back(m.Unbox<std::uint32_t>(r,item.get(),"System.UInt32"));
        } catch (const std::exception&) { ++sampleErrors; }
        try {
            for (const auto& item:items("geneInfos","Lens.Gameplay.UI.CNewGeneInfo")) if (auto* g=item.get())
                result.genes.push_back({field(g,"geneId"),field(g,"geneLv"),field(g,"pos")});
        } catch (const std::exception&) { ++sampleErrors; }
        try {
            for (const auto& item:items("skills","Protocal.Cs.PetSkillInfo")) if (auto* s=item.get())
                result.skills.push_back({value(s,"get_skillId"),value(s,"get_skillLv"),value(s,"get_skillSlot")});
        } catch (const std::exception&) { ++sampleErrors; }
        try {
            result.special=m.Field<int>(r,pet.get(),"special","Protocal.Cs.PetSpecialType");
            // Read only the verified individual, never a species' roll table.
            const auto form=static_cast<unsigned>(*result.special);
            if (IsAlternate(form) || IsStarlit(form)) {
                // A missing material must not discard a valid alternate portrait (or vice versa).
                const auto color=[&](const char* key) -> std::uint32_t {
                    try { return field(pet.get(),key); }
                    catch (const std::exception&) { ++sampleErrors; return 0; }
                };
                result.colors=KiboColors::From(form,color("color"),color("colorMatId"));
            }
        } catch (const std::exception&) { ++sampleErrors; }
        try {
            result.rank=field(pet.get(),"rank");
            result.grade=field(pet.get(),"grade");
        } catch (const std::exception&) { ++sampleErrors; }
        return result;
    }
    std::string PlayerName(const Runtime& r, int player, bool& local) {
        constexpr auto world = "Lens.Gameplay.Modules.Azur.AzurWorld";
        Root manager(r, m.Invoke(r, m.Resolve(r, m.Find(r, world), "get_playerMgr",
            "Azur.Gameplay.PlayerModule.PlayerManager", {}, true)));
        if (!manager.get()) return {};
        auto id = static_cast<std::uint32_t>(player);
        local = id == m.Value<std::uint32_t>(r, manager.get(), "get_myPlayerId", "System.UInt32");
        if (!local) try {
            // Combat player IDs can be scene-local. Match the controlled hero,
            // never the first row of a damage ranking or the current team leader.
            constexpr auto entityManager = "Lens.Gameplay.Modules.BigWorld.EntityManager";
            Root handle(r, m.Invoke(r, m.Resolve(r, m.Find(r, entityManager), "get_ControllingHeroEntity",
                "Lens.Gameplay.Modules.BigWorld.EntityHandle", {}, true)));
            if (handle.get()) {
                auto hero = Get(r, handle.get(), "get_entity", "Lens.Gameplay.Modules.BigWorld.Entity");
                if (hero.get() && m.Name(r, hero.get()) == "Lens.Gameplay.Modules.BigWorld.HeroEntity")
                    local = player == m.Value<int>(r, hero.get(),
                        "Lens.Framework.Utility.ICombatNumericalUnit.get_playerId", "System.Int32");
            }
        } catch (const std::exception&) { /* Peer data remains independent. */ }
        if (local) {
            auto mine = Get(r, manager.get(), "get_myPlayerData", "Azur.Gameplay.PlayerModule.MyPlayerData");
            if (!mine.get()) return {};
            Root info(r,m.Field<Object*>(r,mine.get(),"baseInfoData","Azur.Gameplay.PlayerModule.PlayerInfoData"));
            if (!info.get()) return {};
            Root name(r,m.Field<Object*>(r,info.get(),"playerName","System.String"));
            return name.get() ? r.ReadString(name.get(),256).value_or("") : "";
        }
        void* args[]{&id};
        Root peer(r, m.Invoke(r, m.Member(r, manager.get(), "GetOtherPlayerData",
            "Azur.Gameplay.PlayerModule.OtherPlayerData", {"System.UInt32"}), manager.get(), args));
        if (!peer.get()) return {};
        auto name = Get(r, peer.get(), "get_playerName", "System.String");
        return r.ReadString(name.get(), 256).value_or("");
    }
    unsigned passTargets{}, passProps{}, passSlots{}, newHits{}, owned{};

    Root Get(const Runtime& r, Object* obj, const char* method, const char* type) {
        return Root(r, m.Invoke(r, m.Member(r, obj, method, type), obj));
    }
    struct ObservedUnit {
        Participant participant;
        Clock::time_point next{};
        unsigned encounter{};
        Clock::time_point lastSkill{};
        bool described{}, localPetChecked{};
    };
    // Keys are opaque snapshot identities. Re-read a current, valid row
    // before each observation. No managed references leave the Game domain.
    std::map<std::uint64_t, ObservedUnit> observed;
    std::map<int, std::string> effectNames;
    unsigned sampledEffects{}, sampleErrors{};
    // The first observed hit is a combat snapshot, not a permanent base build.
    // Resolve the public enum and the typed getter on the current client.
    auto CombatStats(const Runtime& r, Object* data) {
        std::vector<std::pair<std::string, std::int64_t>> values;
        try {
            auto alive = Get(r, data, "get_aliveProperty", "Lens.Gameplay.Modules.BigWorld.AliveProperty");
            if (!alive.get()) return values;
            const auto stat = [&](const char* key, const char* getter) {
                const auto n = m.Value<float>(r, alive.get(), getter, "System.Single");
                if (std::isfinite(n) && n >= 0 && n <= 1e12f)
                    values.emplace_back(key, std::llround(n));
            };
            stat("hp", "get_hp");
            stat("max_hp", "get_maxHp");
            stat("sp", "get_sp");
            stat("max_sp", "get_maxSp");
            constexpr auto type = "Lens.Gameplay.Modules.BigWorld.EBattlePropertyType";
            values.reserve(4+std::size(combatFields));
            for (const auto& field : combatFields) try {
                auto id = m.StaticField<int>(r, type, field.name, type);
                void* select[]{&id};
                Root attr(r, m.Invoke(r, m.Member(r, alive.get(), "GetBattlePropertyData",
                    "Lens.Gameplay.Modules.BigWorld.BattlePropertyData", {"System.Int32"}), alive.get(), select));
                if (!attr.get() || m.Value<int>(r, attr.get(), "get_id", "System.Int32") != id) continue;
                auto ratio = m.Value<bool>(r, attr.get(), "get_isRatio", "System.Boolean");
                if (ratio != field.ratio) continue;
                void* args[]{&id, &ratio, nullptr};
                auto value = m.Value<float>(r, alive.get(), "GetBattlePropertyCurrentValue", "System.Single",
                    {"System.Int32","System.Boolean","System.Collections.Generic.List<System.Int32>"}, args);
                if (!std::isfinite(value) || std::abs(value) > 1e12f) continue;
                values.emplace_back(field.key, std::llround(value * (field.fractional ? 10000. : 1.)));
            } catch (const std::exception&) { ++sampleErrors; }
        } catch (const std::exception&) { ++sampleErrors; }
        return values;
    }
    void DescribeUnit(const Runtime& r,Object* data,ObservedUnit& unit,Clock::time_point now) {
        const auto& who = unit.participant;
        // An owner can become identifiable after the first combat snapshot.
        const bool localPet=who.kind==SourceKind::Pet && names[who.player].local;
        if (unit.described && (!localPet || unit.localPetChecked)) return;
        try {
            const auto config = m.Value<int>(r,data,"get_configId","System.Int32");
            const auto level = m.Value<int>(r,data,"get_level","System.Int32");
            if (config > 0 && level > 0) {
                PetBuild pet;
                if (localPet) try {
                    unit.localPetChecked=true;
                    pet=PetDetails(r,data,config);
                } catch (const std::exception&) { ++sampleErrors; }
                meter.Describe(now,who,level,config,CombatStats(r,data),std::move(pet));
                unit.described = true;
            }
        } catch (const std::exception&) { ++sampleErrors; }
    }
    void ObserveUnit(const Runtime& r, Object* data, ObservedUnit& unit, Clock::time_point now,
                     bool ownerConfirmed = false) {
        if (unit.lastSkill == now || !meter.Active() || unit.encounter != meter.Number()) return;
        const auto& who = unit.participant;
        const auto player = m.Value<int>(r,data,"get_playerId","System.Int32");
        if (player != who.player && !(player <= 0 && ownerConfirmed)) return;
        unit.lastSkill = now;
        DescribeUnit(r,data,unit,now);
        int skill = -1, frame{};
        try {
            auto current = Get(r, data, "get_skillSyncInfo", "Lens.Gameplay.Modules.BigWorld.SkillSyncInfo");
            if (current.get()) {
                const auto state = m.Value<int>(r,current.get(),"get_skillState",
                    "Lens.Gameplay.Modules.BigWorld.ESkillStateType");
                if (!state) skill = 0;
                else {
                    frame = m.Value<int>(r,current.get(),"get_curFrame","System.Int32");
                    skill = m.Value<int>(r,current.get(),"get_curSkillId","System.Int32");
                }
            }
        } catch (const std::exception&) { ++sampleErrors; }
        // Hit attribution needs this sample's skill. The heavier status list
        // keeps its independent cadence even during multi-target bursts.
        if (now < unit.next) {
            meter.Observe(now,who,nullptr,skill,frame);
            return;
        }
        unit.next = now + std::chrono::milliseconds(150);
        ActiveEffects effects;
        bool valid{};
        try {
            auto prop = Get(r,data,"get_elementProperty","Lens.Gameplay.Modules.BigWorld.ElementProperty");
            if (prop.get()) {
                auto list = Get(r,prop.get(),"get_existElements",
                    "System.Collections.Generic.List<Lens.Gameplay.Modules.BigWorld.BaseElement>");
                for (auto& item : m.List(r,list.get(),"Lens.Gameplay.Modules.BigWorld.BaseElement")) {
                    auto* buff = item.get();
                    if (!buff || m.Name(r,buff) != "Lens.Gameplay.Modules.BigWorld.BuffElement" ||
                        m.Value<bool>(r,buff,"get_free","System.Boolean")) continue;
                    const auto uid = m.Value<std::uint64_t>(r,buff,"get_uniqueId","System.UInt64");
                    const auto id = m.Value<int>(r,buff,"get_elementConfigId","System.Int32");
                    if (!uid || id <= 0) continue;
                    auto& effect = effects[uid];
                    effect.id = id;
                    effect.stacks = (std::max)(1,m.Value<int>(r,buff,"get_numberLayers","System.Int32"));
                    if (!effectNames.contains(id) && effectNames.size()<2048) {
                        auto name = Get(r,buff,"get_elementName","System.String");
                        effectNames[id] = name.get() ? r.ReadString(name.get(),256).value_or("") : "";
                    }
                    if (auto known=effectNames.find(id);known!=effectNames.end()) effect.name=known->second;
                    try {
                        auto src = Get(r,buff,"get_p_attackerData","Lens.Gameplay.Modules.BigWorld.AliveData");
                        if (src.get()==data) effect.from=who;
                        else if (src.get()) {
                            const auto type=m.Name(r,src.get());
                            const auto kind=type=="Lens.Gameplay.Modules.BigWorld.HeroData" ? SourceKind::Hero :
                                type=="Lens.Gameplay.Modules.BigWorld.PetData" || type=="Lens.Gameplay.Modules.BigWorld.KiBoData"
                                ? SourceKind::Pet : SourceKind::Unknown;
                            const auto pid=m.Value<int>(r,src.get(),"get_playerId","System.Int32");
                            auto name=Get(r,src.get(),"get_configName","System.String");
                            if (pid>0 && name.get() && kind!=SourceKind::Unknown) {
                                effect.from={pid,r.ReadString(name.get(),256).value_or(""),kind};
                                // A support Kibo may never score a hit. Read the
                                // source snapshot, not its own effects recursively.
                                if (kind==SourceKind::Pet && pid==who.player && !effect.from.name.empty()) {
                                    auto& caster=observed[reinterpret_cast<std::uintptr_t>(src.get())];
                                    if (caster.encounter!=meter.Number() || caster.participant!=effect.from)
                                        caster={effect.from,{},meter.Number()};
                                    DescribeUnit(r,src.get(),caster,now);
                                }
                            }
                        }
                    } catch (const std::exception&) { /* The caster may have left the scene. */ }
                }
                valid = list.get()!=nullptr;
                sampledEffects += static_cast<unsigned>(effects.size());
            }
        } catch (const std::exception&) { ++sampleErrors; }
        meter.Observe(now,who,valid ? &effects : nullptr,skill,frame);
    }
    void ObserveDeployedPet(const Runtime& r,int player,Clock::time_point now) {
        if (petEncounter==meter.Number() && now<nextPetCheck) return;
        nextPetCheck=now+std::chrono::milliseconds(250);
        petEncounter=meter.Number();
        auto mine=MyPlayer(r);
        auto handle=Get(r,mine.get(),"GetPetEntity","Lens.Gameplay.Modules.BigWorld.EntityHandle");
        if (!handle.get() || !m.Value<bool>(r,handle.get(),"IsValid","System.Boolean")) return;
        auto entity=Get(r,handle.get(),"get_entity","Lens.Gameplay.Modules.BigWorld.Entity");
        const auto type=m.Name(r,entity.get());
        if (type!="Lens.Gameplay.Modules.BigWorld.KiBoEntity" && type!="Lens.Gameplay.Modules.BigWorld.PetEntity") return;
        auto* field=r.FindField(r.Functions().il2cpp_object_get_class(entity.get()),"data");
        if (!field) return;
        const auto shape=r.TypeName(r.Functions().il2cpp_field_get_type(field));
        if (shape!="Lens.Gameplay.Modules.BigWorld.EntityData" &&
            shape!="Lens.Gameplay.Modules.BigWorld.KiBoData" && shape!="Lens.Gameplay.Modules.BigWorld.PetData" &&
            shape!="Lens.Gameplay.Modules.BigWorld.AliveData") return;
        Root data(r,m.Field<Object*>(r,entity.get(),"data",shape.c_str()));
        const auto kind=m.Name(r,data.get());
        if (kind!="Lens.Gameplay.Modules.BigWorld.KiBoData" && kind!="Lens.Gameplay.Modules.BigWorld.PetData") return;
        auto& entry=observed[reinterpret_cast<std::uintptr_t>(data.get())];
        auto name=Get(r,data.get(),"get_configName","System.String");
        const Participant pet{player,r.ReadString(name.get(),256).value_or(""),SourceKind::Pet};
        if (pet.name.empty()) return;
        if (entry.encounter!=meter.Number() || entry.participant!=pet)
            entry={pet,{},meter.Number()};
        ObserveUnit(r,data.get(),entry,now,true);
        // Both handles belong to this player's current deployment. A delayed hit
        // can belong to a different hero, so never use its attacker as a pairing.
        auto current=Get(r,mine.get(),"GetHeroEntity","Lens.Gameplay.Modules.BigWorld.EntityHandle");
        if (!current.get() || !m.Value<bool>(r,current.get(),"IsValid","System.Boolean")) return;
        auto hero=Get(r,current.get(),"get_entity","Lens.Gameplay.Modules.BigWorld.Entity");
        if (!hero.get() || m.Name(r,hero.get())!="Lens.Gameplay.Modules.BigWorld.HeroEntity" ||
            m.Value<int>(r,hero.get(),"Lens.Framework.Utility.ICombatNumericalUnit.get_playerId","System.Int32")!=player) return;
        auto title=Get(r,hero.get(),"Lens.Framework.Utility.ICombatNumericalUnit.get_configName","System.String");
        if (title.get()) meter.Pair({player,r.ReadString(title.get(),256).value_or(""),SourceKind::Hero},pet);
    }
    void Add(const Runtime& r, Object* rec, Clock::time_point now, const std::string& target,
             std::uint64_t targetId) {
        constexpr auto unit = "Lens.Framework.Utility.ICombatNumericalUnit";
        constexpr auto playerId = "Lens.Framework.Utility.ICombatNumericalUnit.get_playerId";
        auto actor = Get(r, rec, "Lens.Framework.Utility.IDamageRecord.get_attacker", unit);
        if (!actor.get()) return;
        const auto type = m.Name(r, actor.get());
        const auto kind = type == "Lens.Gameplay.Modules.BigWorld.HeroEntity" ? SourceKind::Hero :
            type == "Lens.Gameplay.Modules.BigWorld.PetEntity" || type == "Lens.Gameplay.Modules.BigWorld.KiBoEntity"
            ? SourceKind::Pet : SourceKind::Unknown;
        auto player = m.Value<int>(r, actor.get(), playerId, "System.Int32");
        const bool viaOwner = player <= 0;
        if (viaOwner) {
            auto owner = Get(r, actor.get(), "Lens.Framework.Utility.ICombatNumericalUnit.get_owner", unit);
            if (!owner.get()) return;
            player = m.Value<int>(r, owner.get(), playerId, "System.Int32");
            if (player <= 0) return;
        }
        auto name = Get(r, actor.get(), "Lens.Framework.Utility.ICombatNumericalUnit.get_configName", "System.String");
        // The raw skill value can be positive while the applied amount is zero.
        const auto damage = m.Field<float>(r, rec, "RealDamage", "System.Single");
        if (!std::isfinite(damage) || damage < 0 || damage > 1e12f || (!damage && !meter.Active())) return;
        if (damage > 0) ++owned;
        auto& label = names[player];
        if (label.name.empty() && now >= label.nextLookup) {
            // Peer information can arrive after the first hit. Do not query
            // the same unavailable name on every hit in a burst.
            label.nextLookup = now + std::chrono::seconds(1);
            try { label.name = PlayerName(r, player, label.local); }
            catch (const std::exception&) { ++sampleErrors; }
        }
        const auto actorName = name.get() ? r.ReadString(name.get()).value_or("") : "";
        meter.Record(now, player, actorName, m.Field<int>(r, rec, "dmgSkillId", "System.Int32"),
                     damage, target, kind, label.name, targetId, label.local);
        if (!meter.Active() || kind == SourceKind::Unknown) return;
        if (label.local && kind==SourceKind::Hero && damage>0) try {
            ObserveDeployedPet(r,player,now);
        } catch (const std::exception&) { ++sampleErrors; }
        try {
            const auto dataType = kind == SourceKind::Hero ? "Lens.Gameplay.Modules.BigWorld.HeroData" :
                type == "Lens.Gameplay.Modules.BigWorld.KiBoEntity" ? "Lens.Gameplay.Modules.BigWorld.KiBoData" :
                "Lens.Gameplay.Modules.BigWorld.PetData";
            Root data(r,m.Field<Object*>(r,actor.get(),"data",dataType));
            if (!data.get()) return;
            auto& entry = observed[reinterpret_cast<std::uintptr_t>(data.get())];
            if (entry.encounter != meter.Number() || entry.participant.player != player ||
                entry.participant.name != actorName || entry.participant.kind != kind)
                entry = {{player,actorName,kind},{},meter.Number()};
            ObserveUnit(r,data.get(),entry,now,viaOwner);
        } catch (const std::exception&) { ++sampleErrors; }
    }
    void ObserveBattle(const Runtime& r, Clock::time_point now) {
        constexpr auto handle = "Lens.Gameplay.Modules.BigWorld.EntityHandle";
        Root controlled(r,m.Invoke(r,m.Resolve(r,m.Find(r,"Lens.Gameplay.Modules.BigWorld.EntityManager"),
            "get_ControllingEntity",handle,{},true)));
        if (!controlled.get() || m.Name(r,controlled.get()) != handle ||
            !m.Value<bool>(r,controlled.get(),"IsValid","System.Boolean")) return;
        const auto* battle = m.Resolve(r,m.Find(r,"Lens.Gameplay.Modules.BigWorld.BattleManager"),
            "IsInBattle","System.Boolean",{handle},true);
        void* args[]{controlled.get()};
        meter.Battle(m.Unbox<bool>(r,m.Invoke(r,battle,nullptr,args),"System.Boolean"),now);
    }
    void Inspect(const Runtime& r, const CabbirdUnityEntityV1& row, Clock::time_point now) {
        ++passTargets;
        Root data(r, reinterpret_cast<Object*>(static_cast<std::uintptr_t>(row.entity_data)));
        auto prop = Get(r, data.get(), "get_damageRecordProperty", "Lens.Gameplay.Modules.BigWorld.DamageRecordProperty");
        auto& target = targets[row.entity_id];
        target.seen = now;
        if (!prop.get()) { target.ring.Update({}); return; }
        ++passProps;
        const int frame = m.Value<int>(r, prop.get(), "get_latestDamagedFrame", "System.Int32");
        const int tail = m.Value<int>(r, prop.get(), "get_recordsTail", "System.Int32");
        if (target.frame == frame && target.tail == tail && target.initialized) return;
        auto array = Get(r, prop.get(), "get_attackerRecords", "Lens.Gameplay.Modules.BigWorld.DamageRecord[]");
        std::vector<HitKey> keys;
        std::vector<Root> records;
        if (array.get()) {
            const auto length = r.Functions().il2cpp_array_length(array.get());
            if (length>4096) { ++sampleErrors; return; }
            const auto* get = m.Resolve(r, m.Find(r, "System.Array"), "GetValue", "System.Object", {"System.Int32"});
            for (int i = 0; static_cast<std::size_t>(i) < length; ++i) {
                void* args[]{&i};
                Root rec(r, m.Invoke(r, get, array.get(), args));
                if (!rec.get()) continue;
                managed::Require(m.Name(r, rec.get()) == "Lens.Gameplay.Modules.BigWorld.DamageRecord",
                                 "Unexpected damage record type");
                keys.push_back({m.Field<std::uint64_t>(r, rec.get(), "uniqueId", "System.UInt64"),
                                m.Value<int>(r, rec.get(), "get_version", "System.Int32"),
                                m.Value<std::uint32_t>(r, rec.get(), "get_objIndex", "System.UInt32")});
                records.push_back(std::move(rec));
            }
        }
        auto fresh = target.ring.Update(keys);
        passSlots += static_cast<unsigned>(keys.size());
        newHits += static_cast<unsigned>(fresh.size());
        target.initialized = true;
        target.frame = frame;
        target.tail = tail;
        if (!fresh.empty()) {
            const auto label = row.label && row.label_size ? std::string(row.label, row.label_size) : std::string{};
            for (auto i : fresh) Add(r, records[i].get(), now, label, row.entity_id);
        }
        dirty |= !fresh.empty();
    }
public:
    AccountHero Protagonist(const Runtime& r) {
        auto mine=MyPlayer(r);
        if (!mine.get()) return {};
        Root info(r,m.Field<Object*>(r,mine.get(),"baseInfoData","Azur.Gameplay.PlayerModule.PlayerInfoData"));
        if (!info.get()) return {};
        const auto player=m.Field<std::uint32_t>(r,info.get(),"id","System.UInt32");
        if (!player) return {};
        constexpr auto type="Azur.Gameplay.PlayerModule.EPlayerSexType";
        auto sex=m.Field<int>(r,info.get(),"sex",type);
        if (sex!=m.StaticField<int>(r,type,"Male",type) && sex!=m.StaticField<int>(r,type,"Female",type))
            return {};
        void* args[]{&sex};
        const auto* method=m.Resolve(r,m.Find(r,"Azur.Gameplay.PlayerModule.MyPlayerHelper"),
            "GetPlayerDefaultId","System.Int32",{type},true);
        const auto config=m.Unbox<int>(r,m.Invoke(r,method,nullptr,args),"System.Int32");
        return config>0 ? AccountHero{player,config} : AccountHero{};
    }
    std::string Language(const Runtime& r) {
        constexpr auto manager="Lens.Gameplay.Managers.I18NManager.I18NManager";
        Root tag(r,m.Invoke(r,m.Resolve(r,m.Find(r,manager),"get_CurLanguageTag","System.String",{},true)));
        return tag.get() ? r.ReadString(tag.get(),32).value_or("") : "";
    }
    std::string selfLabel;
    struct Stats {
        int world{};
        unsigned entities{}, monsters{}, props{}, readSlots{}, hits{}, attributed{};
    } stats;
    Clock::time_point report{};
    bool dirty{};
    unsigned Effects() const { return sampledEffects; }
    unsigned ReadErrors() const { return sampleErrors; }
    unsigned Names() const {
        return static_cast<unsigned>(std::count_if(names.begin(), names.end(), [](const auto& row){return !row.second.name.empty();}));
    }
    auto Snapshot() const { return meter.History(); }
    auto Preview(std::int64_t start) const { return meter.Preview(start); }
    bool DiscardExpired() { return meter.DiscardExpired(std::chrono::system_clock::now()); }
    bool Forget(std::int64_t start) { return meter.Forget(start); }
    auto Take() { return meter.Take(); }
    void Close(const char* reason) { meter.Finish(reason); }
    void Reset(bool clearHistory = true) {
        passTargets = passProps = passSlots = newHits = owned = 0;
        stats = {};
        report = {};
        targets.clear();
        names.clear();
        observed.clear();
        effectNames.clear();
        sampledEffects = sampleErrors = 0;
        if (clearHistory) {
            meter = {};
            scene = 0;
        }
        cursor = 0;
        next = {};
        dirty = true;
    }
    void Poll(const Runtime& r, const CabbirdUnityEntitiesServiceV1& entities) {
        const auto now = Clock::now();
        if (now < next) return;
        meter.Expire(now);
        if (!meter.Active()) observed.clear();
        constexpr auto type = "Lens.Gameplay.Modules.Azur.AzurWorld";
        Root world(r, m.Invoke(r, m.Resolve(r, m.Find(r, type), "get_Instance", type, {}, true)));
        const auto id = world.get() && m.Value<bool>(r, world.get(), "get_inGame", "System.Boolean")
            ? m.Value<int>(r, world.get(), "get_CurWorldId", "System.Int32") : 0;
        if (id != scene) {
            Reset(false);
            scene = id;
            meter.Scene(id);
        }
        if (!scene) { next = now + std::chrono::milliseconds(500); return; }
        if (entities.set_want_labels) entities.set_want_labels(entities.user, 1);
        const auto count = entities.entity_count(entities.user);
        const auto deadline = now + std::chrono::microseconds(750);
        while (cursor < count) {
            CabbirdUnityEntityV1 row{sizeof(row)};
            if (cabbird::sdk::Succeeded(entities.entity_at(entities.user, static_cast<std::uint32_t>(cursor++), &row))
                && row.struct_size >= sizeof(row) && row.entity_data
                && (row.flags & CABBIRD_UNITY_ENTITY_V1_VALID) && !(row.flags & CABBIRD_UNITY_ENTITY_V1_STALE)) {
                if (row.kind == CABBIRD_UNITY_ENTITY_V1_KIND_MONSTER) try { Inspect(r, row, now); }
                    catch (const std::exception&) { ++sampleErrors; }
                if (const auto it = observed.find(row.entity_data); it != observed.end() && now >= it->second.next) {
                    try {
                        Root data(r,reinterpret_cast<Object*>(static_cast<std::uintptr_t>(row.entity_data)));
                        ObserveUnit(r,data.get(),it->second,now);
                    } catch (const std::exception&) { ++sampleErrors; }
                }
            }
            if (Clock::now() >= deadline) break;
        }
        if (cursor >= count) {
            if (meter.Active()) {
                try { ObserveBattle(r,now); }
                catch (const std::exception&) { ++sampleErrors; } // Keep the inactivity / map-change fallback.
            }
            if (meter.Active()) for (auto& [pid,label] : names) {
                if (!label.name.empty() || now < label.nextLookup) continue;
                label.nextLookup = now + std::chrono::seconds(1);
                try {
                    label.name = PlayerName(r,pid,label.local);
                    if (!label.name.empty()) { meter.ResolveName(pid,label.name,label.local); dirty = true; }
                } catch (const std::exception&) { ++sampleErrors; }
            }
            stats = {scene, count, passTargets, passProps, passSlots, newHits, owned};
            passTargets = passProps = passSlots = 0;
            cursor = 0;
            next = now + std::chrono::milliseconds(80);
            std::erase_if(targets, [&](const auto& item) { return now - item.second.seen > std::chrono::seconds(5); });
        }
    }
};
} // namespace damage_stats
