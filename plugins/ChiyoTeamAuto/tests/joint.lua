-- Run from repository root in a fresh Lua VM.
local root=arg and arg[1] or "plugins/ChiyoTeamAuto"
local source=assert(loadfile(root.."/assets/chiyo_team_auto.lua"))


 function list(items)
  return {GetEnumerator=function() local i=0 return {MoveNext=function(self) i=i+1 self.Current=items[i] return self.Current~=nil end} end}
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
    phase=phase:sub(1,1)
    assert(not msg:find("^W"),msg)
    history[#history+1]=msg
  end
  return phase,msg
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
print(_VERSION,"scene PASS")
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
  target.aliveProperty.hp=10 tick()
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
  local function startTrial(extra)
    em.ControllingHeroEntity=heroes[3]
    sync.curSkillId=-1 sync.nextSkillId=0
    attempts,forced,updates,scans=0,0,0,0
    local msg=reload(json(charge..','..swap,extra or '', '[109001,108002,112001]'))
    assert(msg:find("loaded"),msg)
    battle=true
    return select(2,tick())
  end
  local function solo()
    startTrial()
    tick()
    assert(updates==8,"solo charge "..updates)
    sync.curSkillId=11200141 tick()
    sync.curSkillId=-1 tick(100)
    assert(attempts>=4 and forced==1,"solo force "..attempts)
  end
  solo()
  visitors[6]=foreign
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
io=realIO

battle=true sync.curSkillId=-1 target.aliveProperty.weaknessPoint=0
local _,route=tick()
assert(route:find("generic engage team=team_chiyo_maid_lulu"),route)
print(_VERSION,"Chiyo generic PASS")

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
  CS.System={Text={Encoding={UTF8=utf8Marker}},IO={File={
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
  CS.System=nil
  assert(m.preload(files)=="preloaded")
  local _,loadedMemory=m.tick(true)
  assert(loadedMemory:find("library=9 invalid=0"),loadedMemory)
  assert(m.reset()=="reset")
  local function up(fn,key)
    for i=1,100 do
      local name,value=debug.getupvalue(fn,i)
      if name==key then return value end
      if not name then break end
    end
    error(key)
  end
  assert(up(m.reset,"state").phase==0 and not up(m.reset,"pinned")
    and not up(m.reset,"lastBlock") and not next(up(m.reset,"cache")))
  CS.System=oldSystem io=realIO
  print(_VERSION,"Unicode path, memory preload, reset PASS")
end
