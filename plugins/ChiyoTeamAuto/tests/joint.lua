-- Run from repository root in a fresh Lua VM.
local root=arg and arg[1] or "plugins/ChiyoTeamAuto"
local source=assert(loadfile(root.."/assets/chiyo_team_auto.lua"))


 function list(items)
  return {GetEnumerator=function() local i=0 return {MoveNext=function(self) i=i+1 self.Current=items[i] return self.Current~=nil end} end}
 end
local function interrupted(first)
  return {GetEnumerator=function()
    return {MoveNext=function(self)
      if self.Current then error("interrupted enumeration") end
      self.Current=first
      return true
    end}
  end}
end
 time={time=0}
 battle=false
 function yes() return true end
 function no() return false end
 enemy={entity={className='MonsterEntity',transform={worldPosition={x=7,y=0,z=0}},data={campType=2,aliveProperty={hp=10}}}}
 em={GetAllEntities=function() return list({enemy}) end}
 bw={EntityManager=em,BattleManager={IsInBattle=function() return battle end,IsInBossBattle=no,IsInKiBoBattle=no},ESkillSlotType={Skill1=1,Skill2=2,UltraSkill=3,Attack=4}}
 CS={UnityEngine={Time=time},Lens={Gameplay={Modules={BigWorld=bw}}}}
 CS.Lens.Gameplay.Modules.Azur={AzurWorld={abyssMgr={isInAbyss=true}}}
 events=''
 sync={curSkillId=0,nextSkillId=0}
 fire={elementConfigId=104001132,numberLayers=1}
 prop={GetSkillBySlot=function(_,i) return {id=i,Ready=yes,CanReleaseState=true,coolDown={Ready=yes,InCD=function() return i==cd end}} end,GetSkill=function() return {skillPlayer={currentSubSkillIndex=1}} end}
 heroes={}
 for i,id in ipairs({104001,108002,112001}) do
 heroes[i]={IsValid=yes,entity={transform={worldPosition={x=0,y=0,z=0}},data={configId=id,campType=1,aliveProperty={hp=10},skillSyncInfo=sync,skillProperty=prop,elementProperty={existElements=list({fire})}}}}
 end
 em.ControllingHeroEntity=heroes[1]
 L_FormationManager={getCurFormationType=yes,getUsingTeamIndex=yes,getAllPosData=function() return {{hero_guid=1},{hero_guid=2},{hero_guid=3}} end,
 switchMyPlayerMainControl=function(_,i,a,b,c) assert(a==false and b==false and c==false) events=events..i em.ControllingHeroEntity=heroes[i+1] end}
 function cast(_,id)
 assert(sync.nextSkillId==0)
 events=events..(id==11200110 and 'Z' or ({'Z','E','R','A','Q'})[id])
 if not drop then sync.curSkillId=id untilTime=time.time+0.12 end
 end
 bw.SkillUtility={CastNextSkill=cast}
 L_PlayerManager={getAllHeroCsEntity=function() return heroes end,firePetSkill=function() cast(nil,5) end}

source()
-- Run after the shared mocked BigWorld fixture and the production module.
local m=CabbirdChiyoTeamAuto
local function up(fn,key)
  for i=1,100 do
    local name,value=debug.getupvalue(fn,i)
    if name==key then return value end
    if not name then break end
  end
  error(key)
end

local X,F,S=101010,199008,199001
local plan,reads,frames,history="",0,0,{}
local function json(actions,extra,roster)
  return '{"schema":2,"name":"trial","team":"team1","roster":'..(roster or '[101010,199008,199001]')..
    ',"actions":['..actions..']'..(extra or '')..'}'
end
local realIO=io
io={open=function(path,mode)
  if mode=="rb" and path:find("generic_rotation_plan.json",1,true) then
    reads=reads+1
    return {read=function(_,n) return plan:sub(1,n) end,close=yes}
  end
end}
local function tick(n,step)
  local phase,msg
  for i=1,n or 1 do
    frames=frames+(step or 1) time.time=frames/60
    phase,msg=m.tick(false)
    assert(not msg:find("^W") and not msg:find("\nW",1,true),msg)
    history[#history+1]=msg
  end
  return phase:sub(1,1),msg,phase
end
local function reload(v)
  battle=false
  plan=v
  m.configure({enabled=false})
  m.configure({enabled=true,verbose=true,triggerRange=12})
  local _,msg=tick()
  return msg
end

local target=enemy.entity.data
target.entityId=70
target.aliveProperty.weaknessPoint=55
bw.ESkillSlotType.PlayerJointStrikeSkill=9
local casts={}
bw.SkillUtility.CastNextSkill=function(_,id,index)
 assert(index==0)
 casts[#casts+1]=id
 sync.curSkillId=id
 sync.curFrame=0
 return true
end
prop.GetSkillBySlot=function(_,slot)
 return {id=em.ControllingHeroEntity.entity.data.configId*100+({[3]=13,[4]=1,[9]=26})[slot],Ready=yes,CanReleaseState=true}
end
prop.GetSkill=function(_,id)
 return {skillPlayer={currentSubSkillIndex=0,GetSkillPlayer=function()
 return list({{Value={GetType=function() return {Name="InjectToTarget"} end,startFrame=1,endFrame=id==10900105 and 90 or 43}}})
 end}}
end
target.IsInBreakCombineState=true
battle=true
m.configure({enabled=true,verbose=true,triggerRange=12})
tick() assert(casts[1]==10400126)
heroes[1].entity.data.configId=109001
local function start(options)
 target.IsInBreakCombineState=false
 casts={} sync.curSkillId=-1
 local action='{"hero":109001,"slot":"Attack","timeout":0.5,"when":{"bossNotBroken":true}}'
 assert(reload(json(action,options,'[109001,108002,112001]')):find("loaded"))
 target.IsInBreakCombineState=true battle=true
end
start(',"options":{"autoBreakFinisher":false}')
tick() assert(casts[1]==10900101)
start()
sync.curSkillId=10900113 tick() assert(#casts==0)
sync.curSkillId=-1 tick() assert(casts[1]==10900126)
tick(40) assert(#casts==1)
sync.curFrame=45 tick() sync.curSkillId=-1 tick()
assert(#casts==2 and casts[2]==10900101,table.concat(history," | "))
start()
target.IsInBreakCombineState=false
sync.curSkillId=10900105 sync.curFrame=91 tick() assert(#casts==0)
sync.curFrame=92 tick() assert(casts[1]==10900101)

-- Test 2: preBreakThreshold triggers L_PlayerManager:firePetBreakSkill() without blocking hero or interrupting Ult.
local petBreaks=0
L_PlayerManager.firePetBreakSkill=function() petBreaks=petBreaks+1 return true end
target.aliveProperty.preBreakThreshold=4733.85
target.aliveProperty.weaknessPoint=5000
start()
target.IsInBreakCombineState=false
tick() assert(petBreaks==0)
target.aliveProperty.weaknessPoint=4700
sync.curSkillId=10900113 tick() assert(petBreaks==0)
sync.curSkillId=-1 tick() assert(petBreaks==1)
target.aliveProperty.weaknessPoint=0 tick() assert(petBreaks==1)
-- 6869: the native flag clears long before the toughness bar refills.
do
  local prop=target.aliveProperty
  prop.preBreakThreshold=5500
  local function sampleWP(value,raw,frames)
    prop.weaknessPoint=value
    target.IsWeaknessPointBreak=raw
    sync.curSkillId=-1
    local _,msg=tick(1,frames or 121)
    return msg
  end
  local attack='{"hero":109001,"slot":"Attack","wait":"cast","when":{"bossBroken":%s}}'
  local pair=attack:format("true"):gsub('"bossBroken"','"bossNotBroken"')..','..attack:format("true")
  reload(json(pair,nil,'[109001,108002,112001]'))
  battle=true casts={}
  sampleWP(20000,false)
  assert(#casts==1)
  sampleWP(0,true)
  local before=petBreaks
  for _,v in ipairs({192,5672,16560,19899}) do
    local msg=sampleWP(v,false)
    assert(msg:find("telemetry broken=true rawBroken=false",1,true),msg)
    if v==192 then
      target.IsInBreakCombineState=true
      local observed=msg
      for frame=1,90 do
        if sync.curSkillId>0 and frame%3==0 then sync.curSkillId=-1 end
        local _,line=tick()
        observed=observed..line
      end
      assert(observed:find("when failed (bossNotBroken)",1,true),observed)
      assert(observed:find("step=2 rep=1",1,true) and observed:find("submit id=10900101",1,true),observed)
      target.IsInBreakCombineState=false
    end
  end
  assert(petBreaks==before and #casts>1)
  assert(sampleWP(20000,false):find("telemetry broken=false",1,true))
  sampleWP(0,true)
  sampleWP(9000,false)
  assert(sampleWP(8700,false):find("telemetry broken=false",1,true))
  sampleWP(0,true)
  assert(sampleWP(7000,false,1201):find("telemetry broken=false",1,true))
  sampleWP(0,true)
  target.entityId=71
  assert(sampleWP(0,false):find("wp=0 peakWp=0",1,true))
  assert(sampleWP(8000,false):find("telemetry broken=false",1,true))
  target.entityId=70 target.IsWeaknessPointBreak=nil
  print(_VERSION,"6869 refill / drop / timeout / target change PASS")
end
L_PlayerManager.firePetBreakSkill=nil
target.aliveProperty.preBreakThreshold=nil

-- Test 3: Multi-charge Skill2 (Morwyn E: inCD=true, currentChargeCount=1, cdReady=true) must NOT skip cooldown.
local curChg=1
prop.GetSkillBySlot=function(_,slot)
 local suf=({[2]=12,[3]=13,[4]=1,[9]=26})[slot]
 return {id=em.ControllingHeroEntity.entity.data.configId*100+suf,Ready=yes,CanReleaseState=true,
  coolDown={Ready=yes,InCD=yes,currentChargeCount=curChg,chargeMaxCount=2}}
end
casts={} sync.curSkillId=-1 target.aliveProperty.weaknessPoint=10000
local eAct='{"hero":109001,"slot":"Skill2","skillId":10900112,"wait":"cast","timeout":2}'
assert(reload(json(eAct,'','[109001,108002,112001]')):find("loaded"))
battle=true tick()
assert(casts[1]==10900112,"multi-charge E with currentChargeCount=1 should cast")
curChg=0 casts={} sync.curSkillId=-1
assert(reload(json(eAct,'','[109001,108002,112001]')):find("loaded"))
battle=true tick()
assert(#casts==0,"multi-charge E with currentChargeCount=0 should skip cooldown")

-- Test 4: Do NOT spam Attack while in EvadeBack (*24); do NOT freeze at 14m once engaged.
curChg=1 casts={} sync.curSkillId=10900124
local atkAct='{"hero":109001,"slot":"Attack","skillId":10900101,"wait":"continuous","timeout":3}'
assert(reload(json(atkAct,'','[109001,108002,112001]')):find("loaded"))
battle=true tick()
assert(#casts==0,"must not submit Attack during EvadeBack (*24)")
sync.curSkillId=-1
enemy.entity.transform.worldPosition.x=14
tick(25)
assert(casts[1]==10900101,"engaged combat must still act at 14m after dodge cooldown")
enemy.entity.transform.worldPosition.x=7

-- Same-character recovery must not depend on a prior switch.
local team='[109001,108002,112001]'
local ready,realCD=false,false
prop.GetSkillBySlot=function(_,slot)
 return {id=slot==4 and 10900101 or slot==1 and 10900110 or 10900112,Ready=function() return ready end,CanReleaseState=ready,
   coolDown={Ready=function() return not realCD end,InCD=function() return realCD end}}
end
local function trial(act)
 casts={} sync.curSkillId=-1 sync.nextSkillId=0
 local msg=reload(json(act,',"loop":false',team))
 assert(msg:find("loaded"),msg)
 battle=true
end
for _,act in ipairs({eAct,(eAct:gsub("Skill2","Skill1"):gsub("10900112","10900110"))}) do
 ready=false realCD=false trial(act)
 tick(15) assert(#casts==0)
 ready=true tick() assert(#casts==1,"same-hero recovery skipped")
 ready=false trial(act)
 local idx=#history
 tick(28)
 assert(table.concat(history," ",idx+1):find("skip skill_not_ready"),"no bounded skip")
 realCD=true trial(act)
 local _,why=tick()
 assert(#casts==0 and why:find("skip cooldown"),why)
end
print(_VERSION,"E1 PASS")
ready=true realCD=false
local function gated(w) return eAct:sub(1,-2)..',"when":{'..w..'}}' end
for _,w in ipairs({'"gradeMin":-1','"gradeMax":7','"gradeMin":1.5','"gradeMin":4,"gradeMax":3'}) do
 assert(reload(json(gated(w),'',team)):find('invalid'),w)
end
for _,grade in ipairs({false,0,3,4,6}) do
 L_HeroStore=grade and {getHero=function(_,guid) assert(guid==1) return {heroGrade=grade} end} or nil
 trial(gated('"gradeMin":4')) tick() assert((#casts==1)==((grade or 0)>=4))
 trial(gated('"gradeMax":3')) tick() assert((#casts==1)==((grade or 0)<=3))
end
print(_VERSION,"grade PASS")
local az=CS.Lens.Gameplay.Modules.Azur.AzurWorld
az.abyssMgr.isInAbyss=false
az.DungeonMgr={CheckIsDungeonScene=no}
trial(eAct) tick(3) assert(#casts==0,"open world")
az.DungeonMgr.CheckIsDungeonScene=yes
trial(eAct) tick() assert(#casts==1,"dungeon mobs")
do
  local function location(options,abyss,dungeon)
    az.abyssMgr.isInAbyss=abyss
    az.DungeonMgr.CheckIsDungeonScene=dungeon and yes or no
    casts={} sync.curSkillId=-1
    reload(json(eAct,',"options":{'..options..'}',team))
    battle=true tick()
    return #casts
  end
  assert(location('"abyssOnly":true',false,true)==0)
  assert(location('"abyssOnly":true',true,false)==1)
  assert(location('"dungeonOnly":true',true,false)==1)
  assert(location('"abyssOnly":false,"dungeonOnly":true',false,false)==0)
  assert(location('"abyssOnly":false',false,false)==1)
  assert(location('"dungeonOnly":true',false,true)==1)
  local party,store=L_PlayerManager.getAllHeroCsEntity,L_HeroStore
  L_PlayerManager.getAllHeroCsEntity=function() return {heroes[1],heroes[2]} end
  L_HeroStore={getHero=function(_,guid) if guid==3 then return {configId=112001} end end}
  trial(eAct)
  local _,line=tick()
  assert(line:find("AutoColdStart_108002,109001 carry=",1,true),line)
  L_PlayerManager.getAllHeroCsEntity,L_HeroStore=party,store
  local positions=L_FormationManager.getAllPosData
  heroes[4]={IsValid=yes,entity={data={configId=199008,aliveProperty={hp=10}}}}
  L_FormationManager.getAllPosData=function() return {1,2,3,4} end
  trial(eAct)
  local _,_,status=tick()
  assert(status:find("0:109001 1:108002 2:112001 3:199008",1,true),status)
  heroes[4]=nil
  L_FormationManager.getAllPosData=positions
  em.ControllingHeroEntity=heroes[1]
end
print(_VERSION,"scene policy / trial roster PASS")
local function engage(bar,boss,options)
  target.aliveProperty.weaknessPoint=bar
  bw.BattleManager.IsInBossBattle=boss and yes or no
  casts={} sync.curSkillId=-1 sync.nextSkillId=0
  local msg=reload(json(atkAct,',"opener":['..eAct..']'..(options or ''),team))
  assert(msg:find("loaded"),msg)
  battle=true
  local phase,why=tick()
  assert(phase=="G",why)
  return casts[1]
end
assert(engage(0,false)==10900101)
assert(engage(0,false,',"options":{"skipOpenerOnNoBreak":false}')==10900112)
assert(engage(0,true)==10900112)
assert(engage(8129,false)==10900112)
battle=false
assert(tick(7)=="G" and #casts==1)
battle=true sync.curSkillId=-1
local _,why=tick()
assert(why:find("wave resume opener") and casts[2]==10900101,why)
battle=false
assert(tick(7)=="G")
battle=true
local phase,msg=tick()
assert(phase=="G" and not msg:find("opener"),msg)
battle=false
assert(tick(150)=="G")
assert(tick(2)=="0")
assert(engage(8129,false)==10900112)
target.aliveProperty.hp=0
assert(tick(7)=="G" and #casts==1)
target.aliveProperty.hp=10
em.ControllingHeroEntity=heroes[2]
assert(tick()=="D" and #casts==1,"respect manual switch across gap")
em.ControllingHeroEntity=heroes[1]
assert(tick()=="D")
battle=false tick(7)
battle=true sync.curSkillId=-1
local resumed,info=tick()
assert(resumed=="G" and info:find("wave resume after manual switch") and casts[2]==10900101,info)
print(_VERSION,"wave trash elite boss manual PASS")
do
  local survivor=heroes[2].entity.data
  local old=survivor.skillProperty
  survivor.skillProperty={GetSkillBySlot=function()
    return {id=10800201,Ready=yes,CanReleaseState=true}
  end,GetSkill=prop.GetSkill}
  casts={} sync.curSkillId=-1
  local nextAct='{"hero":108002,"slot":"Attack","skillId":10800201,"wait":"continuous"}'
  assert(reload(json(atkAct..','..nextAct,'',team)):find("loaded"))
  battle=true
  assert(tick()=="G" and casts[1]==10900101)
  heroes[1].entity.data.aliveProperty.hp=0
  em.ControllingHeroEntity=heroes[2]
  sync.curSkillId=-1
  local phase,line=tick()
  assert(phase=="G" and line:find("hero unavailable switch -> continue",1,true)
    and line:find("skip hero_dead",1,true),line)
  assert(tick()=="G" and casts[2]==10800201 and em.ControllingHeroEntity==heroes[2])
  heroes[1].entity.data.aliveProperty.hp=10
  survivor.skillProperty=old
  em.ControllingHeroEntity=heroes[1]
  print(_VERSION,"death switch skips dead hero PASS")
end
do
  assert(engage(8129,false)==10900112)
  em.ControllingHeroEntity=heroes[2]
  sync.curSkillId=10800201
  assert(tick()=="D")
  local entities,failed=em.GetAllEntities,false
  em.GetAllEntities=function() failed=true error("transient scan failure") end
  frames=frames+10 time.time=frames/60
  local status,warning=m.tick(false)
  assert(status:sub(1,1)=="D" and failed and warning:find("transient scan failure"),warning)
  em.GetAllEntities=entities
  local phase,line=tick()
  assert(phase=="D" and not line:find("wave resume") and #casts==1 and em.ControllingHeroEntity==heroes[2],line)
  em.ControllingHeroEntity=heroes[1]
  print(_VERSION,"manual yield across failed scan PASS")
end
do
  assert(engage(8129,false)==10900112)
  em.ControllingHeroEntity=heroes[2]
  sync.curSkillId=10800201
  assert(tick()=="D")
  for i=1,190 do assert(tick()=="D" and #casts==1 and em.ControllingHeroEntity==heroes[2]) end
  sync.curSkillId=-1
  assert(tick(100)=="D")
  enemy.entity.transform.worldPosition.x=18
  assert(tick(70)=="D")
  enemy.entity.transform.worldPosition.x=7
  assert(tick(150)=="D" and #casts==1)
  local phase,line=tick()
  assert(phase=="G" and line:find("manual yield idle -> resume loop",1,true),line)
  assert(em.ControllingHeroEntity==heroes[1])
  print(_VERSION,"manual active and in-range idle resume PASS")
end
do
  local old=L_HeroStore
  local atk=2479
  L_HeroStore={getAllHero=function() return {{guid=33,configId=109001}} end}
  C_AttributeManager={GetAttValueByHeroGuid=function(_,guid,key) assert(guid==33 and key==1) return atk end}
  local hp=target.aliveProperty
  hp.hp=471958
  assert(engage(8129,true)==10900101)
  assert(engage(8129,true,',"options":{"skipOpenerOnLowHp":false}')==10900112)
  az.abyssMgr.isInAbyss=true
  assert(engage(8129,true)==10900112)
  az.abyssMgr.isInAbyss=false
  hp.maxHp=1200000
  assert(engage(8129,true)==10900112)
  hp.hp,hp.maxHp,hp.totalMaxHp,hp.hpCount=157900,157900,434226,3
  assert(engage(8129,true)==10900112)
  hp.hpCount=nil
  assert(engage(8129,true)==10900112,"aggregate exceeds one bar even below threshold")
  hp.hp,hp.maxHp,hp.totalMaxHp,hp.hpCount=103204,103204,nil,3
  assert(engage(8129,true)==10900112)
  hp.hp,hp.maxHp,hp.totalMaxHp,hp.hpCount=471958,471958,471958,1
  assert(engage(8129,true)==10900101)
  hp.totalMaxHp,hp.hpCount=nil,nil
  print(_VERSION,"multi-bar / single bar PASS")
  hp.maxHp=nil atk=1500
  assert(engage(8129,true)==10900112)
  -- HP becomes unavailable between the alive scan and the opener decision.
  atk=2479 hp.hp=nil
  local reads=0
  setmetatable(hp,{__index=function(_,k)
    if k=="hp" then reads=reads+1 if reads==1 then return 421878 end end
  end})
  assert(engage(8129,true)==10900112 and reads>=2)
  setmetatable(hp,nil)
  hp.hp=10
  L_HeroStore=old C_AttributeManager=nil
  bw.BattleManager.IsInBossBattle=no
  print(_VERSION,"adaptive light/abyss/high/unknown/low ATK PASS")
end
do
  local data=heroes[1].entity.data
  local original=prop.GetSkillBySlot
  data.configId=199008
  prop.GetSkillBySlot=function(_,slot)
    return {id=slot==3 and 19900813 or 19900812,Ready=yes,CanReleaseState=true,
      coolDown={Ready=yes,InCD=no,currentChargeCount=0}}
  end
  local fr='{"hero":199008,"skillId":19900813,"slot":"UltraSkill","wait":"end","when":{"spMin":100}}'
  local fe='{"hero":199008,"skillId":19900812,"slot":"Skill2","wait":"cast","repeat":2}'
  for _,sp in ipairs({28,100}) do
    casts={} sync.curSkillId=-1 data.aliveProperty.sp=sp
    local msg=reload(json(fr..','..fe,',"loop":false','[199008,108002,112001]'))
    assert(msg:find("loaded"),msg)
    battle=true
    local start=#history
    for i=1,18 do
      tick()
      if i%3==0 then sync.curSkillId=-1 end
    end
    local out=table.concat(history," ",start+1)
    assert(not out:find("timeout") and #casts==(sp==100 and 3 or 1),out)
    if sp==28 then assert(out:find("FE skip second cast"),out) end
  end
  data.configId=109001 data.aliveProperty.sp=nil prop.GetSkillBySlot=original
  print(_VERSION,"Maple FR double / low SP single PASS")
end
do
  local scans,formations=0,0
  local entities,party=em.GetAllEntities,L_PlayerManager.getAllHeroCsEntity
  em.GetAllEntities=function(...) scans=scans+1 return entities(...) end
  L_PlayerManager.getAllHeroCsEntity=function(...) formations=formations+1 return party(...) end
  m.configure({enabled=false})
  tick(10)
  assert(scans==0 and formations==0,"disabled")
  az.DungeonMgr.CheckIsDungeonScene=no
  trial(atkAct)
  tick(10)
  assert(scans==0 and formations==0,"town")
  az.DungeonMgr.CheckIsDungeonScene=yes
  battle=false tick(10)
  assert(scans==0 and formations==0,"idle dungeon")
  battle=true
  local valid=true
  enemy.IsValid=function() return valid end
  tick(10,0.5)
  assert(scans==1 and formations==1,"combat counts "..scans.." "..formations)
  target.aliveProperty.hp=0 tick()
  assert(scans==2,"dead target must rescan")
  target.aliveProperty.hp=10 tick(8)
  assert(scans==2,"empty scan should survive eight frames")
  tick(1,2)
  assert(scans==3,"reacquire")
  valid=false tick()
  assert(scans==4,"invalid target")
  valid=true tick()
  assert(scans==5,"reacquire valid target")
  heroes[1].entity.data.lockTarget=enemy
  tick()
  assert(scans==6,"changed lock")
  tick(10)
  assert(scans==7 and formations==1,"scan expiry")
  tick(17)
  assert(formations==2,"formation expiry")
  heroes[1].entity.data.lockTarget=nil
  em.GetAllEntities,L_PlayerManager.getAllHeroCsEntity=entities,party
  enemy.IsValid=nil
  print(_VERSION,"disabled/town/idle=0 combat=1/10 death/invalid/lock PASS")
end
do
  local data=heroes[1].entity.data
  local original,castOriginal=prop.GetSkillBySlot,bw.SkillUtility.CastNextSkill
  data.configId=103002
  local slotId
  prop.GetSkillBySlot=function(_,slot)
    return {id=slot==4 and slotId or 10300213,Ready=yes,CanReleaseState=true}
  end
  local attack='{"hero":103002,"slot":"Attack","skillId":10300201,"wait":"cast"}'
  for _,id in ipairs({10300202,10300203,10300204}) do
    slotId=id casts={} sync.curSkillId=-1 sync.nextSkillId=0
    bw.SkillUtility.CastNextSkill=function(_,submitted)
      casts[#casts+1]=submitted
      if submitted==10300201 then sync.curSkillId=submitted end
      return true
    end
    reload(json(attack,',"loop":false','[103002,108002,112001]'))
    battle=true tick()
    assert(casts[1]==id)
    if id==10300204 then
      local calls=0
      L_PlayerManager.firePetBreakSkill=function() calls=calls+1 return true end
      target.aliveProperty.preBreakThreshold=4702.5
      target.aliveProperty.weaknessPoint=4514
      tick(5)
      assert(calls==0,"finisher raced an unconfirmed shot")
      L_PlayerManager.firePetBreakSkill=nil
      target.aliveProperty.preBreakThreshold=nil
    end
    if id==10300202 then slotId=10300201 end
    if id==10300203 then
      sync.curSkillId=10300214 tick(10)
      assert(#casts==1,"no retry during dodge")
      sync.curSkillId=-1
    end
    assert(tick(20)=="D" and #casts==2 and casts[2]==10300201,"idle recovery")
  end
  prop.GetSkillBySlot,bw.SkillUtility.CastNextSkill=original,castOriginal
  print(_VERSION,"Ruby accepted without start / changed slot / dodge PASS")
end
heroes[1].entity.data.configId=104001
do
  local old,slot= bw.SkillUtility.CastNextSkill,prop.GetSkillBySlot
  local data=heroes[1].entity.data
  heroes[2].entity.data.configId=101014
  local team='[104001,101014,112001]'
  local calls,id=0,10400101
  prop.GetSkillBySlot=function() return {id=id,Ready=yes,CanReleaseState=true} end
  bw.SkillUtility.CastNextSkill=function() calls=calls+1 return true end
  local function start(action)
    calls=0 sync.curSkillId=-1 sync.nextSkillId=0
    reload(json(action,',"loop":false,"options":{"autoBreakFinisher":false}',team))
    battle=true tick()
  end
  do
    local ready=up(up(m.tick,"run"),"isQueueReady")
    assert(not ready(0,10400112) and ready(10400112,10400112))
    start('{"hero":104001,"slot":"Attack","skillId":10400101,"wait":"cast"}')
    assert(calls==1)
    sync.curSkillId=10400114 tick(1,8)
    sync.curSkillId=10400124 tick(1,8)
    sync.curSkillId=0 sync.nextSkillId=10400112 tick(1,8)
    assert(calls==1,"retry during dodge or occupied queue")
    sync.nextSkillId=0 tick(1,8)
    assert(calls==2,"retry after queue clears")
  end
  fire.numberLayers=3
  id=10400110
  local heavy='{"hero":104001,"slot":"Skill1","skillId":10400110,"wait":"cast","holdMs":400}'
  local elements=data.elementProperty.existElements
  local stacks=up(up(m.tick,"run"),"chiyo0").fireStacks
  data.elementProperty.existElements=interrupted({elementConfigId=0})
  assert(stacks(data)==nil,"partial scan fabricated zero fire")
  reload(json(heavy,',"loop":false',team))
  battle=true calls=0 sync.curSkillId=-1
  local _,warning=m.tick(false)
  assert(calls==1 and warning:find("interrupted enumeration"),warning)
  data.elementProperty.existElements=elements
  sync.curSkillId=id
  local _,result=tick()
  assert(not result:find("ghost fire gained"),result)
  print(_VERSION,"interrupted fire scan / no false delta PASS")
  start(heavy)
  sync.curSkillId=id tick(11)
  sync.curSkillId=10400124 tick(6)
  assert(calls==1)
  sync.curSkillId=-1 tick()
  assert(calls==2,"compensation")
  sync.curSkillId=id tick(5)
  sync.curSkillId=10400124
  assert(tick(3)=="D" and calls==2)
  local ult='{"hero":104001,"slot":"UltraSkill","skillId":10400113,"wait":"end","when":{"bossNotBroken":true,"spMin":100'
  id=10400113 data.aliveProperty.sp=100
  target.aliveProperty.preBreakThreshold=5500
  target.aliveProperty.weaknessPoint=0
  target.IsWeaknessPointBreak=false
  start(ult..'}}')
  assert(calls==1,"support ult on trash without a break bar")
  target.IsWeaknessPointBreak=true
  start(ult..'}}')
  assert(calls==0,"skip broken support ult")
  target.IsWeaknessPointBreak=nil
  target.aliveProperty.weaknessPoint=5000
  start(ult..'}}')
  assert(calls==1,"unbroken support ult")
  do
    local getSkill,entities=prop.GetSkill,em.GetAllEntities
    local slots=bw.ESkillSlotType
    slots.EvadeBack,slots.EvadeAttack=6,7
    local sent,charges,frame,base,shortWindow
    local function event(kind,start,stop,bridge,nextId)
      return {Value={GetType=function() return {Name=kind} end,startFrame=start,endFrame=stop,
        m_type=bridge,m_skillId=nextId,m_skillIndex=0}}
    end
    prop.GetSkill=function(_,cur)
      local steps={event("EventBridgeBehavior",5,6,"InterruptSkill"),
        event("InjectToOwnElementBehavior",2,10),event("BoardCastBehavior",3,12)}
      if shortWindow then
        steps={event("EventBridgeBehavior",0,6,"InterruptSkill"),
          event("EventBridgeBehavior",15,60,"ContinuousAttack",cur+1)}
      elseif cur==10400101 or cur==10400102 or cur==10400104 then
        steps[#steps+1]=event("EventBridgeBehavior",cur==10400104 and 49 or 30,60,"ContinuousAttack",cur+1)
      end
      steps[#steps+1]=event("InjectToTargetBehaviorV2",1,({[10400104]=50,[10400105]=102,[10400112]=24})[cur] or 9)
      return {skillPlayer={currentSubSkillIndex=0,GetSkillPlayer=function() return list(steps) end,
        subSkillPlayer={GetCurrentFrame=function() return frame end}}}
    end
    prop.GetSkillBySlot=function(_,slotId)
      return {id=({[2]=10400112,[6]=10400124,[7]=10400115})[slotId] or base,
        CanReleaseState=true,Ready=yes,coolDown={currentChargeCount=charges,Ready=yes,InCD=no}}
    end
    bw.SkillUtility.CastNextSkill=function(_,skill,index)
      assert(index==0)
      sent[#sent+1]=skill
      return true
    end
    local e='{"hero":104001,"slot":"Skill2","skillId":10400112,"wait":"lastHit"},'
    local attack='{"hero":104001,"slot":"Attack","skillId":10400101,"wait":"continuous","repeat":3}'
    do
      local x4='{"hero":101010,"slot":"Attack","skillId":10101004,"requireExactSkillId":true,"wait":"cast"}'
      local saved=prop.GetSkill
      prop.GetSkill=function()
        return {skillPlayer={currentSubSkillIndex=0,GetSkillPlayer=function()
          return list({event("EventBridgeBehavior",1,60,"ContinuousAttack",10101001)})
        end,subSkillPlayer={GetCurrentFrame=function() return 35 end}}}
      end
      data.configId,base,sent=101010,10101004,{}
      local function exact(cur)
        reload(json(x4,',"loop":false,"options":{"autoBreakFinisher":false}','[101010,101014,112001]'))
        battle=true sync.curSkillId=cur
        return tick()
      end
      local phase,msg=exact(10101003)
      assert(phase=="D" and #sent==0 and msg:find("attack chain broken"),msg)
      exact(0)
      assert(sent[1]==10101004)
      sync.curSkillId=10101001
      assert(tick(5)=="G","X1 confirmed X4")
      sync.curSkillId=10101004
      assert(tick(5)=="D","missing X4 confirmation")
      data.configId,prop.GetSkill=104001,saved
    end
    local function begin(actions,n)
      base,frame,sent,charges,fire.numberLayers=10400101,0,{},n,2
      start(actions)
      assert(#sent==1,"starter")
      sync.curSkillId=sent[1]
      tick()
    end
    local function at(f) frame=f tick() end
    local function dodge(nextId)
      local n=#sent
      assert(sent[n]==10400124,"expected EvadeBack")
      sync.curSkillId=10400124 tick(3)
      assert(#sent==n)
      tick()
      assert(sent[n+1]==10400115,"expected EvadeAttack")
      sync.curSkillId=10400115 tick()
      sync.curSkillId=nextId frame=0 tick(2)
      assert(#sent==n+1,"duplicate attack")
    end
    local era=e..'{"hero":104001,"slot":"UltraSkill","skillId":10400113,"wait":"end","when":{"spMin":100}},'..attack
    data.aliveProperty.sp=40
    begin(era,1)
    fire.numberLayers=5 at(25)
    dodge(10400104)
    local adopted=up(m.reset,"state")
    assert(adopted.index==3 and adopted.rep==1 and adopted.pending.confirmedId==10400104)
    at(50) assert(#sent==3,"duplicate Attack after skipping R")
    at(51) tick() assert(sent[4]==10400105,"missing second rep")
    data.aliveProperty.sp=100
    begin(era,1)
    fire.numberLayers=5 at(25) at(26)
    assert(#sent==1 and up(m.reset,"state").index==2,"dodge bypassed ready R")
    shortWindow=true
    begin(attack,2)
    at(2) at(9) assert(#sent==1,"A1 cancelled before final hit completed")
    at(10) dodge(10400102)
    at(2) at(9) assert(#sent==3,"A2 cancelled before final hit completed")
    at(11) assert(#sent==3,"too late to gain time before the bridge")
    shortWindow=false
    begin(e..attack,1)
    at(25) assert(#sent==1)
    fire.numberLayers=5 at(26)
    dodge(10400104)
    at(49) at(50) assert(#sent==3)
    at(51) tick() assert(sent[4]==10400105)
    sync.curSkillId=10400105 at(0) at(30) at(101) tick()
    assert(#sent==4)
    base=10400103 at(104) tick() assert(sent[5]==10400103)
    begin(attack,2)
    at(11) assert(#sent==1)
    at(12) dodge(10400102)
    at(11) assert(#sent==3)
    at(12) dodge(10400103)
    at(30) assert(#sent==5)
    for _,other in ipairs({'{"hero":104001,"slot":"Q","wait":"cast"}',
        '{"hero":101014,"slot":"Skill2","skillId":10101412,"wait":"lastHit"}'}) do
      begin(e..other,1)
      fire.numberLayers=5 at(25) at(26) assert(#sent==1)
    end
    begin(e..attack,1)
    fire.numberLayers=5 at(24) assert(#sent==1)
    at(25) assert(sent[2]==10400124)
    frame=26 tick(18) assert(#sent==3 and sent[3]==10400101,"no repeated dodge when start missing")
    local add={IsValid=yes,entity={className="MonsterEntity",transform={worldPosition={x=3,y=0,z=0}},
      data={entityId=71,campType=2,aliveProperty={hp=10}}}}
    enemy.IsValid=yes
    data.lockTarget=enemy
    em.GetAllEntities=function() return list({enemy,add}) end
    begin(e..attack,1)
    enemy.entity.transform.worldPosition.x=25
    fire.numberLayers=5 frame=25
    assert(m.tick(false):find("25.00m",1,true) and #sent==1,"cached boss range / dodge")
    data.lockTarget=nil
    assert(m.tick(false):find("25.00m",1,true) and #sent==1,"pinned boss range")
    sync.curSkillId=-1 tick(3)
    assert(#sent==1,"nearby add enabled out-of-range Attack")
    data.lockTarget=enemy
    sent={} start(attack)
    assert(#sent==0,"nearby add enabled engagement")
    data.lockTarget=nil enemy.IsValid=nil
    em.GetAllEntities=entities
    print(_VERSION,"pinned boss / nearby add PASS")
    for _,mode in ipairs({"no_charge","unknown","far","coop"}) do
      if mode=="coop" then
        em.GetAllEntities=function() return list({enemy,{entity={className="HeroEntity",data={entityId=99}}}}) end
      end
      enemy.entity.transform.worldPosition.x=mode=="far" and 9 or 7
      local n=mode=="no_charge" and 0 or 1
      if mode=="unknown" then n=nil end
      begin(e..attack,n)
      fire.numberLayers=5 at(25) at(26) assert(#sent==1,mode)
      sync.curSkillId=-1 tick() assert(sent[2]==10400101,mode)
      begin(attack,n)
      at(12) assert(#sent==1,mode)
      at(30) tick() assert(sent[2]==10400102,mode)
    end
    em.GetAllEntities,prop.GetSkill=entities,getSkill
    slots.EvadeBack,slots.EvadeAttack=nil,nil
    az.DungeonMgr.CheckIsDungeonScene=no
    battle=false tick()
    az.DungeonMgr.CheckIsDungeonScene=yes
    sync.curSkillId=-1
    print(_VERSION,"Chiyo native E / A1 / A2 dodge, follow-up hits and fallbacks PASS")
  end
  data.aliveProperty.sp=nil target.aliveProperty.preBreakThreshold=nil
  heroes[2].entity.data.configId=108002
  fire.numberLayers=1
  bw.SkillUtility.CastNextSkill,prop.GetSkillBySlot=old,slot
  print(_VERSION,"Heavy compensation and support break gate PASS")
end
local packaged={}
-- Exercise the actual frame bridge and switch retry path, including cached ticks.
do
  local savedEntities,oldSwitch,oldCast=em.GetAllEntities,L_FormationManager.switchMyPlayerMainControl,bw.SkillUtility.CastNextSkill
  local oldSkill,oldSlot=prop.GetSkill,prop.GetSkillBySlot
  local oldConfig,oldAzur,oldXL=bw.SkillConfigManager,CS.Azur,xlua
  for i,h in ipairs(heroes) do
    h.entity.className="HeroEntity"
    h.entity.data.entityId=i
    h.entity.data.playerId=11
  end
  local foreign={entity={className="HeroEntity",data={playerId=22,entityId=99}}}
  local visitors={enemy,heroes[1],heroes[2],heroes[3],{entity={className="PetEntity",data={playerId=22}}}}
  local scans,updates,attempts,forced=0,0,0,0
  enemy.IsValid=yes
  em.GetAllEntities=function() scans=scans+1 return list(visitors) end
  local function bridge(from,id)
    return {runtimeType="ConfigEventBridgeBehaviorData",bridge="Charging",startFrame=from,frameCount=4,skillId=id,skillIndex=0}
  end
  local track={behaviorlineControl=list({{behaviorList=list({bridge(0,11200110),bridge(4,11200141)})}})}
  local cfg={frameCountDict=list({}),skillTrackDatas=list({track})}
  bw.SkillConfigManager={GetById=function() return {skillPlayers=list({cfg,cfg})} end}
  CS.Azur={Core={MMap={ConfigUObjectTable={GetConfigObject=function(x) return x end}}}}
  xlua={get_generic_method=function() return function() return function(x) return x end end end}
  local player={currentSubSkillIndex=1,subSkillPlayer={GetCurrentFrame=function() return updates end},
    Update=function(_,dt) assert(dt==1/60) updates=updates+1 end}
  prop.GetSkill=function() return {skillPlayer=player} end
  prop.GetSkillBySlot=function(_,slot) return {id=slot==1 and 11200110 or 11200113,Ready=yes,CanReleaseState=true} end
  bw.SkillUtility.CastNextSkill=function(_,id,index)
    assert(id==11200110 and index==1) sync.curSkillId=id return true
  end
  L_FormationManager.switchMyPlayerMainControl=function(_,slot,force,x,y)
    attempts=attempts+1
    if force then forced=forced+1 end
    assert(not x and not y)
  end
  local charge='{"hero":112001,"slot":"Skill1","skillId":11200110,"skillIndex":1,"confirmSkillId":11200141,"commitFrame":4,"quickCharge":true,"timeout":6}'
  heroes[1].entity.data.configId=109001
  local swap='{"hero":109001,"slot":"Skill2","skillId":10900112,"timeout":6}'
  local function startTrial(extra,expectError)
    em.ControllingHeroEntity=heroes[3]
    sync.curSkillId=-1 sync.nextSkillId=0
    attempts,forced,updates,scans=0,0,0,0
    local msg=reload(json(charge..','..swap,extra or '', '[109001,108002,112001]'))
    assert(msg:find("loaded"),msg)
    battle=true
    if expectError then return select(2,m.tick(false)) end
    return select(2,tick())
  end
  local function solo()
    startTrial()
    tick()
    assert(updates==8,"solo charge "..updates)
    local baseline=scans
    tick(5)
    assert(scans==baseline and updates==8,"pending charge rescanned or assisted twice")
    print(_VERSION,"pending solo charge scan budget PASS")
    sync.curSkillId=11200141 tick()
    sync.curSkillId=-1
    local live,calls=up(m.tick,"liveHeroes"),0
    debug.sethook(function(event)
      if debug.getinfo(2,"f").func==live then calls=calls+1 end
    end,"c")
    tick(11)
    debug.sethook()
    assert(attempts==1 and calls>=1 and calls<=2,"switch cooldown lookups "..calls)
    print(_VERSION,"switch cooldown lookup budget PASS")
    tick(89)
    assert(attempts>=4 and forced==1,"solo force "..attempts)
  end
  solo()
  local normal=em.GetAllEntities
  startTrial()
  em.GetAllEntities=function() return interrupted(enemy) end
  local status,warning=m.tick(false)
  assert(status:sub(2,2)=="|" and updates==0 and warning:find("interrupted enumeration"),warning)
  em.GetAllEntities=normal
  tick() assert(updates==8,"clean ownership check did not recover")
  em.GetAllEntities=function() return interrupted(enemy) end
  assert(startTrial(nil,true):find("interrupted enumeration"))
  assert(sync.curSkillId==-1,"used partial monster scan")
  scans=0
  em.GetAllEntities=function() scans=scans+1 return list({}) end
  tick(9)
  assert(scans==1 and sync.curSkillId==-1,"partial target or repeated empty scan")
  tick(1,2)
  assert(scans==2,"empty co-op scan did not expire")
  em.GetAllEntities=normal
  startTrial()
  visitors[6]=foreign
  assert(select(2,tick()):find("coop safety lock active") and updates==0,"warm-cache join")
  local direct='{"hero":112001,"slot":"Skill1","skillId":11200110,"directSkill":true}'
  local dispatches=0
  local chargeCast=bw.SkillUtility.CastNextSkill
  bw.SkillUtility.CastNextSkill=function() dispatches=dispatches+1 return true end
  local function tryDirect()
    dispatches=0
    assert(reload(json(direct,',"loop":false','[109001,108002,112001]')):find("loaded"))
    battle=true sync.curSkillId=-1 tick()
    return dispatches
  end
  local chargeSlot=prop.GetSkillBySlot
  prop.GetSkillBySlot=function(_,slot)
    return {id=slot==9 and 11200126 or 11200110,Ready=no,CanReleaseState=slot==9}
  end
  target.IsInBreakCombineState=true
  L_PlayerManager.firePetBreakSkill=bw.SkillUtility.CastNextSkill
  assert(tryDirect()==0,"co-op pet finisher or direct cast")
  L_PlayerManager.firePetBreakSkill=nil
  assert(tryDirect()==0,"co-op fallback finisher")
  target.IsInBreakCombineState=false
  assert(tryDirect()==0,"co-op direct cast")
  visitors[6]=nil
  az.DungeonMgr.CheckIsDungeonScene=no tick()
  az.DungeonMgr.CheckIsDungeonScene=yes
  assert(tryDirect()==1,"solo direct cast control")
  visitors[6]=foreign
  prop.GetSkillBySlot,bw.SkillUtility.CastNextSkill=chargeSlot,chargeCast
  print(_VERSION,"warm join / interrupted ownership / restricted dispatch PASS")
  assert(reload(json(charge,',"options":{"coopLock":1}',team)):find("invalid"))
  startTrial(',"options":{"coopLock":false}')
  tick() assert(updates==8,"explicit opt-out")
  local msg=startTrial()
  assert(msg:find("coop safety lock active"),msg)
  visitors[6]=nil
  tick(4)
  assert(scans==1 and updates==0)
  sync.curSkillId=-1 tick(100)
  assert(attempts>=4 and forced==0 and updates==0,"co-op tap stalled or forced")
  az.DungeonMgr.CheckIsDungeonScene=no tick()
  az.DungeonMgr.CheckIsDungeonScene=yes
  solo()
  foreign.entity.data.playerId=nil visitors[6]=foreign
  assert(startTrial():find("coop safety lock active"),"missing playerId membership fallback")
  local offset=#history
  tick(15) assert(updates==0)
  assert(not table.concat(history," ",offset+1):find("coop safety lock active"),"duplicate lock log")
  visitors[6]=nil
  sync.curSkillId=-1
  local status=m.tick(true)
  assert(status:sub(2,2)=="|" and not status:find("Co%-op"))
  tick(2) assert(updates==0,"fresh must preserve co-op lock")
  az.DungeonMgr.CheckIsDungeonScene=no tick()
  az.DungeonMgr.CheckIsDungeonScene=yes
  solo()
  -- A real userdata with no readable owner, while a local roster entry lacks its ID.
  heroes[2].entity.data.entityId=nil
  visitors[6]={entity={className="HeroEntity",data=realIO.stdout}}
  assert(startTrial():find("coop safety lock active"),"incomplete roster must fail closed")
  tick(2) assert(updates==0)
  heroes[2].entity.data.entityId=2 visitors[6]=nil
  az.DungeonMgr.CheckIsDungeonScene=no tick()
  az.DungeonMgr.CheckIsDungeonScene=yes
  em.GetAllEntities,L_FormationManager.switchMyPlayerMainControl,bw.SkillUtility.CastNextSkill=savedEntities,oldSwitch,oldCast
  prop.GetSkill,prop.GetSkillBySlot=oldSkill,oldSlot
  bw.SkillConfigManager,CS.Azur,xlua=oldConfig,oldAzur,oldXL
  em.ControllingHeroEntity=heroes[1]
  heroes[1].entity.data.configId=104001
  print(_VERSION,"solo/co-op cached tap, force, exit, membership PASS")
end
io={open=function(path,mode)
  local file=path:match("plugins/ChiyoTeamAuto/(.+)$")
  if not file then return nil end
  if file:match("^plans/") then return nil end
  local f=realIO.open(root.."/"..file,mode)
  if f and file:match("^assets/plans/") then packaged[file]=true end
  return f
end}
local loaded=reload("")
assert(loaded:find("library=9 invalid=0"),loaded)
local count=0
for _ in pairs(packaged) do count=count+1 end
assert(count==10,"expected packaged manifest and nine plans")
print(_VERSION,"GenericPlan: library=9 invalid=0 joint PASS")

battle=true sync.curSkillId=-1 target.aliveProperty.weaknessPoint=0
local _,route=tick()
assert(route:find("generic engage team=team_chiyo_maid_lulu"),route)
print(_VERSION,"Chiyo generic PASS")
do
  local lan=heroes[2].entity.data
  lan.configId=101014
  for i,h in ipairs(heroes) do h.entity.data.aliveProperty.sp=70+i end
  target.aliveProperty.weaknessPoint=11000
  target.aliveProperty.preBreakThreshold=5500
  reload("")
  battle=true
  local _,msg=tick()
  assert(msg:find("generic engage team=team2_chiyo_lan",1,true),msg)
  local burst=up(m.tick,"genericRunner").plan.adaptiveBreak.burst
  local r=burst[5]
  assert(burst[4].code=="104001_A6" and burst[6].code=="104001_H")
  assert(r.code=="104001_R" and r.hero==104001 and r.skillId==10400113
    and r.slot=="UltraSkill" and r.wait=="end" and r.timeout==6.5 and r.when.spMin==100)
  print(_VERSION,"Lan conditional R after A6 PASS")
  assert(msg:find("telemetry broken=false rawBroken=nil wp=11000 peakWp=11000 preBreak=5500 margin=5500",1,true),msg)
  assert(msg:find("teamSp=104001:71,112001:73,101014:72",1,true),msg)
  local _,quiet=tick()
  assert(not quiet:find("telemetry"))
  target.aliveProperty.weaknessPoint=0
  local _,down=tick()
  assert(down:find("telemetry broken=true",1,true),down)
  battle=false
  lan.configId=108002
  for _,h in ipairs(heroes) do h.entity.data.aliveProperty.sp=nil end
  target.aliveProperty.preBreakThreshold=nil
  io=realIO
  em.ControllingHeroEntity=heroes[1]
  print(_VERSION,"Lan telemetry PASS")
end

-- Simulate an old installation using only the legacy plans/ path.
io={open=function(path,mode)
  local file=path:match("plugins/ChiyoTeamAuto/plans/(.+)$")
  if file then return realIO.open(root.."/assets/plans/"..file,mode) end
end}
local legacy=reload("")
io=realIO
assert(legacy:find("library=9 invalid=0"),legacy)
print(_VERSION,"legacy layout PASS")

-- Probe the actual host directory without relying on any discovery root.
do
  local outside,manifest=0,false
  io={open=function(path,mode)
    if path:sub(1,#root+1)~=root.."/" then outside=outside+1 return nil end
    if path==root.."/assets/plans/manifest.json" then manifest=true end
    return realIO.open(path,mode)
  end}
  local dir=root:gsub("/","\\").."\\\\"
  m.configure({enabled=true,verbose=true,bossOnly=true,triggerRange=12,pluginDir=dir})
  battle=true
  bw.BattleManager.IsInBossBattle=no
  sync.curSkillId=-1
  local phase,logs=tick()
  assert(manifest and outside==0,logs)
  assert(logs:find("IGenericPlan: library=9 invalid=0",1,true),logs)
  assert(logs:find("Irotation_plan.json: using built-in defaults",1,true),logs)
  assert(not logs:find("missing") and not logs:find("fallback"),logs)
  assert(phase=="0" and logs:find("boss_only"),logs)
  bw.BattleManager.IsInBossBattle=yes
  assert(tick()=="G")
  print(_VERSION,"pluginDir / clean logs / bossOnly PASS")

  -- A sorted unknown roster has 108002 first but 109001 is the actual carry.
  heroes[1].entity.data.configId=109001
  em.ControllingHeroEntity=heroes[1]
  L_HeroStore={getAllHero=function() return {{configId=109001,guid=1},{configId=108002,guid=2}} end}
  C_AttributeManager={GetAttValueByHeroGuid=function(_,guid,k)
    if k==1 then return guid==1 and 3000 or 1000 end
    return 0
  end}
  target.aliveProperty.hp=400000
  target.aliveProperty.weaknessPoint=8129
  m.configure({enabled=false,pluginDir=dir})
  m.configure({enabled=true,verbose=true,triggerRange=12,pluginDir=dir})
  local _,cold=tick()
  assert(cold:find("carry=109001") and cold:find("engage light") and cold:find("hero=109001"),cold)
  do
    local runner=up(m.tick,"genericRunner")
    local original=runner.plan
    em.ControllingHeroEntity=heroes[2]
    sync.curSkillId=10800201
    assert(tick()=="D")
    local support=heroes[2].entity.data.aliveProperty
    support.atk=1001
    for i=1,40 do
      assert(tick()=="D" and runner.plan==original and em.ControllingHeroEntity==heroes[2],"stat-only refresh")
    end
    support.atk=5000
    assert(tick(1,32)=="D" and runner.plan.carry==108002,"manual yield across carry change")
    support.atk=nil
    em.ControllingHeroEntity=heroes[1]
    sync.curSkillId=-1
    print(_VERSION,"cold start manual yield and plan reuse PASS")
  end
  print(_VERSION,"synthesized carry PASS")
  local open=io.open
  io.open=function(path,mode)
    if path:match("/rotation_plan%.json$") or path:match("/generic_rotation_plan%.json$") then
      return {read=function() return "{" end,close=yes}
    end
    return open(path,mode)
  end
  battle=false
  local _,invalid=m.tick(true)
  assert(invalid:find("invalid (",1,true) and invalid:find("fallback (",1,true)
    and not invalid:find("using built-in defaults",1,true),invalid)
  print(_VERSION,"malformed optional plans reported PASS")
  io=realIO
end

do
  local dir="测试中文路径/ChiyoTeamAuto/"
  local files={}
  local function read(name)
    local file=assert(realIO.open(root.."/"..name,"rb"))
    files[name]=file:read("*a")
    file:close()
  end
  for name in pairs(packaged) do read(name) end
  local utf8Marker={}
  local oldSystem=CS.System
  CS.System={Text={Encoding={UTF8=utf8Marker}},IO={FileInfo=function(path) return {Length=#files[path:sub(#dir+1)]} end,File={
    Exists=function(path) return path:sub(1,#dir)==dir and files[path:sub(#dir+1)]~=nil end,
    ReadAllText=function(path,encoding)
      assert(encoding==utf8Marker)
      return files[path:sub(#dir+1)]
    end
  }}}
  io=nil
  m.configure({enabled=true,pluginDir=dir,triggerRange=12})
  local _,loadedText=m.tick(true)
  assert(loadedText:find("library=9 invalid=0"),loadedText)
  local oversizedReads=0
  files["rotation_plan.json"]=string.rep("x",65537)
  local readText=CS.System.IO.File.ReadAllText
  CS.System.IO.File.ReadAllText=function(path,encoding)
    if path==dir.."rotation_plan.json" then oversizedReads=oversizedReads+1 end
    return readText(path,encoding)
  end
  local _,oversized=m.tick(true)
  assert(oversizedReads==0 and oversized:find("file over size limit",1,true),oversized)
  files["rotation_plan.json"]=nil
  CS.System=nil
  assert(m.preload(files)=="preloaded")
  local _,loadedMemory=m.tick(true)
  assert(loadedMemory:find("library=9 invalid=0"),loadedMemory)
  local touches=0
  local function touched() touches=touches+1 end
  CS.System={IO={File={Exists=touched,ReadAllText=touched},FileInfo=touched}}
  io={open=touched}
  assert(not files["rotation_plan.json"] and not files["generic_rotation_plan.json"])
  assert(m.preload(files,true)=="preloaded")
  local _,authoritative=m.tick(true)
  assert(authoritative:find("library=9 invalid=0") and touches==0,authoritative)
  assert(m.reset()=="reset")
  assert(up(m.reset,"state").phase==0 and not up(m.reset,"pinned")
    and not up(m.reset,"lastBlock") and not next(up(m.reset,"cache")))
  CS.System=oldSystem io=realIO
  print(_VERSION,"Unicode path, memory preload, reset PASS")
end

-- Step 2 tests: offFieldCooling + adaptiveBreak 4-phase state machine.
do
  local savedHeroes={heroes[1].entity.data.configId,heroes[2].entity.data.configId,heroes[3].entity.data.configId}
  local savedProps={heroes[1].entity.data.skillProperty,heroes[2].entity.data.skillProperty,heroes[3].entity.data.skillProperty}
  local savedAlive=target.aliveProperty
  local savedBoss=bw.BattleManager.IsInBossBattle
  local savedPetBreak=L_PlayerManager.firePetBreakSkill
  local savedCast=bw.SkillUtility.CastNextSkill
  local savedSwitch=L_FormationManager.switchMyPlayerMainControl
  local savedOpen=io.open
  local savedDir=root

  heroes[1].entity.data.configId=104001
  heroes[2].entity.data.configId=101014
  heroes[3].entity.data.configId=112001
  local savedStore=L_HeroStore
  L_HeroStore={getAllHero=function() return {{configId=104001,guid=1},{configId=101014,guid=2},{configId=112001,guid=3}} end}
  em.ControllingHeroEntity=heroes[1]
  bw.BattleManager.IsInBossBattle=yes
  L_FormationManager.switchMyPlayerMainControl=function(_,i)
    em.ControllingHeroEntity=heroes[i+1]
  end
  local function loadAb(text)
    battle=false
    bw.BattleManager.IsInBossBattle=no
    m.reset()
    m.preload({["generic_rotation_plan.json"]=text})
    m.configure({enabled=false})
    m.configure({enabled=true,verbose=true,bossOnly=false,triggerRange=12})
    local _,msg=tick()
    assert(msg:find("loaded",1,true),msg)
    bw.BattleManager.IsInBossBattle=yes
    return msg
  end

  local cdState={
    [104001]={inCD=false,ready=true,cool=0,charges=0},
    [101014]={inCD=false,ready=false,cool=0,charges=0}, -- uninitialized off-field Ready()==false
    [112001]={inCD=false,ready=true,cool=0,charges=0},
  }
  local slotIdMap={[1]=10,[2]=12,[3]=13,[4]=1,[5]=16}
  local function makeSkillProp(hid)
    return {
      GetSkillBySlot=function(_,slot)
        local st=cdState[hid]
        local cdObj={
          InCD=function() return st.inCD end,
          Ready=function() return st.ready end,
          coolTime=st.cool,
          currentChargeCount=st.charges,
        }
        return {id=hid*100+(slotIdMap[slot] or 1),Ready=yes,CanReleaseState=true,coolDown=cdObj}
      end,
      GetSkill=function()
        return {skillPlayer={currentSubSkillIndex=0,GetSkillPlayer=function()
          return list({{Value={GetType=function() return {Name="InjectToTarget"} end,startFrame=1,endFrame=10}}})
        end}}
      end,
    }
  end
  for _,h in ipairs(heroes) do
    h.entity.data.skillProperty=makeSkillProp(h.entity.data.configId)
    h.entity.data.aliveProperty={hp=1000,sp=100}
  end

  local fired={}
  bw.SkillUtility.CastNextSkill=function(_,id,index)
    fired[#fired+1]=id
    sync.curSkillId=id
    sync.curFrame=0
    return true
  end

  -- 1) offFieldCooling: Ready()==false with InCD()==false and cool==0 must NOT skip.
  io={open=function(path,mode)
    if mode=="rb" and path:find("generic_rotation_plan.json",1,true) then
      return {read=function(_,n) return plan:sub(1,n) end,close=yes}
    end
  end}
  target.entityId=7001
  target.IsWeaknessPointBreak=false
  target.IsInBreakCombineState=false
  target.aliveProperty={hp=3692575,maxHp=3692575,TotalHp=7385150,totalMaxHp=7385150,hpCount=2,hpIndex=0,weaknessPoint=20000,preBreakThreshold=5500}
  local offPlan=json('{"hero":101014,"code":"101014_E","skillId":10101412,"slot":"Skill2","wait":"cast"},{"hero":104001,"code":"104001_A","skillId":10400101,"slot":"Attack","wait":"cast"}',
    ',"opener":[],"options":{"skipOpenerOnNoBreak":false,"autoBreakFinisher":false}','[104001,101014,112001]')
  loadAb(offPlan)
  battle=true sync.curSkillId=-1 em.ControllingHeroEntity=heroes[1] fired={}
  local _,m1=tick()
  assert(not m1:find("off-field cooldown",1,true),m1)
  assert(em.ControllingHeroEntity.entity.data.configId==101014,m1)
  cdState[101014].ready=true
  local _,m2=tick()
  assert(fired[1]==10101412,m2)

  -- Multi-charge (charges=1, cool=5.0) must NOT skip off-field.
  cdState[101014]={inCD=false,ready=false,cool=5.0,charges=1}
  loadAb(offPlan)
  battle=true sync.curSkillId=-1 em.ControllingHeroEntity=heroes[1] fired={}
  local _,mc=tick()
  assert(not mc:find("off-field cooldown",1,true),mc)
  assert(em.ControllingHeroEntity.entity.data.configId==101014,mc)

  cdState[101014].ready=true -- Ready becomes valid on field.
  local _,charged=tick()
  assert(fired[1]==10101412 and sync.curSkillId==10101412,charged)

  -- Genuine inCD==true (charges=0) MUST skip with diagnostics.
  cdState[101014]={inCD=true,ready=false,cool=8.5,charges=0}
  loadAb(offPlan)
  battle=true sync.curSkillId=-1 em.ControllingHeroEntity=heroes[1] fired={}
  local _,m3=tick()
  assert(m3:find("off-field cooldown -> skip (inCD=true",1,true),m3)
  assert(em.ControllingHeroEntity.entity.data.configId==104001,m3)

  -- Genuine cool>0.05 (charges=0) even with inCD==false MUST skip.
  cdState[101014]={inCD=false,ready=false,cool=4.2,charges=0}
  loadAb(offPlan)
  battle=true sync.curSkillId=-1 em.ControllingHeroEntity=heroes[1] fired={}
  local _,m4=tick()
  assert(m4:find("off-field cooldown -> skip (inCD=false",1,true) and m4:find("cool=4.2",1,true),m4)
  cdState[101014]={inCD=false,ready=true,cool=0,charges=0}
  print(_VERSION,"offFieldCooling PASS")

  do
    loadAb(offPlan)
    battle=true sync.curSkillId=0 em.ControllingHeroEntity=heroes[2] fired={}
    tick()
    assert(select(2,tick()):find("cast confirmed",1,true))
    em.ControllingHeroEntity=heroes[3]
    local phase,line=tick()
    assert(phase=="D" and line:find("manual switch",1,true) and em.ControllingHeroEntity==heroes[3],line)

    loadAb(offPlan)
    battle=true sync.curSkillId=0 em.ControllingHeroEntity=heroes[1] fired={}
    tick(2)
    assert(em.ControllingHeroEntity==heroes[2] and fired[1]==10101412)
    em.ControllingHeroEntity=heroes[1]
    assert(select(2,tick()):find("switch drift",1,true))
    tick(1,12)
    assert(em.ControllingHeroEntity==heroes[2] and #fired==1)
    assert(select(2,tick()):find("cast confirmed",1,true))
  end

  -- 2) adaptiveBreak full lifecycle + autoBreakFinisher gate + UltraSkill protection + multi-bar execute + trash bypass.
  local abJson='{"schema":2,"name":"ab_trial","team":"ab_trial","roster":[104001,101014,112001],"loop":true,'..
    '"options":{"skipOpenerOnNoBreak":false,"autoBreakFinisher":true,"stepTimeout":6.0,"switchForceAfter":1.2},'..
    '"opener":[],'..
    '"actions":[{"hero":104001,"code":"TRASH_A","skillId":10400101,"slot":"Attack","wait":"cast"}],'..
    '"adaptiveBreak":{"enabled":true,"holdWpRatio":0.45,"preBreakBuffer":2500,"commitFloorRatio":0.08,'..
      '"maxHoldSec":10.0,"maxCommitSec":25.0,"executeHpRatio":0.12,'..
      '"readySp":{"104001":94,"112001":98,"101014":100},"carryHero":104001,"carryReadySp":94,'..
      '"build":[{"hero":112001,"code":"BUILD_E","skillId":11200112,"slot":"Skill2","wait":"cast"}],'..
      '"hold":[{"hero":104001,"code":"HOLD_A","skillId":10400101,"slot":"Attack","wait":"cast"}],'..
      '"commit":[{"hero":101014,"code":"COMMIT_R","skillId":10101413,"slot":"UltraSkill","wait":"end","when":{"spMin":100}},'..
                '{"hero":112001,"code":"COMMIT_MR","skillId":11200113,"slot":"UltraSkill","wait":"end","when":{"spMin":100,"bossNotBroken":true}}],'..
      '"commitBreak":[{"hero":112001,"code":"PUSH_Z","skillId":11200110,"slot":"Skill1","wait":"cast","when":{"bossNotBroken":true}}],'..
      '"burst":[{"hero":104001,"code":"BURST_R","skillId":10400113,"slot":"UltraSkill","wait":"end","when":{"spMin":100}},'..
               '{"hero":104001,"code":"BURST_A","skillId":10400101,"slot":"Attack","wait":"cast"}]}}'
  local abPetBreaks=0
  L_PlayerManager.firePetBreakSkill=function() abPetBreaks=abPetBreaks+1 return true end

  -- 2a) Full cycle: BUILD -> HOLD_PREP (suppresses autoBreakFinisher, ignores bar-0 low HP!) -> sp_ready -> BREAK_COMMIT (enables autoBreakFinisher, protects started UltraSkill) -> BURST_BROKEN -> recovery end -> BUILD.
  target.entityId=7002
  target.IsWeaknessPointBreak=false
  target.IsInBreakCombineState=false
  target.aliveProperty={hp=100000,maxHp=3692575,TotalHp=3792575,totalMaxHp=7385150,hpCount=2,hpIndex=0,weaknessPoint=20000,preBreakThreshold=5500}
  heroes[1].entity.data.aliveProperty.sp=50
  heroes[2].entity.data.aliveProperty.sp=50
  heroes[3].entity.data.aliveProperty.sp=50
  loadAb(abJson)
  battle=true sync.curSkillId=-1 em.ControllingHeroEntity=heroes[3] fired={}
  local _,b1=tick()
  assert(b1:find("phase loop -> BUILD reason=start",1,true),b1)
  -- Drop WP to 5000 (<= holdWp=9000 AND <= preBreak=5500); bar-0 hp is 2.7% but TotalHp is 51.4%, so must enter HOLD_PREP (NOT execute!) and suppress autoBreakFinisher!
  target.aliveProperty.weaknessPoint=5000
  sync.curSkillId=-1
  local _,h1=tick()
  assert(h1:find("phase BUILD -> HOLD_PREP reason=wp_hold",1,true),h1)
  assert(abPetBreaks==0,"autoBreakFinisher must be suppressed in HOLD_PREP")
  -- Tick again while in HOLD_PREP at wp=4500: still no pet break!
  target.aliveProperty.weaknessPoint=4500
  sync.curSkillId=-1
  tick(2)
  assert(abPetBreaks==0,"autoBreakFinisher stayed suppressed in HOLD_PREP")
  -- WP recovers above 1.15 * 9000 = 10350 even with full SP -> must return to BUILD (wp_recovered), NOT BREAK_COMMIT!
  heroes[1].entity.data.aliveProperty.sp=100
  heroes[2].entity.data.aliveProperty.sp=100
  heroes[3].entity.data.aliveProperty.sp=100
  target.aliveProperty.weaknessPoint=12000
  sync.curSkillId=-1
  local _,rec=tick()
  assert(rec:find("phase HOLD_PREP -> BUILD reason=wp_recovered",1,true),rec)
  -- Drop WP back to 5000 with full SP -> must go directly BUILD -> BREAK_COMMIT (sp_ready).
  -- During commit setup (before commitBreak), autoBreakFinisher stays suppressed so Lan/Maid R aren't preempted!
  target.aliveProperty.weaknessPoint=5000
  sync.curSkillId=-1
  local _,c1=tick()
  assert(c1:find("phase BUILD -> BREAK_COMMIT reason=sp_ready",1,true),c1)
  assert(abPetBreaks==0,"autoBreakFinisher must stay suppressed during commit setup before commitBreak")
  -- c1 switched to 101014; advance past switch readyAt (0.20s = 12 frames) to submit COMMIT_R.
  sync.curSkillId=-1
  local _,subR=tick(1,15)
  assert(fired[#fired]==10101413,"expected COMMIT_R: "..c1.." | "..subR)
  tick() -- confirm COMMIT_R started (curSkillId==10101413)
  -- Break boss MID-UltraSkill! Must NOT preempt COMMIT_R until it finishes!
  target.aliveProperty.weaknessPoint=0
  local _,mid=tick()
  assert(not mid:find("BURST_BROKEN",1,true),"must not abort started UltraSkill: "..mid)
  -- End COMMIT_R cleanly -> next tick must transition BREAK_COMMIT -> BURST_BROKEN!
  sync.curSkillId=-1
  local _,finR=tick(1,400) -- advances past UltraSkill endCap
  local _,br1=tick()
  assert((finR..br1):find("phase BREAK_COMMIT -> BURST_BROKEN reason=break_achieved",1,true),finR.." | "..br1)
  -- Recovery completes (wp=20000) -> exits BURST_BROKEN -> BUILD!
  target.aliveProperty.weaknessPoint=20000
  sync.curSkillId=-1
  local _,endB=tick()
  assert(endB:find("phase BURST_BROKEN -> BUILD reason=break_ended",1,true),endB)

  -- 2a2) Verify commit -> commitBreak transition re-enables autoBreakFinisher when boss still unbroken!
  target.aliveProperty.weaknessPoint=5000
  heroes[1].entity.data.aliveProperty.sp=100
  heroes[2].entity.data.aliveProperty.sp=0 -- COMMIT_R skips (spMin=100)
  heroes[3].entity.data.aliveProperty.sp=0 -- COMMIT_MR skips (spMin=100)
  -- Use executeHp to enter BREAK_COMMIT cleanly and skip straight through commit into commitBreak.
  local savedTotal=target.aliveProperty.TotalHp
  target.aliveProperty.TotalHp=500000
  sync.curSkillId=-1
  local trace=""
  for i=1,6 do
    sync.curSkillId=-1
    local _,lg=tick(1,15)
    trace=trace..lg
  end
  assert(trace:find("commitBreak",1,true),trace)
  assert(abPetBreaks>=1,"autoBreakFinisher must re-enable in commitBreak: "..trace)
  target.aliveProperty.TotalHp=savedTotal
  target.aliveProperty.weaknessPoint=0
  sync.curSkillId=-1 tick() -- -> BURST_BROKEN
  target.aliveProperty.weaknessPoint=20000
  sync.curSkillId=-1 tick() -- -> BUILD

  -- 2b) Surprise break in HOLD_PREP -> immediate BURST_BROKEN.
  target.aliveProperty.weaknessPoint=5000
  heroes[1].entity.data.aliveProperty.sp=40
  heroes[2].entity.data.aliveProperty.sp=40
  heroes[3].entity.data.aliveProperty.sp=40
  sync.curSkillId=-1
  local _,h2=tick()
  assert(h2:find("phase BUILD -> HOLD_PREP reason=wp_hold",1,true),h2)
  target.aliveProperty.weaknessPoint=0
  sync.curSkillId=-1
  local _,sb=tick()
  assert(sb:find("phase HOLD_PREP -> BURST_BROKEN reason=surprise_break",1,true),sb)
  target.aliveProperty.weaknessPoint=20000
  sync.curSkillId=-1 tick()

  -- 2c) maxHoldSec timeout -> BREAK_COMMIT (reason=max_hold).
  target.aliveProperty.weaknessPoint=6000
  sync.curSkillId=-1 tick() -- -> HOLD_PREP
  sync.curSkillId=-1
  local _,mh=tick(1,660) -- +11s > maxHoldSec=10s
  assert(mh:find("phase HOLD_PREP -> BREAK_COMMIT reason=max_hold",1,true),mh)

  -- 2d) True low TotalHp (<= 12%) -> bypasses HOLD_PREP directly to BREAK_COMMIT (reason=execute).
  target.entityId=7003
  target.aliveProperty={hp=700000,maxHp=3692575,TotalHp=700000,totalMaxHp=7385150,hpCount=2,hpIndex=1,weaknessPoint=20000,preBreakThreshold=5500}
  loadAb(abJson)
  battle=true sync.curSkillId=-1 em.ControllingHeroEntity=heroes[1]
  tick() -- BUILD at wp=20000
  target.aliveProperty.weaknessPoint=6000
  sync.curSkillId=-1
  local _,ex=tick()
  assert(ex:find("phase BUILD -> BREAK_COMMIT reason=execute",1,true),ex)

  -- 2e) Trash mob (peakWp == 0) bypasses adaptiveBreak and runs fallback actions (TRASH_A).
  target.entityId=7004
  target.aliveProperty={hp=50000,maxHp=50000,weaknessPoint=0}
  loadAb(abJson)
  battle=true sync.curSkillId=-1 em.ControllingHeroEntity=heroes[1] fired={}
  local _,tr=tick()
  assert(not tr:find("phase ",1,true) and tr:find("code=TRASH_A",1,true),tr)

  -- 2f) adaptiveBreak.opener (OPENER_SETUP -> BREAK_COMMIT commitBreak dynamic loop -> BURST_BROKEN):
  -- autoBreakFinisher stays off in OPENER_SETUP, turns on in commitBreak, and never casts BURST_R until wp==0!
  local opAbJson='{"schema":2,"name":"ab_op","team":"ab_op","roster":[104001,101014,112001],"loop":true,'..
    '"options":{"skipOpenerOnNoBreak":false,"autoBreakFinisher":true,"stepTimeout":6.0,"switchForceAfter":1.2},'..
    '"opener":[{"hero":112001,"code":"FALLBACK_OP","skillId":11200112,"slot":"Skill2","wait":"cast"}],'..
    '"actions":[{"hero":104001,"code":"TRASH_A","skillId":10400101,"slot":"Attack","wait":"cast"}],'..
    '"adaptiveBreak":{"enabled":true,"holdWpRatio":0.45,"preBreakBuffer":2500,"commitFloorRatio":0.08,'..
      '"maxHoldSec":10.0,"maxCommitSec":25.0,"executeHpRatio":0.12,'..
      '"readySp":{"104001":94,"112001":98,"101014":100},"carryHero":104001,"carryReadySp":94,'..
      '"opener":[{"hero":112001,"code":"OP_E","skillId":11200112,"slot":"Skill2","wait":"cast"}],'..
      '"build":[{"hero":112001,"code":"BUILD_E","skillId":11200112,"slot":"Skill2","wait":"cast"}],'..
      '"hold":[{"hero":104001,"code":"HOLD_A","skillId":10400101,"slot":"Attack","wait":"cast"}],'..
      '"commit":[{"hero":101014,"code":"COMMIT_R","skillId":10101413,"slot":"UltraSkill","wait":"end","when":{"spMin":100}}],'..
      '"commitBreak":[{"hero":112001,"code":"PUSH_Z","skillId":11200110,"slot":"Skill1","wait":"cast","when":{"bossNotBroken":true}}],'..
      '"burst":[{"hero":104001,"code":"BURST_R","skillId":10400113,"slot":"UltraSkill","wait":"end","when":{"spMin":100}}]}}'
  target.entityId=7005
  target.IsWeaknessPointBreak=false
  target.IsInBreakCombineState=false
  target.aliveProperty={hp=3692575,maxHp=3692575,TotalHp=7385150,totalMaxHp=7385150,hpCount=2,hpIndex=0,weaknessPoint=20000,preBreakThreshold=5500}
  heroes[1].entity.data.aliveProperty.sp=100
  heroes[2].entity.data.aliveProperty.sp=100
  heroes[3].entity.data.aliveProperty.sp=100
  abPetBreaks=0
  loadAb(opAbJson)
  battle=true sync.curSkillId=-1 em.ControllingHeroEntity=heroes[3] fired={}
  local _,op1=tick()
  assert(op1:find("phase opener -> OPENER_SETUP reason=opener_start",1,true),op1)
  assert(op1:find("code=OP_E",1,true),op1)
  -- Drop wp below preBreak while still in OPENER_SETUP: autoBreakFinisher stays suppressed until OP_E finishes!
  target.aliveProperty.weaknessPoint=4000
  local _,op2=tick() -- OP_E confirms cast -> transitions OPENER_SETUP -> BREAK_COMMIT (commitBreak)!
  assert(op2:find("phase OPENER_SETUP -> BREAK_COMMIT reason=opener_commit",1,true),op2)
  -- Loop PUSH_Z 3 times while wp stays > 0: autoBreakFinisher fires and BURST_R must NOT fire yet!
  for _=1,6 do
    sync.curSkillId=-1
    tick(1,15)
  end
  assert(abPetBreaks>=1,"expected autoBreakFinisher in opener commitBreak")
  for _,id in ipairs(fired) do assert(id~=10400113,"BURST_R must not fire before wp==0") end
  -- Now break boss (wp=0) -> immediate BREAK_COMMIT -> BURST_BROKEN!
  target.aliveProperty.weaknessPoint=0
  sync.curSkillId=-1
  local _,opBr=tick()
  assert(opBr:find("phase BREAK_COMMIT -> BURST_BROKEN reason=break_achieved",1,true),opBr)
  -- An early break must preempt an unconfirmed setup E, even on the first cast.
  local function resetOp()
    target.aliveProperty.weaknessPoint=20000
    loadAb(opAbJson)
    battle=true sync.curSkillId=-1 em.ControllingHeroEntity=heroes[3] fired={}
    tick()
  end
  resetOp()
  target.aliveProperty.weaknessPoint=0
  local _,early=tick()
  assert(early:find("OPENER_SETUP -> BURST_BROKEN",1,true),early)

  -- An adaptive Z may only start above its configured WP reserve.
  local gated=opAbJson:gsub('"code":"OP_E"', '"code":"OP_E","when":{"wpRatioMin":0.7}')
  target.aliveProperty.weaknessPoint=20000
  loadAb(gated)
  battle=true sync.curSkillId=-1 em.ControllingHeroEntity=heroes[3] fired={}
  local _,okGate=tick()
  assert(okGate:find("submit id=11200112",1,true),okGate)

  local doubled=gated:gsub('"opener":%[({"hero":112001,"code":"OP_E".-})%]', '"opener":[%1,%1]')
  assert(doubled~=gated)
  loadAb(doubled)
  battle=true sync.curSkillId=-1 em.ControllingHeroEntity=heroes[3] fired={}
  tick()
  target.aliveProperty.weaknessPoint=13000
  tick()
  sync.curSkillId=-1
  local _,low=tick()
  assert(low:find("when failed (wpRatioMin)",1,true) and #fired==1,low)

  -- A wave gap during setup must not retain the old abSteps array.
  resetOp()
  battle=false bw.BattleManager.IsInBossBattle=no tick()
  battle=true bw.BattleManager.IsInBossBattle=yes
  local _,wave=tick()
  assert(wave:find("phase loop -> BUILD",1,true) and not wave:find("OP_E",1,true),wave)

  do
    target.aliveProperty.weaknessPoint=20000
    for _,h in ipairs(heroes) do h.entity.data.aliveProperty.sp=50 end
    loadAb(abJson)
    battle=true sync.curSkillId=0 em.ControllingHeroEntity=heroes[3] fired={}
    tick()
    target.aliveProperty.weaknessPoint=5000
    sync.curSkillId=0
    assert(select(2,tick()):find("BUILD -> HOLD_PREP",1,true))
    em.ControllingHeroEntity=heroes[2]
    local phase,line=tick()
    assert(phase=="D" and line:find("manual switch",1,true) and em.ControllingHeroEntity==heroes[2],line)
  end

  -- A stale scene rejects starts even though the input queue accepts them.
  -- Stop issuing commands, then recover on SP progress without requiring a hit.
  local normalCast=bw.SkillUtility.CastNextSkill
  bw.SkillUtility.CastNextSkill=function(_,id) fired[#fired+1]=id return true end
  target.aliveProperty.weaknessPoint=20000
  loadAb(abJson)
  battle=true sync.curSkillId=-1 em.ControllingHeroEntity=heroes[3] fired={}
  local paused=false
  for _=1,300 do
    local _,line=tick(1,12)
    if line:find("paused after repeated idle",1,true) then paused=true break end
  end
  assert(paused,"missing idle pause")
  local count=#fired
  tick(4)
  assert(#fired==count,"cast during stale scene")
  em.ControllingHeroEntity.entity.data.aliveProperty.sp=83
  local _,wake=tick()
  assert(wake:find("resumed on combat progress",1,true),wake)
  do
    local ordinary=json('{"hero":112001,"slot":"Skill2","skillId":11200112,"wait":"cast"}',
      ',"loop":true','[104001,101014,112001]')
    local reject=bw.SkillUtility.CastNextSkill
    for _,rotation in ipairs({ordinary,abJson}) do
      bw.SkillUtility.CastNextSkill=reject
      loadAb(rotation)
      battle=true sync.curSkillId=0 em.ControllingHeroEntity=heroes[3] fired={}
      local failures=0
      for _=1,100 do
        local _,line=tick(1,12)
        if line:find("confirm timeout",1,true) then failures=failures+1 end
        if line:find("paused after repeated idle",1,true) then break end
      end
      assert(failures==(rotation==ordinary and 6 or 3),"idle threshold "..failures)
      for i,delay in ipairs({3,6,10,10}) do
        local before=#fired
        tick(delay*5-1,12)
        assert(#fired==before,"early probe or retry")
        if i==2 then
          sync.nextSkillId=10400112 tick(10,12)
          assert(#fired==before,"probe bypassed occupied queue")
          sync.nextSkillId=0
        end
        if i==4 then bw.SkillUtility.CastNextSkill=normalCast end
        tick(1,13)
        assert(#fired==before+1,"missing probe at "..delay)
      end
      local _,line=tick()
      assert(line:find("cast confirmed",1,true),line)
      sync.curSkillId=0
      local before=#fired
      tick()
      assert(#fired==before+1,"rotation stayed paused")
    end
  end
  bw.SkillUtility.CastNextSkill=normalCast
  print(_VERSION,"adaptiveBreak full suite PASS")

  do
    local prev=L_PlayerManager.firePetSkill
    local sent=0
    L_PlayerManager.firePetSkill=function() sent=sent+1 end
    local function pet(wait)
      loadAb(json('{"hero":104001,"slot":"Q","wait":"'..wait..'"},{"hero":104001,"slot":"Attack","wait":"cast"}',
        ',"loop":false','[104001,101014,112001]'))
      battle=true sync.curSkillId=-1 em.ControllingHeroEntity=heroes[1] fired={}
      local _,line=tick()
      assert(not line:find("pet confirmed",1,true),line)
      return line
    end
    pet("pet")
    assert(sent==1)
    tick(1,6)
    assert(#fired==0)
    cdState[104001].cool=2
    local first=#history+1
    tick(7)
    local result=table.concat(history," ",first)
    assert(result:find("advance pet confirmed",1,true),result)
    cdState[104001].cool=0
    pet("pet")
    tick(1,14)
    assert(#fired==0)
    local _,timeout=tick(1,2)
    assert(timeout:find("pet submitted (unconfirmed)",1,true),timeout)
    tick()
    assert(fired[1]==10400101 and sent==2)
    assert(pet("cast"):find("advance cast submitted",1,true))
    L_PlayerManager.firePetSkill=prev
    print(_VERSION,"pet confirmation / bounded submission PASS")
  end

  -- 3) Activity/Scenario dungeon scene fallback (e.g. world=6572 unity_dungeon_fulisi_trial_01_art).
  do
    local az=CS.Lens.Gameplay.Modules.Azur.AzurWorld
    local savedAbyss=az.abyssMgr
    local savedDM=az.DungeonMgr
    local savedPC=az.proxyCenter
    local savedSM=CS.UnityEngine.SceneManagement
    az.abyssMgr={isInAbyss=false}
    az.DungeonMgr={CheckIsDungeonScene=no}
    local curScenes={"unity_neutralfield_art"}
    az.proxyCenter={curWorldId=6572,curWorldType="BigWorld"}
    CS.UnityEngine.SceneManagement={SceneManager={
      sceneCount=1,
      GetSceneAt=function(i) return {name=curScenes[i+1]} end,
      GetActiveScene=function() return {name=curScenes[1]} end,
    }}
    local mLoad=loadAb(offPlan)
    assert(mLoad:find("not_in_dungeon",1,true),mLoad)
    battle=true sync.curSkillId=-1 em.ControllingHeroEntity=heroes[1]
    local pTown,mTown=tick(1,60)
    assert(pTown=="0" and mTown=="",pTown.." | "..mTown)

    -- Enter activity battle scene unity_dungeon_fulisi_trial_01_art -> must detect inDungeon and engage!
    curScenes={"world_6572","unity_dungeon_fulisi_trial_01_art"}
    CS.UnityEngine.SceneManagement.SceneManager.sceneCount=2
    local pAct,mAct=tick()
    assert(pAct=="G" and mAct:find("scene dungeon detected (scene=unity_dungeon_fulisi_trial_01_art)",1,true),pAct.." | "..mAct)

    az.proxyCenter.curWorldType="Town"
    assert(tick()=="0","town with residual trial")
    az.proxyCenter.curWorldType="OpenWorld"
    assert(tick()=="0","open world with residual trial")
    az.proxyCenter.curWorldType="BigWorld"
    local sm=CS.UnityEngine.SceneManagement.SceneManager
    sm.GetSceneAt=function(i) return {name=curScenes[i+1],isLoaded=false} end
    assert(tick()=="0","unloaded trial")
    curScenes[1]="reedboundary_02"
    assert(tick()=="G","active scene change")
    curScenes[1]="unity_neutralfield_art"
    assert(tick()=="0","active scene exit")

    -- Return to forestfield open-world, then test curWorldType="Scenario" fallback.
    m.reset()
    curScenes={"unity_forestfield_art"}
    CS.UnityEngine.SceneManagement.SceneManager.sceneCount=1
    az.proxyCenter.curWorldType="Scenario"
    local pSc,mSc=tick(1,60)
    assert(pSc=="G" and mSc:find("scene dungeon detected (worldType=Scenario)",1,true),pSc.." | "..mSc)

    local attrs=C_AttributeManager
    C_AttributeManager={GetAttValueByHeroGuid=function() return 3000 end}
    target.entityId=7081
    target.aliveProperty={hp=10000,maxHp=10000,hpCount=1,weaknessPoint=20000}
    loadAb(abJson)
    battle=true sync.curSkillId=-1 em.ControllingHeroEntity=heroes[1] fired={}
    local _,entry=tick()
    assert(entry:find("engage light") and fired[1]==10400101,entry)
    tick()
    sync.curSkillId=-1
    tick()
    assert(em.ControllingHeroEntity==heroes[1] and fired[2]==10400101,"lost light loop")
    target.entityId=7082
    target.aliveProperty={hp=3000000,maxHp=3000000,hpCount=1,weaknessPoint=20000}
    sync.curSkillId=-1
    local _,heavy=tick(1,12)
    assert(heavy:find("BUILD",1,true) and em.ControllingHeroEntity==heroes[3],heavy)
    C_AttributeManager=attrs
    az.abyssMgr,az.DungeonMgr,az.proxyCenter=savedAbyss,savedDM,savedPC
    CS.UnityEngine.SceneManagement=savedSM
    print(_VERSION,"activity/scenario scene dungeon fallback PASS")
  end

  -- 4) Synthesized Chiyo plan (e.g. 104001+112001+199001 in activity) must not use 3s wait=end Skill1,
  -- and must put Skill2 directly before Attack(6) + gated cast H.
  do
    heroes[1].entity.data.configId=104001
    heroes[2].entity.data.configId=112001
    heroes[3].entity.data.configId=199001
    L_HeroStore={getAllHero=function() return {
      {configId=104001,guid=1,lv=90},{configId=112001,guid=2,lv=80},{configId=199001,guid=3,lv=70}
    } end}
    C_AttributeManager={GetAttValueByHeroGuid=function(_,guid,k)
      if k==1 then return guid==1 and 3000 or 1000 end
      return 0
    end}
    heroes[1].entity.data.aliveProperty={hp=1000,sp=10}
    heroes[2].entity.data.aliveProperty={hp=1000,sp=10}
    heroes[3].entity.data.aliveProperty={hp=1000,sp=10}
    target.entityId=7099
    target.aliveProperty={hp=100000,maxHp=100000,weaknessPoint=6000}
    battle=false bw.BattleManager.IsInBossBattle=no
    m.reset()
    m.preload({})
    m.configure({enabled=false})
    m.configure({enabled=true,verbose=true,bossOnly=false,triggerRange=12})
    tick()
    battle=true bw.BattleManager.IsInBossBattle=no sync.curSkillId=-1 em.ControllingHeroEntity=heroes[1]
    local _,syn=tick()
    assert(syn:find("AutoColdStart_104001,112001,199001 carry=104001",1,true),syn)
    assert(not syn:find("code=Skill1",1,true),"synthesized Chiyo must not open with 3s Skill1: "..syn)
    local second,third=heroes[2].entity.data.aliveProperty,heroes[3].entity.data.aliveProperty
    local function refresh(expected)
      sync.curSkillId=-1 em.ControllingHeroEntity=heroes[1]
      local _,line=tick(1,32)
      assert(line:match("carry=%d+ supports=[%d,]*")==expected,line)
    end
    third.hp=0
    refresh("carry=104001 supports=112001")
    second.atk=5000
    refresh("carry=112001 supports=104001")
    second.hp=0 third.hp=1000
    refresh("carry=104001 supports=199001")
    second.hp,second.atk=1000,nil
    print(_VERSION,"cold start viability / trial stats PASS")
    -- Isolate the carry loop with both supports down and insufficient SP for Ultra.
    local pet,stacks=L_PlayerManager.firePetSkill,fire.numberLayers
    L_PlayerManager.firePetSkill=function() end
    second.hp,third.hp=0,0
    for _,layers in ipairs({3,4}) do
      m.reset()
      fired={} fire.numberLayers=layers
      sync.curSkillId=-1
      local _,start=tick()
      assert(start:find("code=Q hero=104001",1,true),start)
      tick(3,8) -- pet confirmation window, then Ultra SP gate
      fired={}
      local function castAndFinish(id)
        local before=#fired
        local _,log=tick()
        assert(#fired==before+1 and fired[#fired]==id and sync.curSkillId==id,log)
        sync.curFrame=35
        tick(1,8)
        sync.curSkillId=-1
      end
      sync.curSkillId=10400121 sync.curFrame=2
      for i=1,4 do castAndFinish(10400101) end
      castAndFinish(10400112)
      for i=1,6 do castAndFinish(10400101) end
      local _,heavy=tick()
      if layers==3 then
        assert(#fired==12 and fired[12]==10400110,heavy)
      else
        assert(#fired==11 and heavy:find("buffMax",1,true),heavy)
      end
    end
    second.hp,third.hp=1000,1000
    L_PlayerManager.firePetSkill,fire.numberLayers=pet,stacks
    -- Switch-in entry skill (10400121) must not block Attack for 3s waiting for its 180-frame tail.
    local entryPlan=json('{"hero":104001,"code":"A1","skillId":10400101,"slot":"Attack","wait":"continuous"}',
      ',"opener":[],"options":{"skipOpenerOnNoBreak":false,"autoBreakFinisher":false}','[104001,112001,199001]')
    loadAb(entryPlan)
    battle=true sync.curSkillId=10400121 sync.curFrame=2 em.ControllingHeroEntity=heroes[1] fired={}
    local _,en=tick()
    assert(fired[1]==10400101,"Attack must cancel switch-in 10400121 immediately: "..en)
    print(_VERSION,"synthesized Chiyo burst order & switch-in cancel PASS")
  end

  -- Restore shared fixtures cleanly.
  L_HeroStore=savedStore
  for i=1,3 do
    heroes[i].entity.data.configId=savedHeroes[i]
    heroes[i].entity.data.skillProperty=savedProps[i]
    heroes[i].entity.data.aliveProperty={hp=10}
  end
  target.aliveProperty=savedAlive
  bw.BattleManager.IsInBossBattle=savedBoss
  L_PlayerManager.firePetBreakSkill=savedPetBreak
  bw.SkillUtility.CastNextSkill=savedCast
  L_FormationManager.switchMyPlayerMainControl=savedSwitch
  io=savedOpen
end
