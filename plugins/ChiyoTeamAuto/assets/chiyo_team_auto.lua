local BigWorld = CS.Lens.Gameplay.Modules.BigWorld
local Time = CS.UnityEngine.Time
local chiyo0 = {FIRE_BUFF=104001132}
local fault
local function report(key,err) fault=tostring(key).." "..tostring(err) end
local function readProp(o,k) return o[k] end
local function callMethod(o,k,...) return o[k](o,...) end
local function convertInt(v) return CS.System.Convert.ToInt32(v) end
local function get(object, name)
  if object == nil then return nil end
  local ok, value = pcall(readProp,object,name)
  if ok then return value end
  report(name, value)
  return nil
end

-- Game time in seconds. Time.time is a 32-bit float, about half a tick coarse after a day of play;
-- timeAsDouble is the same clock in double precision.
local function gameTime()
  local ok, value = pcall(readProp,Time,"timeAsDouble")
  if ok and type(value) == "number" then return value end
  return get(Time, "time")
end

local function invoke(object, name, ...)
  if object == nil then return nil end
  local ok, value = pcall(callMethod,object,name,...)
  if ok then return value end
  report(name, value)
  return nil
end

-- xLua hands enums over as userdata unless the enum is GC-optimised to a number.
local function number(value)
  if value == nil or type(value) == "number" then return value end
  local ok, result = pcall(convertInt,value)
  if ok and type(result) == "number" then return result end
  ok, result = pcall(callMethod,value,"GetHashCode")
  if ok and type(result) == "number" then return result end
  return nil
end
local function controlledHero()
  local handle = get(BigWorld.EntityManager, "ControllingHeroEntity")
  if handle == nil or not invoke(handle, "IsValid") then return nil end
  local data = get(get(handle, "entity"), "data")
  if data == nil then return nil end
  return handle, data
end
local function enumerate(array,visit)
  local it,i=array:GetEnumerator(),0
  while it:MoveNext() do visit(i,it.Current) i=i+1 end
end
local function each(array, visit)
  if array == nil then return end
  local ok,err=pcall(enumerate,array,visit)
  if not ok then report("enumerate", err) end
end
local function worldPosition(handle)
  local p = get(get(get(handle, "entity"), "transform"), "worldPosition")
  if p == nil then return nil end
  local x, y, z = number(p.x), number(p.y), number(p.z)
  if x == nil or y == nil or z == nil then return nil end
  return { x, y, z }
end
function chiyo0.fpNumber(v)
  if v == nil then return nil end

  if type(v) == "number" then
    if v ~= v or v == math.huge or v == -math.huge then return nil end
    return v
  end

  local ok, text = pcall(tostring, v)
  if not ok or type(text) ~= "string" then return nil end

  local raw = text:match("^%s*([^:%s]+)%s*:%s*[+-]?%d+%s*$")
    or text:match("^%s*([^:%s]+)%s*$")

  if raw == nil then return nil end

  local valid = raw:match("^[+-]?%d+%.?%d*$")
    or raw:match("^[+-]?%d+%.?%d*[eE][+-]?%d+$")
    or raw:match("^[+-]?%.%d+$")
    or raw:match("^[+-]?%.%d+[eE][+-]?%d+$")

  if valid == nil then return nil end

  local n = tonumber(raw)
  if n == nil or n ~= n or n == math.huge or n == -math.huge then
    return nil
  end

  return n
end
function chiyo0.fireStacks(data)
  local ep = get(data, "elementProperty")
  if ep == nil then return nil end

  local list = get(ep, "existElements")
  if list == nil then return nil end

  local stacks = 0
  local invalid = false

  local ok, err = pcall(function()
    each(list, function(_, el)
      if el ~= nil and el.elementConfigId == chiyo0.FIRE_BUFF then
        local n = number(el.numberLayers)

        if type(n) ~= "number" or n ~= n
          or n < 0 or n > 6 or n ~= math.floor(n) then
          invalid = true
          return
        end

        if n > stacks then
          stacks = n
        end
      end
    end)
  end)

  if not ok then
    report("chiyoFireStacks", err)
    return nil
  end

  if invalid then return nil end
  return stacks
end

-- CanReleaseState describes action windows and can be false even at idle.
function chiyo0.skillReady(data,slotName)
  local pet=slotName=="Q"
  local slot=pet and 5 or number(get(BigWorld.ESkillSlotType,slotName))
  if not slot then return nil,"no_slot" end
  local sk=invoke(get(data,"skillProperty"),"GetSkillBySlot",slot)
  local id=number(get(sk,"id"))
  if not id or id<=0 then
    if not pet then return nil,"no_skill" end
    id=nil -- Q is a manager command even when slot 5 is unavailable.
  end
  local cd=get(sk,"coolDown")
  local ready=invoke(sk,"Ready")
  local cdReady=invoke(cd,"Ready")
  local inCD=invoke(cd,"InCD")
  local charges=number(get(cd,"currentChargeCount")) or number(get(cd,"chargeCount")) or 0
  local rel=get(sk,"CanReleaseState")
  if ready==false then return nil,"skill_not_ready",rel,cd end
  if cdReady==false or (inCD==true and charges<=0) then return nil,"cooldown",rel end
  if slotName=="UltraSkill" and ready~=true then return nil,"ultimate_unconfirmed",rel end
  return id,"ready",rel,cd
end

-- A nil or non-positive nextId represents an empty skill queue.
function chiyo0.queueEmpty(s)
  return s.nextId == nil
    or (type(s.nextId) == "number" and s.nextId <= 0)
end

local function isQueueReady(cur,nextId)
  return (cur~=nil and cur<=0) or chiyo0.queueEmpty({nextId=nextId})
end

local defaults={
  rosterKey="104001,108002,112001",name="New_TextAxis_QERZ",roles={1,3,1,2,3,1,3},plan={"EZ","E","QRZ","QERZ","EZ","EZ",""},
  finisherStep=6,burstStep=7,options={lethalBreakWp=1200,maxExtraActions=8,finisherTimeout=14}
}
local rotation=defaults
local reloadPlan=true
local arrayTag,null={},{}

-- Bounded JSON decoder. Keep arrays distinct from objects and never evaluate input.
local function decode(text)
  local pos=1
  local function check(ok,msg)
    if not ok then error(msg.." at byte "..pos,0) end
  end
  local function peek()
    pos=text:match("^[ \t\n\r]*()",pos)
    return text:sub(pos,pos)
  end
  local escapes={['"']='"',['\\']='\\',['/']='/',b='\b',f='\f',n='\n',r='\r',t='\t'}
  local function hex()
    local x=text:sub(pos,pos+3)
    check(x:match("^%x%x%x%x$"),"bad unicode escape")
    pos=pos+4
    return tonumber(x,16)
  end
  local function str()
    check(peek()=='"',"expected string")
    pos=pos+1
    local parts={}
    while true do
      local i=text:find('[%z\1-\31"\\]',pos)
      check(i,"unterminated string")
      parts[#parts+1]=text:sub(pos,i-1)
      pos=i+1
      local c=text:sub(i,i)
      if c=='"' then return table.concat(parts) end
      check(c=='\\',"unescaped control")
      local e=text:sub(pos,pos)
      pos=pos+1
      if e=="u" then
        local cp=hex()
        if cp>=0xd800 and cp<=0xdbff then
          check(text:sub(pos,pos+1)=="\\u","missing low surrogate")
          pos=pos+2
          local low=hex()
          check(low>=0xdc00 and low<=0xdfff,"invalid surrogate")
          cp=0x10000+(cp-0xd800)*1024+low-0xdc00
        end
        check(cp<0xd800 or cp>0xdfff,"invalid surrogate")
        parts[#parts+1]=utf8.char(cp)
      else
        check(escapes[e],"invalid escape")
        parts[#parts+1]=escapes[e]
      end
    end
  end
  local function parse(depth)
    check(depth<=12,"nesting limit")
    local c=peek()
    if c=='"' then return str() end
    if c=="{" or c=="[" then
      local arr=c=="["
      local out=arr and setmetatable({},arrayTag) or {}
      local close=arr and "]" or "}"
      pos=pos+1
      if peek()==close then pos=pos+1 return out end
      while true do
        local k=#out+1
        if not arr then
          k=str()
          check(out[k]==nil,"duplicate key")
          check(peek()==":","expected colon")
          pos=pos+1
        end
        out[k]=parse(depth+1)
        local sep=peek()
        pos=pos+1
        if sep==close then return out end
        check(sep==",","expected comma")
      end
    end
    for k,v in pairs({["true"]=true,["false"]=false,["null"]=null}) do
      if text:sub(pos,pos+#k-1)==k then pos=pos+#k return v end
    end
    local token=text:match("^%-?%d+%.?%d*[eE]?[+-]?%d*",pos)
    check(token~=nil,"invalid value")
    local n=tonumber(token)
    check(n and math.abs(n)<math.huge and not token:match("^%-?0%d") and
      not token:match("%.[^0-9]") and not token:match("%.$"),"invalid value")
    pos=pos+#token
    return n
  end
  local result=parse(1)
  check(peek()=="","trailing input")
  return result
end

local function validateLocation(o)
  if o.coopLock~=nil and type(o.coopLock)~="boolean" then error("invalid coopLock",0) end
  if o.skipOpenerOnLowHp~=nil and type(o.skipOpenerOnLowHp)~="boolean" then error("invalid skipOpenerOnLowHp",0) end
  if o.skipOpenerOnNoBreak~=nil and type(o.skipOpenerOnNoBreak)~="boolean" then error("invalid skipOpenerOnNoBreak",0) end
  if o.autoBreakFinisher~=nil and type(o.autoBreakFinisher)~="boolean" then error("invalid autoBreakFinisher",0) end
  if o.bossOnly~=nil and type(o.bossOnly)~="boolean" then error("invalid bossOnly",0) end
  if o.abyssOnly~=nil and type(o.abyssOnly)~="boolean" then error("invalid abyssOnly",0) end
  if o.dungeonOnly~=nil and type(o.dungeonOnly)~="boolean" then error("invalid dungeonOnly",0) end
  if o.mapIds==nil then return end
  if getmetatable(o.mapIds)~=arrayTag then error("mapIds must be an array",0) end
  for _,id in ipairs(o.mapIds) do
    if type(id)~="number" or id<=0 or id%1~=0 then error("invalid mapIds entry",0) end
  end
end

local function validate(r)
  local function requirePlan(ok,msg) if not ok then error(msg,0) end end
  local function object(v) return type(v)=="table" and v~=null and not getmetatable(v) end
  local function integer(v) return type(v)=="number" and v%1==0 end
  requirePlan(object(r) and r.schema==1,"expected schema 1")
  for _,key in ipairs({"name","source"}) do
    requirePlan(r[key]==nil or (type(r[key])=="string" and not r[key]:find("%c")),"invalid "..key)
  end
  requirePlan(getmetatable(r.roles)==arrayTag and getmetatable(r.plan)==arrayTag,"roles/plan must be arrays")
  local n=#r.roles
  requirePlan(n>=3 and n<=12 and #r.plan==n,"expected 3..12 matching roles/plan entries")
  local b=r.burstStep
  if b==nil then b=n end
  requirePlan(integer(b) and b>=2 and b<=n and r.roles[b]==3 and r.plan[b]=="","invalid burstStep")
  local last
  for i=1,n do
    local role,a=r.roles[i],r.plan[i]
    requirePlan(role==1 or role==2 or role==3,"invalid role "..i)
    requirePlan(type(a)=="string" and (i==b or a:match("^[EQZR]+$")),"invalid action string "..i)
    if i<b and role==1 then last=i end
  end
  local f=r.finisherStep
  if f==nil then f=last end
  requirePlan(integer(f) and f>=1 and f<b and r.roles[f]==1,"invalid or missing Maid finisher")
  r.finisherStep,r.burstStep=f,b
  if r.options==nil then r.options={} end
  local o=r.options
  requirePlan(object(o),"options must be an object")
  validateLocation(o)
  for _,k in ipairs({"chiyoBurstQ","luluChargeZ"}) do
    requirePlan(o[k]==nil or type(o[k])=="boolean","invalid "..k)
  end
  local function clamp(k,lo,hi)
    if o[k]==nil then o[k]=defaults.options[k] end
    requirePlan(type(o[k])=="number" and (k~="maxExtraActions" or integer(o[k])),"invalid "..k)
    o[k]=math.max(lo,math.min(hi,o[k]))
  end
  clamp("lethalBreakWp",0,5000)
  clamp("maxExtraActions",0,12)
  clamp("finisherTimeout",1,25)
  return r
end

local paths={root="Cabbird/"}
function paths.open(name)
  if not io or not io.open then return nil,"io.open unavailable" end
  if paths.pluginDir then
    local ok,f=pcall(io.open,paths.pluginDir..name,"rb")
    if ok and f then return f end
    -- Do not mix optional files from another installation into a valid package.
    if paths.authoritative then return nil,"missing or unreadable file" end
  end
  if not paths.roots then
    paths.roots={"Cabbird/",""}
    -- The game can have a different working directory from the launcher.
    pcall(function()
      local modules=CS.System.Diagnostics.Process.GetCurrentProcess().Modules
      for i=0,modules.Count-1 do
        local m=modules[i]
        if tostring(m.ModuleName):lower()=="cabbird.core.dll" then
          local dir=tostring(m.FileName):gsub("\\","/"):match("^(.*/)")
          if dir then table.insert(paths.roots,1,dir) end
          break
        end
      end
    end)
  end
  for _,root in ipairs(paths.roots) do
    local ok,f=pcall(function() return io.open(root.."plugins/ChiyoTeamAuto/"..name,"rb") end)
    if ok and f then
      paths.root,paths.roots,paths.probed=root,{root},true
      return f
    end
  end
  if not paths.probed then
    paths.probed=true
    -- Some launchers leave the game in an unrelated working directory.
    -- Accept only a single installed package and pin it for every subsequent read.
    local ok=pcall(function()
      for _,root in ipairs(paths.roots) do
        local manifest=io.open(root.."plugins/ChiyoTeamAuto/manifest.json","rb")
        if manifest then manifest:close() paths.roots={root} paths.root=root return end
      end
      local profile=(os and os.getenv and os.getenv("USERPROFILE")) or CS.System.Environment.GetEnvironmentVariable("USERPROFILE")
      local dirs=CS.System.IO.Directory.GetDirectories(profile.."/Downloads","Cabbird*-runtime")
      local unique
      for i=0,dirs.Length-1 do
        local root=dirs[i].."/Cabbird/"
        local probe=io.open(root.."plugins/ChiyoTeamAuto/manifest.json","rb")
        if probe then
          probe:close()
          if unique then return end
          unique=root
        end
      end
      if unique then paths.roots={unique} paths.root=unique end
    end)
    if ok then return paths.open(name) end
  end
  return nil,"missing or unreadable file"
end
function paths.diagnostics()
  local f=paths.open("diagnostics.json")
  if not f then return false end
  local ok,raw=pcall(function() return f:read(4097) end)
  pcall(function() f:close() end)
  if not ok or type(raw)~="string" or #raw>4096 then return false end
  local valid,v=pcall(decode,raw)
  return valid and type(v)=="table" and v.dumpTables==true
end
local function readPlan()
  if not io or not io.open then error("io.open unavailable",0) end
  local file,why=paths.open("rotation_plan.json")
  if not file then return nil,why end
  local ok,text=pcall(function() return file:read(65537) end)
  pcall(function() file:close() end)
  if not ok or not text then error("empty or unreadable file",0) end
  if #text>65536 then error("file over 64 KiB",0) end
  text=text:gsub("^\239\187\191","")
  if utf8 and not utf8.len(text) then error("invalid UTF-8",0) end
  return validate(decode(text))
end
local slots = {E="Skill2",Z="Skill1",R="UltraSkill",Q="Q",A="Attack"}
local cfg, state, logs, now = {}, {phase=0}, {}, 0
local function option(k)
  if rotation.options[k]~=nil then return rotation.options[k] end
  return cfg[k]
end
local function log(event)
  if cfg.verbose then
    logs[#logs+1]=string.format("I%.3f +%.3f step=%s %s",now,now-(state.start or now),state.phase,event)
  end
end

local function optional(fn,...)
  local ok,v=pcall(fn,...)
  if ok then return v end
end

local function manager(name)
  return get(_G,name)
end

-- Schema 2 has a separate file and shares only the decoder, game APIs and safety gates.
local genericRunner={}
do
  local slots={PlayerJointStrikeSkill=true,Attack=true,Skill1=true,Skill2=true,UltraSkill=true,Q=true,EnterSkill=true,ExitSkill=true}
  local waits={lastHit=true,interrupt=true,cast=true,["end"]=true,full=true,timeline=true,continuous=true,pet=true}
  local function check(ok,reason)
    if not ok then error(reason,0) end
  end
  local function object(v)
    return type(v)=="table" and v~=null and getmetatable(v)==nil
  end
  local function integer(v)
    return type(v)=="number" and v>0 and v<=2147483647 and v%1==0
  end
  local function label(v)
    return type(v)=="string" and not v:find("%c")
  end
  local function validate(p)
    check(object(p) and p.schema==2,"expected schema 2")
    check(label(p.team) and p.team:find("%S"),"invalid team")
    for _,k in ipairs({"name","source"}) do check(p[k]==nil or label(p[k]),"invalid "..k) end
    check(p.loop==nil or type(p.loop)=="boolean","invalid loop")
    check(getmetatable(p.roster)==arrayTag and #p.roster>=1 and #p.roster<=4,"invalid roster")
    local allowed={}
    for _,id in ipairs(p.roster) do
      check(integer(id) and not allowed[id],"invalid or duplicate roster ID")
      allowed[id]=true
    end
    if p.options==nil then p.options={} end
    check(object(p.options),"invalid options")
    validateLocation(p.options)
    local function limit(k,default,lo,hi)
      local v=p.options[k]
      if v==nil then v=default end
      check(type(v)=="number" and v>-math.huge and v<math.huge,"invalid "..k)
      p.options[k]=math.max(lo,math.min(v,hi))
    end
    limit("stepTimeout",7,2,20)
    limit("switchForceAfter",1.2,0.4,5)
    check(getmetatable(p.actions)==arrayTag and #p.actions>=1 and #p.actions<=128,"invalid actions")
    if p.opener==nil then p.opener=setmetatable({},arrayTag) end
    check(getmetatable(p.opener)==arrayTag and #p.opener<=64,"invalid opener")
    local function action(i,a,parent)
      check(object(a),"invalid action")
      if parent then
        check(a.fallback==nil and a.when==nil,"nested fallback or condition")
        if a.hero==nil then a.hero=parent.hero end
      end
      if a.holdMs~=nil then
        check(type(a.holdMs)=="number" and a.holdMs>=0 and a.holdMs<math.huge,"invalid holdMs")
      end
      if a.timeout~=nil then
        check(type(a.timeout)=="number" and math.abs(a.timeout)<math.huge,"invalid timeout")
        a.timeout=math.max(0.5,math.min(12,a.timeout))
      end
      if a.when~=nil then
        check(object(a.when),"invalid when")
        for k,v in pairs(a.when) do
          if k=="buff" or k=="noBuff" or k=="buffMax" or k=="buffStacksMin" then check(integer(v),"invalid "..k)
          elseif k=="targetBuff" or k=="targetBuffStacksMin" then check(integer(v),"invalid "..k)
          elseif k=="targetBuffStacksMax" then check(v==0 or integer(v),"invalid "..k)
          elseif k=="marksMin" then
            check(object(v) and next(v)~=nil,"invalid marksMin")
            local marks={}
            for raw,n in pairs(v) do
              local id=tonumber(raw)
              check(integer(id) and integer(n) and not marks[id],"invalid mark ID or minimum")
              marks[id]=n
            end
            a.when.marksMin=marks
          elseif k=="gradeMin" or k=="gradeMax" then
            check(type(v)=="number" and v%1==0 and v>=0 and v<=6,"invalid "..k)
          elseif k=="buffStacksMax" then check(v==0 or integer(v),"invalid buffStacksMax")
          elseif k=="bossBroken" or k=="bossNotBroken" then check(type(v)=="boolean","invalid "..k)
          elseif k=="spMin" or k=="wpMax" then
            check(type(v)=="number" and v>=0 and v<math.huge and (k~="spMin" or v<=200),"invalid "..k)
          else error("unknown predicate "..k,0) end
        end
        check((a.when.gradeMin or 0)<=(a.when.gradeMax or 6),"invalid grade range")
        check(a.when.targetBuff or not (a.when.targetBuffStacksMin or a.when.targetBuffStacksMax),"missing targetBuff")
        check(a.when.buffStacksMax==nil or a.when.buffMax or a.when.buff,"buffStacksMax requires buffMax or buff")
        check(not a.when.buffStacksMin or a.when.buff,"buffStacksMin requires buff")
      end
      if a.fallback~=nil then action(i,a.fallback,a) end
      local prefix="action "..i.." invalid "
      check(object(a) and allowed[a.hero],prefix.."hero")
      if a.slot=="Kibo" or a.slot=="PetSkill" then a.slot="Q" end
      check(slots[a.slot],prefix.."slot")
      if a.skillIndex==nil then a.skillIndex=0 end
      check(a.skillIndex==0 or integer(a.skillIndex),prefix.."skillIndex")
      check(a.confirmSkillId==nil or integer(a.confirmSkillId),prefix.."confirmSkillId")
      check(a.commitFrame==nil or a.commitFrame==0 or integer(a.commitFrame),prefix.."commitFrame")
      for _,k in ipairs({"quickCharge","independentRepeat","requireExactSkillId"}) do
        check(a[k]==nil or type(a[k])=="boolean",prefix..k)
      end
      check(a.skillId==nil or integer(a.skillId),prefix.."skillId")
      check(a.code==nil or label(a.code),prefix.."code")
      if a.wait==nil then a.wait="timeline" end
      check(waits[a.wait],prefix.."wait")
      if a["repeat"]==nil then a["repeat"]=1 end
      check(integer(a["repeat"]) and a["repeat"]<=(a.slot=="Attack" and 5 or 4),prefix.."repeat")
      check(a.directSkill==nil or type(a.directSkill)=="boolean",prefix.."directSkill")
      check(not a.directSkill or a.skillId~=nil,prefix.."directSkill requires skillId")
    end
    for i,a in ipairs(p.opener) do action(i,a) end
    for i,a in ipairs(p.actions) do action(i,a) end
    return p
  end
  local function read(file,manifest)
    if not io or not io.open then return nil,"missing (io.open unavailable)" end
    local f=paths.open(file)
    if not f then return nil,"missing (not found or unreadable)" end
    local ok,text=pcall(function() return f:read(65537) end)
    pcall(function() f:close() end)
    check(ok and type(text)=="string","empty or unreadable")
    check(#text<=65536,"over 64 KiB")
    text=text:gsub("^\239\187\191","")
    check(not utf8 or utf8.len(text),"invalid UTF-8")
    local doc=decode(text)
    if manifest then return doc end
    return validate(doc)
  end
  local library,legacy,cold={},{},{}
  local function key(ids)
    local sorted={}
    for i,id in ipairs(ids) do sorted[i]=math.floor(id) end
    table.sort(sorted)
    return table.concat(sorted,",")
  end
  function genericRunner.openWorld(rotationPlan)
    local function allowed(plan)
      local o=plan and plan.options
      return o and (o.dungeonOnly==false or o.abyssOnly==false)
    end
    if allowed(rotationPlan) then return true end
    for _,plans in ipairs({library,legacy}) do
      for _,plan in pairs(plans) do if allowed(plan) then return true end end
    end
    return false
  end
  -- Fall back only for missing files. Never mask invalid packaged JSON.
  local function readPlanAsset(file,manifest)
    local doc=read("assets/plans/"..file,manifest)
    if doc then return doc end
    return read("plans/"..file,manifest)
  end
  function genericRunner.load()
    library,legacy,cold={},{},{}
    genericRunner.plan=nil
    local loaded,invalid=0,0
    local ok,m=pcall(readPlanAsset,"manifest.json",true)
    if ok and object(m) and m.schema==1 and getmetatable(m.plans)==arrayTag then
      local seen={}
      for _,file in ipairs(m.plans) do
        if type(file)=="string" and file:match("^[%w_%-][%w_%.%- ]*%.json$") and file~="manifest.json" then
          if not seen[file] then
            seen[file]=true
            local valid,p=pcall(readPlanAsset,file)
            if valid and p then
              local k=key(p.roster)
              if not library[k] then library[k]=p loaded=loaded+1 end
            else invalid=invalid+1 end
          end
        else invalid=invalid+1 end
      end
    elseif m then invalid=1 end
    local good,p,status=pcall(read,"generic_rotation_plan.json")
    if not good then status="invalid ("..tostring(p):gsub("%c"," "):sub(1,160)..")"
    elseif p then
      local k=key(p.roster)
      if not library[k] then legacy[k]=p end
      status=string.format("loaded name=%s team=%s actions=%d",(p.name or "unnamed"):sub(1,96),p.team:sub(1,96),#p.actions)
    end
    local summary="IGenericPlan: library="..loaded.." invalid="..invalid
    if not good or p then summary=summary.." "..status end
    logs[#logs+1]=summary
  end
  local function roster(map)
    local ids={}
    for id in pairs(map or {}) do if integer(id) then ids[#ids+1]=math.floor(id) end end
    table.sort(ids)
    return ids,table.concat(ids,",")
  end
  function genericRunner.matches(map)
    local _,k=roster(map)
    return library[k] or legacy[k] or cold[k]
  end
  local function autoSynthesizePlan(ids,k,live,controlled)
    local carry,best
    local owned={}
    local all=optional(function() return _G.L_HeroStore:getAllHero() end)
    if type(all)=="table" then
      for _,h in pairs(all) do
        local id=optional(function() return h.configId end)
        if id then owned[id]=h end
      end
    end
    local function stat(d,h,attr,field)
      local v=optional(function() return _G.C_AttributeManager:GetAttValueByHeroGuid(h.guid,attr) end)
        or optional(function() return d.aliveProperty[field] end)
      return tonumber(v)
    end
    for _,id in ipairs(ids) do
      local d=live[id]
      local h=owned[id] or optional(function() return _G.L_HeroStore:getHeroByConfigId(id) end)
      local hp=optional(function() return tonumber(d.aliveProperty.hp) end)
      if not hp or hp>0 then
        local atk=stat(d,h,1,"atk") or stat(d,h,1,"attack")
        local mastery=stat(d,h,229,"mastery") or 0
        local level=optional(function() return tonumber(h.lv) end) or optional(function() return tonumber(d.level) end) or 0
        local score=atk and atk>0 and atk*(1+mastery/1000) or level-10000
        if not best or score>best or (score==best and id==controlled) then carry,best=id,score end
      end
    end
    if not carry then return end
    local actions,supports=setmetatable({},arrayTag),{}
    local function add(id,slot,wait,timeout,n)
      actions[#actions+1]={hero=id,slot=slot,code=slot,wait=wait,timeout=timeout,["repeat"]=n,
        when=slot=="UltraSkill" and {spMin=100} or nil}
    end
    for _,id in ipairs(ids) do
      if id~=carry then
        supports[#supports+1]=id
        add(id,"Skill2","lastHit",3.5)
        add(id,"UltraSkill","end",5)
        add(id,"Q","pet",2)
      end
    end
    local heavy=optional(function()
      return live[carry].skillProperty:GetSkillBySlot(number(BigWorld.ESkillSlotType.Skill1)).id
    end)
    if not integer(heavy) then
      local skills=optional(function() return _G.L_GameTpl:getHeroTpl():getTplById(carry).skillSystem end)
      if type(skills)=="table" then
        for _,sid in ipairs(skills) do if integer(sid) and sid%100==10 then heavy=sid break end end
      end
    end
    if integer(heavy) and heavy%100==10 then add(carry,"Skill1","end",3) end
    add(carry,"Skill2","timeline",3.5)
    add(carry,"UltraSkill","end",5.5)
    add(carry,"Attack","continuous",4.5,4)
    add(carry,"Skill2","timeline",3.5)
    add(carry,"Attack","continuous",4,3)
    local plan=validate({schema=2,team=k,name="AutoColdStart_"..k,loop=true,
      roster=setmetatable(ids,arrayTag),actions=actions,
      options={abyssOnly=true,bossOnly=false,stepTimeout=6,switchForceAfter=1.2}})
    plan.carry=carry
    cold[k]=plan
    logs[#logs+1]="Igeneric auto-synthesized plan "..plan.name.." carry="..carry.." supports="..table.concat(supports,",")
    return plan
  end
  function genericRunner.route(map,abyss,controlled,getLive)
    local ids,k=roster(map)
    local plan=library[k]
    local team2=not plan and k==defaults.rosterKey
    if not team2 and not plan then
      plan=legacy[k]
      if not plan and cfg.enabled and abyss==true and #ids>=1 and #ids<=4 and map[controlled] then
        plan=cold[k] or autoSynthesizePlan(ids,k,getLive(),controlled)
      end
    end
    if genericRunner.currentKey~=k or genericRunner.plan~=plan then
      state={phase=0}
      genericRunner.currentKey=k
    end
    genericRunner.plan=plan
    return team2
  end

end


local abyssField
local formationCache={}
-- The dungeon type alone cannot distinguish solo material runs from co-op.
-- Compare owners first; entity IDs survive different xLua wrappers of the same hero.
local function field(o,k)
  if o then return optional(readProp,o,k) end
end
local coop={}
function coop.snapshot(heroes,active)
  local own={}
  local complete=type(heroes)=="table"
  local identities=complete
  local found=false
  if complete then
    for _,h in pairs(heroes) do
      local e=field(h,"entity")
      local d=field(e,"data") or field(h,"data")
      local id=number(field(d,"entityId"))
      if d then own[d]=true else identities=false end
      if e then own[e]=true end
      own[h]=true
      if id and id>0 then own[id]=true else complete=false end
      if d==active or (id and id>0 and id==number(field(active,"entityId"))) then found=true end
    end
  end
  coop.own,coop.complete,coop.identities=own,complete and found,identities and found
end

function coop.observe(h,e,active)
  local d=field(e,"data")
  if not d or d==active then return end
  local me,other=number(field(active,"playerId")),number(field(d,"playerId"))
  if me and me>0 and other and other>0 then
    if me==other then return end
  else
    local id=number(field(d,"entityId"))
    if not coop.own or coop.own[h] or coop.own[e] or coop.own[d] or coop.own[id] then return end
    -- Recheck a roster miss during a swap before latching for the whole dungeon.
    coop.snapshot(optional(function() return _G.L_PlayerManager:getAllHeroCsEntity() end),active)
    if coop.own[h] or coop.own[e] or coop.own[d] or coop.own[id] then return end
    if not (coop.complete and id and id>0) then
      -- Only use reference membership when stable Lua table identities are available.
      if not coop.identities or type(d)~="table" then return end
    end
  end
  coop.locked=true
  logs[#logs+1]="Icoop safety lock active: disabled quickCharge and forceSwitch"
end

local function formation(abyss,activeData)
  local fm,pm=manager("L_FormationManager"),manager("L_PlayerManager")
  if not fm or not pm then coop.own=nil return {}, "fm="..type(fm).." pm="..type(pm) end
  local heroes=invoke(pm,"getAllHeroCsEntity")
  coop.snapshot(heroes,activeData)
  local controlled=number(activeData and activeData.configId)
  local live,keys,guids,liveIds={},{},{},{}
  if type(heroes)=="table" then
    for guid,h in pairs(heroes) do
      local key=tostring(guid)
      live[key]=h
      guids[key]=guid
      local id=number(optional(function() return h.entity.data.configId end) or optional(function() return h.data.configId end))
      if id then liveIds[id]=true end
      keys[#keys+1]=key..":"..type(h)
    end
  end
  local store,world
  local function lookup(guid)
    if guid==nil or tostring(guid)=="0" then return nil,"empty" end
    local key=tostring(guid)
    local h=live[key]
    local snap
    if not h and abyss==true then
      store=store or optional(function()
        local mgr=CS.Lens.Gameplay.Modules.Azur.AzurWorld.abyssMgr
        local flags=CS.System.Enum.ToObject(typeof(CS.System.Reflection.BindingFlags),52)
        if not abyssField then abyssField=mgr:GetType():GetField("m_abyssStore",flags) end
        return abyssField:GetValue(mgr)
      end)
      snap=optional(function() return store:GetDungeonSnapshotHeroGuid(guid) end)
      if snap and tostring(snap)~="0" then key=tostring(snap) h=live[key] end
    end
    local function positive(v)
      local n=tonumber(v)
      if n and n>0 then return n end
    end
    local id
    if h then
      id=positive(optional(function() return h.entity.data.configId end))
        or positive(optional(function() return h.data.configId end))
      if not id then
        local eid=optional(function() return h.entity.data.entityId end)
          or optional(function() return h.data.entityId end) or optional(function() return h.entityId end)
        if eid and tostring(eid)~="0" then
          if not world then
            world={}
            each(BigWorld.EntityManager.GetAllEntities(),function(_,ent)
              local d=optional(function() return ent.entity.data end)
              if d and d.entityId then world[tostring(d.entityId)]=positive(d.configId) end
            end)
          end
          id=world[tostring(eid)]
        end
      end
    end
    if id then return id,tostring(id),key end
    local hero=optional(function() return _G.L_HeroStore:getHero(guid) end)
    id=positive(optional(function() return hero.configId end))
      or positive(optional(function() return hero.conf_id end))
    return id,string.format("%s(guid=%s snap=%s match=%s h=%s store=%s)",
      tostring(id or "?"),tostring(guid),tostring(snap),h and key or "-",type(h),type(hero)),h and key or nil
  end
  local t=optional(function() return fm:getCurFormationType() end) or 1
  local idx=optional(function() return fm:getUsingTeamIndex(t) end) or 1
  local best,score,diagnostic=nil,-1,nil
  local memo={}
  local function resolve(pos,direct,ft,ix)
    if type(pos)~="table" then return end
    local team,map,values,seen={},{},{},{}
    local matched,unresolved=0,false
    for i=1,(pos[4] and 4 or 3) do
      local entry=pos[i]
      local guid=type(entry)=="table" and entry.hero_guid or entry
      if not direct and type(entry)=="userdata" then guid=optional(function() return entry.hero_guid end) or entry end
      local key=tostring(guid)
      if not memo[key] then memo[key]={lookup(guid)} end
      local id,detail,match=table.unpack(memo[key],1,3)
      values[i]=detail
      if match and not id then unresolved=true end
      if match and not seen[match] then matched=matched+1 seen[match]=true end
      -- A store row can fill missing metadata only for a verified live GUID in Abyss.
      if id and not map[id] and (abyss~=true or match) then
        map[id]={id=id,slot=i-1}
        if i<=3 then team[id==112001 and 1 or id==104001 and 3 or 2]=map[id] end
      end
    end
    local desc=string.format("source=%s ft=%s idx=%s abyss=%s live=%d matchedLive=%d ids=%s keys=%s",
      direct and "formation" or "all",tostring(ft),tostring(ix),tostring(abyss),#keys,matched,
      table.concat(values,","),table.concat(keys,","))
    diagnostic=diagnostic or desc
    if unresolved or not map[controlled] or (#keys>0 and matched==0) then return end
    for id in pairs(liveIds) do if not map[id] then return end end
    local rank=matched*2+((team[1] and team[2] and team[3] or genericRunner.matches(map)) and 1 or 0)
    if rank>score then best,score={team,desc,map,ft,ix},rank end
  end
  local function direct(ft,ix)
    resolve(optional(function() return fm:getFormationPosData(ft,ix) end),true,ft,ix)
  end
  resolve(optional(function() return fm:getAllPosData(t,idx) end),false,t,idx)
  direct(t,idx)
  if abyss==true and #keys>0 and score<#keys*2 then
    table.sort(keys)
    local sig=table.concat(keys,",")..":"..tostring(t)..":"..tostring(idx)
    local c=formationCache
    if c.sig==sig and c.ft then direct(c.ft,c.ix) end
    if score<#keys*2 and (c.sig~=sig or c.ft or now>=c.retry) then
      for ft=0,12 do
        for ix=1,4 do
          local kind=ft==0 and t or ft
          if kind~=t or ix~=idx then direct(kind,ix) end
          if score>=#keys*2 then break end
        end
        if score>=#keys*2 then break end
      end
      formationCache={sig=sig,retry=now+1}
      if best and score>=#keys*2 then formationCache.ft,formationCache.ix=best[4],best[5] end
    end
    if score<#keys*2 then
      for _,name in ipairs({"getHeroPosIndex","getPosIndexByHeroGuid"}) do
        local slots,base={},1
        for key,guid in pairs(guids) do
          local n=optional(function() return fm[name](fm,guid) end)
          if type(n)~="number" or n%1~=0 or n<0 or n>#keys or slots[n] then slots=nil break end
          slots[n]=guid
          if n==0 then base=0 end
        end
        if slots then
          local pos={}
          for i=1,#keys do pos[i]=slots[i-1+base] end
          resolve(pos,true,name,base)
        end
      end
    end
  elseif abyss~=true and not best and t~=1 then
    direct(1,optional(function() return fm:getUsingTeamIndex(1) end) or 1)
  end
  if best then return best[1],best[2],best[3] end
  return {},diagnostic or "no verified formation",{}
end

local wp,broken,targetId,pinned,bossData,activeData
local cache={}
local function lockId(data) return data.lockTarget.entity.data.entityId end
local function distanceTo(h,p)
  local q=worldPosition(h)
  if q then return math.sqrt((q[1]-p[1])^2+(q[2]-p[2])^2+(q[3]-p[3])^2) end
  return math.huge
end
local function liveTarget(h,camp)
  if not h then return end
  local ok,valid=pcall(callMethod,h,"IsValid")
  if not ok or not valid then return nil,ok and valid==false end
  local d=get(get(h,"entity"),"data")
  if d and number(get(d,"campType"))~=camp and (number(get(get(d,"aliveProperty"),"hp")) or 0)>0 then return d end
end
local function nearest(handle,data,generic)
  local lock=optional(lockId,data)
  local p=worldPosition(handle)
  local camp=number(data.campType)
  local best,target=math.huge,nil
  local scan=cache.scan
  if p and camp and scan and scan.lock==lock and scan.camp==camp and scan.generic==generic
      and now>=scan.at and now-scan.at<0.15 and (not pinned or pinned==scan.id) then
    target,scan.invalid=liveTarget(scan.handle,camp)
    if target and get(target,"entityId")==scan.id and
        (scan.closest==scan.handle or liveTarget(scan.closest,camp)) then
      -- Retain nearest distance even when the pinned target is farther away.
      best=distanceTo(scan.closest,p)
    end
  end
  if best==math.huge then
    local candidate,locked,tracked,closest
    local monsters,hostile,alive=0,0,0
    if p and camp then
      each(BigWorld.EntityManager.GetAllEntities(),function(_,h)
        local e=get(h,"entity")
        local kind=get(e,"className")
        if kind=="HeroEntity" and coop.enabled and not coop.locked then coop.observe(h,e,data) end
        if kind~="MonsterEntity" then return end
        monsters=monsters+1
        if scan and h==scan.handle and scan.invalid then return end
        local d=get(e,"data")
        local other=number(get(d,"campType"))
        if not other or other==camp then return end
        hostile=hostile+1
        if (number(get(get(d,"aliveProperty"),"hp")) or 0)<=0 then return end
        alive=alive+1
        candidate=h
        local eid=get(d,"entityId")
        if eid and eid==lock then locked=h end
        if eid and eid==pinned then tracked=h end
        local distance=distanceTo(h,p)
        if distance<best then best,closest=distance,h end
      end)
    end
    local selected
    if generic then selected=tracked or locked or closest
    elseif pinned then selected=tracked else selected=locked or (alive==1 and candidate or nil) end
    target=get(get(selected,"entity"),"data")
    scan={at=now,handle=selected,closest=closest,id=get(target,"entityId"),lock=lock,camp=camp,generic=generic,
      meta=string.format("camp=%s pos=%s monsters=%d hostile=%d alive=%d",tostring(camp),tostring(p~=nil),monsters,hostile,alive)}
    cache.scan=scan
  end
  bossData=target
  if target then
    targetId=scan.id
    local prop=get(target,"aliveProperty")
    wp=tonumber((optional(readProp,prop,"weaknessPoint")))
    local preBreak=tonumber((optional(readProp,prop,"preBreakThreshold")))
    local weak=optional(readProp,target,"IsWeaknessPointBreak")
    local combo=optional(readProp,target,"IsInBreakCombineState")
    if type(wp)=="number" and type(preBreak)=="number" and preBreak>0 then
      if wp<=0 then genericRunner.wpRecovering=true
      elseif wp>preBreak then genericRunner.wpRecovering=false end
    end
    local preReady=type(wp)=="number" and wp>0 and type(preBreak)=="number" and preBreak>0
      and wp<=preBreak and not genericRunner.wpRecovering
    genericRunner.preBreak=preBreak
    genericRunner.breakCombine=combo==true or preReady
    if not genericRunner.breakCombine then genericRunner.jointTarget,genericRunner.jointTries,genericRunner.jointAt=nil,0,0 end
    broken=weak
  end
  return best,scan.meta
end

local function remaining()
  return pinned and targetId==pinned and type(wp)=="number" and wp>0 and wp<math.huge and broken~=true
end

local function isBroken()
  return broken==true or (type(wp)=="number" and wp<=0)
end

local maxWp
local function observeBreak(s)
  if isBroken() then s.sawBreak=true end
  if type(wp)=="number" and wp>=0 and wp<math.huge then
    s.minWp=math.min(s.minWp or wp,wp)
    if wp-s.minWp>1000 then s.sawBreak=true end
  end
  if not remaining() then
    s.regenWp,s.regenStableAt=nil,nil
  elseif s.sawBreak and (not s.regenWp or wp>s.regenWp+1) then
    s.regenWp,s.regenStableAt=wp,now
  end
end

local function eCooling(d)
  local cd=optional(function()
    return d.skillProperty:GetSkillBySlot(number(BigWorld.ESkillSlotType.Skill2)).coolDown
  end)
  return invoke(cd,"InCD")==true or invoke(cd,"Ready")==false
end

-- Transition-only reads. Missing samples must not be interpreted as zero.
local function sample(v)
  if type(v)=="number" and v>-math.huge and v<math.huge then return string.format("%.6g",v) end
  return "?"
end
local function liveHeroes()
  local byId={}
  local all=optional(function() return _G.L_PlayerManager:getAllHeroCsEntity() end)
  if type(all)=="table" then
    for _,h in pairs(all) do
      local d=field(field(h,"entity"),"data") or field(h,"data")
      local id=field(d,"configId")
      if id then byId[id]=d end
    end
  end
  local id=field(activeData,"configId")
  if id then byId[id]=activeData end
  return byId
end
local function telemetry()
  local team=liveHeroes()
  local function sp(id)
    local d=team[id]
    return sample(field(field(d,"aliveProperty"),"sp") or field(field(d,"skillProperty"),"sp"))
  end
  local function cd(slot)
    local sk=optional(function() return activeData.skillProperty:GetSkillBySlot(slot) end)
    return sample(optional(function() return chiyo0.fpNumber(sk.coolDown.coolTime) end))
  end
  -- Optional elapsed-time probes only. Unity Time is not a stage clock.
  local stage=optional(function() return CS.Lens.Gameplay.Modules.Azur.AzurWorld.abyssMgr.elapsedTime end)
  local source="abyssMgr.elapsedTime"
  if type(stage)~="number" then
    stage=optional(function() return BigWorld.BattleManager.battleTime end)
    source="BattleManager.battleTime"
  end
  local alive=field(activeData,"aliveProperty")
  local atk=field(alive,"atk") or field(alive,"attack") or field(alive,"atkFinal")
  local slots=field(BigWorld,"ESkillSlotType")
  return string.format(" stageT=%s stageSource=%s sp=%s,%s,%s cd=%s,%s,%s bossHp=%s atk=%s",
    sample(stage),type(stage)=="number" and source or "?",sp(112001),sp(108002),sp(104001),
    cd(number(field(slots,"Skill2"))),cd(number(field(slots,"UltraSkill"))),cd(5),
    sample(field(field(bossData,"aliveProperty"),"hp")),sample(atk))
end

local dumped=false
local function json(v)
  if type(v)=="table" then
    local out={}
    for k,x in pairs(v) do out[#out+1]=json(tostring(k))..":"..json(x) end
    return "{"..table.concat(out,",").."}"
  end
  if type(v)=="boolean" then return tostring(v) end
  if type(v)=="number" then return v>-math.huge and v<math.huge and tostring(v) or "null" end
  return '"'..tostring(v):gsub('[%z\1-\31\\"]',function(c) return string.format("\\u%04x",c:byte()) end)..'"'
end
local function copyFields(out,obj,keys)
  if not obj then return end
  for k in keys:gmatch("%S+") do
    local v=field(obj,k)
    if type(v)=="number" or type(v)=="string" or type(v)=="boolean" then out[k]=v end
  end
end
local function dumpTables()
  local report={skills={},buffs={},boss={entityId=targetId}}
  local bossKeys="configId hp maxHp maxWeaknessPoint weaknessPoint breakDuration damageTakenMultiplier"
  copyFields(report.boss,bossData,bossKeys)
  copyFields(report.boss,field(bossData,"aliveProperty"),bossKeys)
  local api=field(BigWorld,"SkillConfigManager")
  local tpl=field(_G,"L_GameTpl")
  local skillTpl=optional(function() return tpl:getSkillTpl() end)
  local buffTpl=optional(function() return tpl:getBuffTpl() end)
  local keys="name skillName coolDown coolTime cd spCost costSp spGain gainSp weaknessPoint weaknessDamage breakValue multiplier damageRatio"
  local function skill(id)
    if report.skills[id] then return end
    local row=optional(function() return api.GetById(id) end)
    local valid=row and field(row,"isValidConfig")~=false
    local entry={available=not not valid}
    local t=optional(function() return skillTpl:getTplById(id) end)
    if t then entry.available=true copyFields(entry,t,keys) end
    if valid then copyFields(entry,row,keys) end
    report.skills[id]=entry
    return entry
  end
  local team=liveHeroes()
  for _,hero in ipairs({104001,112001,108002}) do
    local d=team[hero]
    for _,slot in ipairs({"Skill1","Skill2","UltraSkill","Attack","Q"}) do
      local sk=optional(function()
        return d.skillProperty:GetSkillBySlot(slot=="Q" and 5 or number(BigWorld.ESkillSlotType[slot]))
      end)
      local id=field(sk,"id")
      if type(id)=="number" and id>0 then
        local entry=skill(id) or report.skills[id]
        entry.slot=slot
        entry.live={}
        copyFields(entry.live,sk,keys)
        copyFields(entry.live,field(sk,"coolDown"),"coolTime maxCoolTime chargeMaxCount")
      end
    end
    for _,suffix in ipairs({1,2,3,4,5,10,12,13,14,15,16,21}) do skill(hero*100+suffix) end
  end
  skill(11200141)
  skill(1040010113)
  local read=optional(function()
    local mm=CS.Azur.Core.MMap
    return xlua.get_generic_method(mm.ConfigObject,"TryReadAs")(mm.ConfigTBuffElementParams)
  end)
  for _,id in ipairs({108002108,108002111,108002157,112001287,500260014,104001132,104001298,104001569,17002000,17002200}) do
    local raw=optional(function() return api.GetElement(id) end)
    local row=optional(function() if raw and raw.isValid~=false then return read(raw) end end)
    local t=optional(function() return buffTpl:getTplById(id) end)
    local entry={available=not not (row or t)}
    for _,obj in pairs({t,row}) do
      copyFields(entry,obj,"name elementName describe duration time maxCount frequency combineNumber value")
      local params=optional(function()
        local it=obj.baseIntParams:GetEnumerator()
        local values={}
        for i=1,32 do
          if not it:MoveNext() then break end
          if type(it.Current)=="number" then values[i]=it.Current end
        end
        return values
      end)
      if params then entry.baseIntParams=params end
    end
    report.buffs[id]=entry
  end
  local path=paths.root.."logs/chiyo_game_tables.json"
  local payload=json(report)
  local file=optional(function() return io.open(path,"wb") end)
  if file then
    local written=optional(function() return file:write(payload) end)
    local closed=optional(function() return file:close() end)
    if written and closed then logs[#logs+1]="ITableDump: saved chiyo_game_tables.json" return end
  end
  logs[#logs+1]="ITableDump: boss="..json(report.boss)
  for _,group in ipairs({"skills","buffs"}) do
    for id,row in pairs(report[group]) do
      if row.available or row.live or group=="buffs" then
        logs[#logs+1]="ITableDump: "..group.." id="..id.." data="..json(row)
      end
    end
  end
end

local function transition(n,reason)
  if n==1 then pinned=pinned or targetId end
  if n==0 or n=="D" then pinned=nil end
  if paths.enabled and state.phase==0 and n==1 and not dumped then
    dumped=true
    if not pcall(dumpTables) then logs[#logs+1]="ITableDump: unavailable" end
  end
  local meta=cfg.verbose and optional(telemetry)
  log(reason.." -> "..n.." wp="..tostring(wp or "?").." broken="..tostring(broken).." target="..tostring(targetId)..(meta or ""))
  state={phase=n,start=n==1 and now or state.start,entered=now,index=1,readyAt=now}
end

local function advance(reason,delay)
  local s=state
  log(s.action.." "..reason)
  s.waitQ,s.waitE=nil,nil
  s.index=s.index+1
  s.pending=nil
  s.readyAt=now+(delay or 0)
end

local lastBlock
local function blocked(reason,details)
  if state.phase~=0 then transition(0,"reset") end
  if lastBlock~=reason then
    logs[#logs+1]="Iidle "..reason.." "..details.." fault="..tostring(fault)
    lastBlock=reason
  end
end

local function peek(object, name, call)
  if object == nil then return nil end
  local ok, value = pcall(function() if call then return object[name](object) end return object[name] end)
  if ok then return value end
  return nil
end

local function stepKind(b)
  return peek(peek(b, "GetType", true), "Name")
end

local opened=false
local function readTimeline(player)
  if not opened then
    opened=true
    for _,name in ipairs({"InjectToTargetBehaviorV2","InjectToTargetKeyFrameBehavior",
      "InjectToTargetElementBehavior","CreateBulletBehavior","EventBridgeBehavior"}) do
      pcall(function() xlua.private_accessible(BigWorld[name]) end)
    end
  end
  local steps=peek(player,"GetSkillPlayer",true)
  if not steps then return end
  local last,interrupt,continuous
  local it=steps:GetEnumerator()
  while it:MoveNext() do
    local b=peek(it.Current,"Value")
    local kind=stepKind(b) or ""
    local start,finish=peek(b,"startFrame"),peek(b,"endFrame")
    if type(start)=="number" and start>=0 and start<math.huge then
      if kind:find("InjectToTarget") or kind:find("CreateBullet") or kind:find("IndependentSkill") then
        if type(finish)~="number" or finish<start or not (finish<math.huge) then finish=start end
        last=math.max(last or 0,finish)
      elseif kind=="EventBridgeBehavior" then
        local t=tostring(peek(b,"m_type"))
        if t:find("^InterruptSkill") then interrupt=math.min(interrupt or start,start) end
        if t:find("^ContinuousAttack") and (not continuous or start<continuous.from) then
          continuous={from=start,skillId=number(peek(b,"m_skillId")),skillIndex=number(peek(b,"m_skillIndex"))}
        end
      end
    end
  end
  return {last=last,interrupt=interrupt,continuous=continuous}
end

local function motion(d,cur)
  local skill=optional(function() return d.skillProperty:GetSkill(cur,false) end)
  local player=peek(skill,"skillPlayer")
  local frame=peek(peek(player,"subSkillPlayer"),"GetCurrentFrame",true)
  return player,peek(player,"currentSubSkillIndex"),frame or d.skillSyncInfo.curFrame
end

local function petConfirmed(d,cur,req)
  if req.id and cur==req.id then return true end
  local cd=optional(function() return d.skillProperty:GetSkillBySlot(5).coolDown end)
  local cool=chiyo0.fpNumber(get(cd,"coolTime"))
  return invoke(cd,"InCD")==true or
    (cool and req.base and cool>=0 and math.abs(cool-req.base)>0.01)
end

local function burstPet(s,d,cur,empty)
  if s.petDone then return false end
  local req=s.pet
  if not req then
    if cur>0 or not empty then return true end
    s.petDone=true
    local id,why,_,cd=chiyo0.skillReady(d,"Q")
    if why~="ready" then log("Q skip "..why) return false end
    local base=chiyo0.fpNumber(get(cd,"coolTime"))
    local ok,result=pcall(function() return manager("L_PlayerManager"):firePetSkill() end)
    if not ok or result==false then log("Q rejected "..tostring(result)) return false end
    s.petDone=false
    s.pet={id=id or 10400116,sent=now,base=base}
    log("Q submit id="..s.pet.id)
    return true
  end
  if not req.started then
    if petConfirmed(d,cur,req) then
      req.started=now
      log("Q confirmed id="..req.id)
    elseif now-req.sent<0.25 then return true
    else log("Q confirm timeout") end
  end
  if req.started and now-req.started<4/60 then return true end
  s.petDone=true
  return false
end

do
  local function liveSkill(d,slot)
    return optional(function()
      return d.skillProperty:GetSkillBySlot(slot=="Q" and 5 or number(BigWorld.ESkillSlotType[slot]))
    end)
  end

  local function selectStep(index,rep,previous)
    local p=genericRunner.plan
    local stage=previous.stage or (#p.opener>0 and "opener" or "loop")
    if stage=="opener" and index>#p.opener then
      stage,index="loop",1
      log("generic opener complete -> loop")
    end
    if index>#p.actions and stage=="loop" then
      if p.loop==false then
        transition("D","generic complete")
        state.generic=true
        return
      end
      index=1
      log("generic loop -> 1")
    end
    local a=rep>1 and previous.action or (stage=="opener" and p.opener or p.actions)[index]
    local prior=rep>1 and previous.pending
    state={previousId=prior and prior.confirmedId,previousStart=prior and prior.started,
      phase="G",stage=stage,action=a,generic=true,index=index,rep=rep,entered=now,readyAt=now,
      idleFailures=previous.idleFailures or 0,failedHp=previous.failedHp,start=previous.start or now,control=previous.control==true and previous.owner==a.hero,owner=a.hero}
  end

  local function endCap(t)
    return math.max(5.8,(math.max(t and t.last or 0,t and t.interrupt or 0)+20)/60)
  end

  local function window(a,t)
    t=t or {}
    local last=type(t.last)=="number" and t.last or nil
    local interrupt=type(t.interrupt)=="number" and t.interrupt>0 and t.interrupt or nil
    local frame=last and math.max(10,last+2)
    local edge=last
    if a.wait=="interrupt" then
      frame=interrupt or (last and last+2)
      edge=interrupt or last
    end
    -- Absent hit/interrupt events provide no frame goal. Bound the wait even if frames freeze.
    if not edge and a.slot~="UltraSkill" then return 0.85,30 end
    local cap=a.slot=="UltraSkill" and endCap(t) or math.max(2.5,((edge or 0)+20)/60)
    return cap,frame
  end

  local function cooling(cd)
    if not cd then return false end
    local charges=number(get(cd,"currentChargeCount")) or number(get(cd,"chargeCount")) or 0
    if charges>0 then return optional(function() return cd:Ready() end)==false end
    return optional(function() return cd:InCD() end)==true or optional(function() return cd:Ready() end)==false
  end

  -- Cache only numbers. Live tracks can omit late bullet/own-element events.
  local frameCache={}
  local function genericTimeline(player,id,sub)
    local t=optional(function() return readTimeline(player) end) or {}
    if type(sub)~="number" or sub<0 then return t end
    local key=id.."#"..sub
    local info=frameCache[key]
    if not info then
      info={}
      frameCache[key]=info
      optional(function()
        local cfg=BigWorld.SkillConfigManager.GetById(id)
        if not cfg or cfg.isValidConfig==false then return end
        local it=cfg.skillPlayers:GetEnumerator()
        for i=0,sub do if not it:MoveNext() then return end end
        local p=it.Current
        local frames=p.frameCountDict:GetEnumerator()
        while frames:MoveNext() do
          local r=frames.Current
          if r.key==0 and r.frameCount>0 then info.total=r.frameCount break end
        end
        local mm=CS.Azur.Core.MMap
        local read=xlua.get_generic_method(mm.ConfigObject,"TryReadAs")
        local function walk(items,visit)
          local iter=items:GetEnumerator()
          for i=1,256 do
            if not iter:MoveNext() then return end
            optional(function() visit(iter.Current) end)
          end
        end
        walk(p.skillTrackDatas,function(tid)
          local track=read(mm.ConfigBehaviorlineTrackControlData)(mm.ConfigUObjectTable.GetConfigObject(tid))
          walk(track.behaviorlineControl,function(line)
            walk(line.behaviorList,function(bid)
              local raw=mm.ConfigUObjectTable.GetConfigObject(bid)
              local name=tostring(raw.runtimeType)
              local kind=name:match("([%w_]+):") or name
              if kind=="ConfigEventBridgeBehaviorData" then
                local b=read(mm[kind])(raw)
                if tostring(b.bridge):find("^Charging") then
                  local stage={from=b.startFrame,stop=b.startFrame+b.frameCount,id=b.skillId,index=b.skillIndex}
                  if not info.first or stage.from<info.first.from then info.first=stage end
                  if not info.final or stage.from>info.final.from then info.final=stage end
                end
              elseif kind=="ConfigLoopBehaviorData" then
                info.loop=math.min(info.loop or math.huge,read(mm[kind])(raw).startFrame)
              elseif kind:find("InjectToTarget") or kind:find("InjectToOwn") or kind:find("CreateBullet") or kind:find("IndependentSkill") then
                local b=read(mm[kind])(raw)
                if kind:find("InjectToTarget") then info.hit=math.min(info.hit or math.huge,b.startFrame) end
                info.last=math.max(info.last or 0,b.startFrame+b.frameCount)
              end
            end)
          end)
        end)
      end)
    end
    if info.last then t.last=math.max(t.last or 0,info.last) end
    t.total=info.total
    return t
  end

  -- Advance only a verified multi-stage charge, stopping before its first hit.
  local function assistCharge(req,a,d,cur)
    if req.assisted or cur~=req.id then return end
    local player,sub=motion(d,cur)
    if not player or sub~=req.index then return end
    req.assisted=true
    optional(function()
      genericTimeline(player,cur,sub)
      local info=frameCache[cur.."#"..sub]
      local first,final=info.first,info.final
      if not final or (first.id==final.id and first.index==final.index)
        or (final.id==cur and final.index==sub) or (info.hit and info.hit<final.stop)
        or (a.confirmSkillId and final.id~=a.confirmSkillId) then return end
      local stop=info.loop or final.stop
      if stop<final.from or stop>final.stop then return end
      local frame=player.subSkillPlayer:GetCurrentFrame()
      for i=1,math.min(360,2*(stop-frame)+4) do
        if frame>=stop or d.skillSyncInfo.curSkillId~=cur or player.currentSubSkillIndex~=sub then break end
        player:Update(1/60)
        if player.currentSubSkillIndex~=sub or d.skillSyncInfo.curSkillId~=cur then break end
        local nextFrame=player.subSkillPlayer:GetCurrentFrame()
        if nextFrame<=frame then break end
        frame=nextFrame
      end
    end)
  end

  local function bridgeFrame(t)
    if t.continuous then return math.max(t.continuous.from,t.last and t.last+1 or 0) end
    if t.last then return t.last+2 end
  end

  local function normalCap(a,t)
    if not t.last and not t.total then return math.min(a.timeout or 2.2,2.2) end
    local last=t.last or 0
    return math.min(a.timeout or 4.5,math.max(2.5,(t.total or last+60)/60))
  end

  local retrySlots={Attack=true,Skill1=true,Skill2=true,UltraSkill=true}
  local function rubyAttack(a)
    return a and a.slot=="Attack" and a.hero==103002 and a.skillId==10300201
      and not a.directSkill and not a.requireExactSkillId
  end

  local function retryCast(s,a,req,d,cur)
    if not retrySlots[a.slot] or cur==req.id or req.retries>=4 or now-req.lastTry<0.12 then return end
    local sync=d.skillSyncInfo
    if not isQueueReady(cur,sync.nextSkillId) or sync.curSkillId~=cur then return end
    local slotId,why,release=chiyo0.skillReady(d,a.slot)
    if why~="ready" then return end
    if rubyAttack(a) then
      -- Queue acceptance is not a start. Re-read the slot after interruption;
      -- try the chain starter once if an idle continuation still hasn't started.
      if cur>0 or release==false or not slotId or slotId<10300201 or slotId>10300204 then return end
      if slotId~=req.id and not req.restarted then
        req.id,req.index=slotId,0
      elseif not req.restarted then
        req.id,req.index,req.restarted=a.skillId,0,true
      else
        return
      end
      req.previous=nil
      log(s.label.." recover idle Attack live="..slotId.." retryId="..req.id)
    end
    if a.slot=="UltraSkill" then
      local sp=field(field(d,"aliveProperty"),"sp") or field(field(d,"skillProperty"),"sp")
      if type(sp)=="number" and sp<99.5 then return end
    end
    local handle,live=controlledHero()
    if not live or number(live.configId)~=a.hero or number(d.configId)~=a.hero then return end
    req.lastTry,req.retries=now,req.retries+1
    local ok,result=pcall(function() return BigWorld.SkillUtility.CastNextSkill(handle,req.id,req.index) end)
    log(s.label.." retry #"..req.retries.." id="..req.id.."#"..req.index.." cur="..cur.." accepted="..tostring(ok and result~=false))
  end

  local function waitAction(s,a,req,d,cur,finish,failed,inRange)
    local pet=a.slot~="UltraSkill" and a.wait=="pet"
    if not req.started then
      local confirmed=cur==req.id or (not req.fallback and a.skillId and cur==a.skillId)
      if a.slot=="Attack" and cur>0 and math.floor(cur/100)==a.hero then
        confirmed=confirmed or cur%100<=9 or (cur%100>=40 and cur%100<=49)
      end
      if req.repeatCast and math.floor(cur/1000)==a.hero and cur%1000<100 then confirmed=true end
      if a.confirmSkillId and cur==a.confirmSkillId then confirmed=true end
      -- A repeated stage may share its predecessor's ID. Its old tail is not a new cast.
      if req.previous==cur and confirmed and not pet then
        local _,sub,frame=motion(d,cur)
        confirmed=(cur~=a.confirmSkillId and sub~=nil and sub~=req.previousSub) or
          (type(frame)=="number" and type(req.previousFrame)=="number" and frame<req.previousFrame)
      elseif req.previous~=cur then
        req.previous=nil
      end
      if pet then confirmed=petConfirmed(d,cur,req) end
      if not confirmed then
        if now-req.sent>=(pet and 0.25 or (req.direct or req.repeatCast) and 0.35 or 0.65) then
          return failed("confirm timeout cur="..tostring(cur))
        end
        if inRange and not pet and not a.quickCharge and not a.commitFrame then retryCast(s,a,req,d,cur) end
        return
      end
      s.idleFailures=0
      req.confirmedId=cur
      req.started=now
    end
    local elapsed=now-req.started
    if a.quickCharge and coop.enabled and coop.locked then
      -- Accept the natural tap or its derived release. Never wait for a forced bridge.
      if cur~=req.confirmedId then
        if cur~=a.confirmSkillId then return finish("co-op tap ended") end
        req.confirmedId=cur
      end
      if elapsed>=math.min(2.2,(a.timeout or 6)*0.8) then return finish("co-op tap cap") end
      return
    end
    if a.quickCharge and inRange then assistCharge(req,a,d,cur) end
    if a.confirmSkillId and cur==a.confirmSkillId and req.confirmedId~=cur then
      req.confirmedId,req.timeline=cur,nil
    end
    if a.commitFrame~=nil then
      local target=a.confirmSkillId or req.confirmedId
      if cur==target then
        local _,_,frame=motion(d,cur)
        if type(frame)=="number" and frame>=a.commitFrame then req.committed=true end
      elseif not req.committed and (cur~=req.id or req.confirmedId==target) then
        return failed("interrupted before commit")
      end
      if req.committed and elapsed>=(a.holdMs or 0)/1000 then return finish("committed id="..target) end
      return
    end
    if a.quickCharge and a.confirmSkillId and req.confirmedId~=a.confirmSkillId then
      if cur~=req.id then return failed("charge interrupted") end
      return
    end
    -- CastNextSkill is a one-shot queue operation. Never re-submit to simulate a hold.
    if a.holdMs and elapsed<a.holdMs/1000 then return end
    if a.wait=="cast" then return finish("cast confirmed") end
    if pet then
      if elapsed>=4/60 then return finish("pet confirmed") end
      return
    end
    if cur~=req.confirmedId then return finish("ended") end
    local player,sub,frame=motion(d,cur)
    if not req.timeline or req.sub~=sub then
      req.sub=sub
      if a.slot=="Attack" or a.wait=="continuous" or (a.wait=="end" and a.slot~="UltraSkill") then
        req.timeline=genericTimeline(player,cur,sub)
      else req.timeline=optional(function() return readTimeline(player) end) or {} end
      local t=req.timeline
      log(s.label.." timeline sub="..tostring(sub).." lastHit="..tostring(t.last)..
        " interrupt="..tostring(t.interrupt).." continuous="..tostring(t.continuous and t.continuous.from))
    end
    local t=req.timeline
    local at=type(frame)=="number" and frame or -1
    local last=t.last or 0
    local done
    if a.wait=="lastHit" or a.wait=="interrupt" then
      local cap,frameGoal=window(a,t)
      done=elapsed>=cap or (frameGoal and at>=frameGoal)
    elseif a.slot=="UltraSkill" then
      done=elapsed>=endCap(t) or (type(t.last)=="number" and at>=math.max(last+2,t.interrupt or 0))
    elseif req.repeatCast and a.wait~="end" and a.wait~="continuous" then
      done=at>=30 or elapsed>=2.0
    elseif a.wait=="full" then
      done=elapsed>=2.6 or (elapsed>=1.55 and at>=math.max(90,last+2))
    elseif a.wait=="continuous" or (a.wait=="end" and a.slot=="Attack" and s.rep<a["repeat"] and t.continuous) then
      local guard=bridgeFrame(t)
      if guard then done=at>=guard
      else done=at>=30 or elapsed>=0.85 end
    elseif a.wait=="end" then
      done=elapsed>=normalCap(a,t) and (not t.last or at<0 or at>t.last)
    else
      local guard=type(t.last)=="number" and math.max(10,last+2) or 30
      done=elapsed>=2.2 or at>=guard
    end
    if done then return finish(a.wait.." frame="..at) end
  end

  local function readStacks(d,wanted)
    return optional(function()
        local it=d.elementProperty.existElements:GetEnumerator()
        local result={}
        while true do
          local more=it:MoveNext()
          if more==false then break end
          if more~=true then return nil end
          local el=it.Current
          local id=number(el.elementConfigId)
          if not id then return nil end
          if wanted[id] then
            local n=number(el.numberLayers)
            if not n or not (n>=0 and n<math.huge) then return nil end
            result[id]=math.max(result[id] or 0,n)
          end
        end
        return result
      end)
  end

  local function heroGrade(heroId)
    local grade=optional(function()
      for guid,h in pairs(_G.L_PlayerManager:getAllHeroCsEntity()) do
        local data=field(field(h,"entity"),"data") or field(h,"data")
        if number(field(data,"configId"))==heroId then
          return number(_G.L_HeroStore:getHero(guid).heroGrade)
        end
      end
    end)
    if grade and grade>=0 and grade<=6 and grade%1==0 then return grade end
    return 0
  end
  local function gate(w,d,heroId)
    if w.gradeMin or w.gradeMax then
      local grade=heroGrade(heroId)
      if grade<(w.gradeMin or 0) or grade>(w.gradeMax or 6) then return "grade" end
    end
    local known=type(wp)=="number" and wp==wp and math.abs(wp)<math.huge
    if w.wpMax and (not known or wp>w.wpMax) then return "wpMax" end
    if w.bossBroken~=nil or w.bossNotBroken then
      if not known and broken==nil then return "break unknown" end
      if w.bossBroken~=nil and isBroken()~=w.bossBroken then return "bossBroken" end
      if w.bossNotBroken and isBroken() then return "bossNotBroken" end
    end
    if w.spMin then
      local sp=field(field(d,"aliveProperty"),"sp") or field(field(d,"skillProperty"),"sp")
      if type(sp)~="number" or not (sp>=w.spMin) then return "spMin" end
    end
    local selfStacks
    if w.buff or w.noBuff or w.buffMax or w.marksMin then
      local wanted={}
      for _,id in pairs({w.buff,w.noBuff,w.buffMax}) do wanted[id]=true end
      for id in pairs(w.marksMin or {}) do wanted[id]=true end
      selfStacks=readStacks(d,wanted)
    end
    if w.targetBuff or w.marksMin then
      local wanted={}
      if w.targetBuff then wanted[w.targetBuff]=true end
      for id in pairs(w.marksMin or {}) do wanted[id]=true end
      local target=readStacks(bossData,wanted)
      if not target then return w.targetBuff and "targetBuff unknown" or "marks unknown" end
      if w.targetBuff then
        local n=target[w.targetBuff] or 0
        if n<(w.targetBuffStacksMin or 1) or n>(w.targetBuffStacksMax or math.huge) then return "targetBuff" end
      end
      for id,min in pairs(w.marksMin or {}) do
        local n=target[id]
        if n==nil and not selfStacks then return "marks unknown" end
        if (n or selfStacks[id] or 0)<min then return "marksMin" end
      end
    end
    if w.buff or w.noBuff or w.buffMax then
      local stacks=selfStacks
      if not stacks then return "buff unknown" end
      if w.buff and (stacks[w.buff] or 0)<(w.buffStacksMin or 1) then return "buff" end
      local capped=w.buffMax or (w.buffStacksMax~=nil and w.buff)
      if capped and (stacks[capped] or 0)>(w.buffStacksMax or 0) then return "buffMax" end
      if w.noBuff and (stacks[w.noBuff] or 0)>0 then return "noBuff" end
    end
  end

  -- The window latch survives action changes. Only the interrupted step owns the pause.
  function genericRunner.joint(s,h,d,dist,options)
    local sync=d.skillSyncInfo
    local cur=number(sync.curSkillId)
    local job=s.breakFinisher
    if job then
      local dt=now-job.tick
      job.tick=now
      s.entered=s.entered+dt
      if s.finishAt then s.finishAt=s.finishAt+dt end
      if s.pending then
        for _,k in ipairs({"sent","started","lastTry"}) do
          if s.pending[k] then s.pending[k]=s.pending[k]+dt end
        end
      end
      local reason
      if cur==job.id then
        local player,_,frame=motion(d,cur)
        if not job.started then
          job.started=now
          job.last=optional(function() return readTimeline(player).last end)
        end
        local elapsed=now-job.started
        local goal=job.last and job.last+2 or 45
        if type(frame)=="number" and frame>=goal then reason="complete frame="..frame
        elseif elapsed>=1.6 or (not job.last and elapsed>=0.85) then reason="duration cap" end
      elseif job.started then reason="ended"
      elseif now-job.sent>=0.45 then reason="confirm timeout" end
      if not reason then return true end
      s.breakFinisher=nil
      if job.started then genericRunner.jointTarget=job.key
      else
        genericRunner.jointTries=(genericRunner.jointTries or 0)+1
        genericRunner.jointAt=now+0.35
        if genericRunner.jointTries>=3 then genericRunner.jointTarget=job.key end
      end
      log("autoBreakFinisher "..reason.." id="..job.id)
      return false
    end
    -- Let queued shots settle before a pet finisher takes the same input window.
    if s.pending and not s.pending.started and rubyAttack(s.action) then return false end
    if not genericRunner.breakCombine or options.autoBreakFinisher==false or dist>cfg.triggerRange
      or not cur or not isQueueReady(cur,sync.nextSkillId) then return false end
    local key=targetId or bossData
    if genericRunner.jointTarget==key or now<(genericRunner.jointAt or 0) then return false end
    local ult=number(field(liveSkill(d,"UltraSkill"),"id"))
    if s.pending and ((s.action and s.action.slot=="UltraSkill") or (ult and s.pending.id==ult)) then return false end
    if cur==ult then return false end
    local pm=manager("L_PlayerManager")
    if type(field(pm,"firePetBreakSkill"))=="function" then
      local ok,res=pcall(function() return pm:firePetBreakSkill() end)
      genericRunner.jointTries=(genericRunner.jointTries or 0)+1
      genericRunner.jointAt=now+0.55
      if genericRunner.jointTries==1 then s.readyAt=math.max(s.readyAt or 0,now+0.65) end
      if genericRunner.jointTries>=3 then genericRunner.jointTarget=key end
      log("autoBreakFinisher firePetBreakSkill wp="..tostring(wp).." preBreak="..tostring(genericRunner.preBreak)
        .." try="..genericRunner.jointTries.." ok="..tostring(ok).." result="..tostring(res))
      return false
    end
    local sk=liveSkill(d,"PlayerJointStrikeSkill")
    local id=number(field(sk,"id"))
    if not id or id<=0 then return false end
    if cur==id then genericRunner.jointTarget=key return false end
    if s.action and s.action.slot=="PlayerJointStrikeSkill" then return false end
    if s.pending and s.pending.id==id then return false end
    if field(sk,"CanReleaseState")==false or cooling(field(sk,"coolDown")) or sync.curSkillId~=cur then return false end
    local ok,res=pcall(function() return BigWorld.SkillUtility.CastNextSkill(h,id,0) end)
    log("autoBreakFinisher submit id="..id.." wp="..tostring(wp).." cur="..cur.." ok="..tostring(ok).." result="..tostring(res))
    if not ok or res==false then
      genericRunner.jointTries=(genericRunner.jointTries or 0)+1
      genericRunner.jointAt=now+0.35
      if genericRunner.jointTries>=3 then genericRunner.jointTarget=key end
      log("autoBreakFinisher rejected")
      return false
    end
    s.breakFinisher={id=id,key=key,sent=now,tick=now}
    return true
  end

  -- Solver rosters put the carry first. Attribute 1 is the store ATK, not buffed battle ATK.
  local function storeAtk(id)
    return optional(function()
      for _,hero in pairs(_G.L_HeroStore:getAllHero()) do
        if hero.configId==id then
          local atk=tonumber(_G.C_AttributeManager:GetAttValueByHeroGuid(hero.guid,1))
          if atk and atk>0 and atk<math.huge then return atk end
        end
      end
    end)
  end
  local function lightEntry(p,d,abyss)
    if abyss or p.options.skipOpenerOnLowHp==false or #p.actions==0 then return end
    local prop=field(bossData,"aliveProperty")
    local hp=number(field(prop,"hp"))
    if not hp or not (hp>0) then return end
    -- A phase's maxHp alone understates the fight. Never infer a fixed bar multiplier.
    local bar=number(field(prop,"maxHp")) or 0
    local total=number(field(prop,"totalMaxHp")) or 0
    local remainingHp=number(field(prop,"TotalHp")) or 0
    local count=number(field(prop,"hpCount"))
    local phase=number(field(prop,"hpIndex"))
    log(string.format("target hp=%s maxHp=%s totalMaxHp=%s TotalHp=%s hpCount=%s hpIndex=%s wp=%s preBreak=%s",
      hp,bar,total,remainingHp,tostring(count),tostring(phase),tostring(wp),tostring(genericRunner.preBreak)))
    if (count and count>1) or (phase and phase>0)
        or (bar>0 and math.max(total,remainingHp)>bar)
        or (total<=0 and (not count or count<=0) and genericRunner.preBreak and genericRunner.preBreak>0) then
      log("engage heavy (multiple or unresolved HP bars)")
      return
    end
    hp=math.max(hp,bar,total,remainingHp)
    local carry=p.carry or p.roster[1]
    local atk=storeAtk(carry) or storeAtk(number(d.configId))
    if not atk then return end
    local threshold=math.min(900000,200*atk)
    if hp<threshold then
      for i,a in ipairs(p.actions) do
        if a.hero==carry then
          log(string.format("engage light (hp=%.0f < threshold=%.0f) -> loop step=%d",hp,threshold,i))
          return i
        end
      end
    end
  end

  function genericRunner.run(h,d,byHero,dist,boss,resumed,abyss)
    local p=genericRunner.plan
    if state.phase=="D" and state.generic then
      if not (resumed and state.manual) then return end
      selectStep(1,1,{stage="loop"})
      log("wave resume after manual switch -> loop")
    end
    if state.phase~="G" then
      if state.phase~=0 then transition(0,"party changed") end
      if dist>cfg.triggerRange then return end
      local fast=boss~=true and (not wp or wp<=0) and p.options.skipOpenerOnNoBreak~=false and #p.actions>0
      local light
      if not fast and (boss==true or (wp and wp>0)) then light=lightEntry(p,d,abyss) end
      selectStep(light or 1,1,{stage=(fast or light) and "loop" or nil})
      if fast then log("engage trash (no break bar) -> loop") end
      log("generic engage team="..p.team)
    end
    local s=state
    if pinned~=targetId then
      pinned=targetId
      s.idleFailures=0
      log("generic target="..tostring(pinned))
    end
    local a=s.action
    local hero=number(d.configId)
    s.label=s.label or string.format("generic step=%d rep=%d code=%s hero=%d slot=%s",
      s.index,s.rep,a.code or "-",a.hero,a.slot)
    local function finish(why,skip)
      log(s.label.." advance "..why)
      -- A confirmed FR authorizes the adjacent FE follow-up even though FE1 starts CD.
      local mapleR=a.skillId==19900813 and not skip and s.pending and s.pending.started
      if not skip and a.skillId==19900812 and s.rep<a["repeat"] and not s.mapleR then
        local stacks=readStacks(d,{[199008300]=true})
        local cd=field(liveSkill(d,"Skill2"),"coolDown")
        local charges=number(field(cd,"currentChargeCount")) or 0
        if not (stacks and (stacks[199008300] or 0)>0) and charges<=0 then
          log("FE skip second cast: no FR or extra charge")
          skip=true
        end
      end
      if not skip and s.rep<a["repeat"] then selectStep(s.index,s.rep+1,s)
      else selectStep(s.index+1,1,s) end
      if mapleR and state.action and state.action.skillId==19900812 then state.mapleR=true end
    end
    if s.control and hero~=a.hero and s.switchAt and now-s.switchAt<0.4 and not (s.pending and s.pending.started) then
      -- Preserve unconfirmed submissions across transient switch rollback.
      s.control=false
      log(s.label.." switch drift -> retry")
    end
    if s.control and hero~=a.hero then
      transition("D","manual switch")
      state.manual=true
      state.generic=true
      return
    end
    if resumed and state.stage=="opener" then
      selectStep(1,1,{stage="loop"})
      log("wave resume opener -> loop")
      return genericRunner.run(h,d,byHero,dist,boss,false,abyss)
    end
    if genericRunner.joint(s,h,d,dist,p.options) then return end
    -- Results screens can leave battle flags and the previous target visible.
    local hp=field(field(bossData,"aliveProperty"),"hp")
    if s.idleFailures>=6 then
      if s.failedHp==hp and (number(field(d.skillSyncInfo,"curSkillId")) or 0)<=0 then return end
      s.idleFailures,s.entered=0,now
    end
    local combatRange=math.max(cfg.triggerRange,a.slot=="Attack" and 16 or 22)
    if a.when and not s.pending and (s.rep==1 or a.independentRepeat) and dist<=combatRange then
      local why=gate(a.when,hero==a.hero and d or liveHeroes()[a.hero],a.hero)
      if why then
        local text="when failed ("..why..") -> "
        if not a.fallback then return finish(text.."skip",true) end
        a=a.fallback
        log(s.label.." "..text.."fallback "..(a.code or a.slot))
        s.action,s.owner,s.control=a,a.hero,false
        s.label=string.format("generic step=%d rep=%d code=%s hero=%d slot=%s",s.index,s.rep,a.code or "-",a.hero,a.slot)
        s.attempts,s.firstSwitch,s.forced=nil,nil,nil
        s.entered,s.readyAt=now,now
      end
    end
    local timeout=a.timeout or p.options.stepTimeout
    if s.pending and a.slot=="UltraSkill" then
      local cap=endCap(s.pending.timeline)
      timeout=math.max(timeout,cap+2,(s.pending.started or s.pending.sent)-s.entered+cap+0.1)
    end
    local explicit=a.wait=="lastHit" or a.wait=="interrupt"
    if s.pending and (explicit or a.holdMs) then
      local cap=explicit and window(a,s.pending.timeline) or 0
      timeout=math.max(timeout,(s.pending.started or s.pending.sent+0.65)-s.entered+math.max(cap,(a.holdMs or 0)/1000)+0.1)
    end
    if s.pending and s.pending.started and a.slot~="UltraSkill" then
      local t=s.pending.timeline or {}
      local guard=bridgeFrame(t)
      if a.wait=="end" or a.wait=="continuous" then
        local minimum=math.max(a.wait=="end" and normalCap(a,t) or 0,((guard or 0)+20)/60)
        timeout=math.max(timeout,s.pending.started-s.entered+minimum+0.1)
      end
    end
    if now-s.entered>=timeout then
      if rubyAttack(a) then
        local sync=d.skillSyncInfo
        log(s.label.." timeout pending="..tostring(s.pending~=nil).." cur="..tostring(sync.curSkillId)
          .." next="..tostring(sync.nextSkillId).." dist="..tostring(dist))
      end
      return finish("step timeout",true)
    end
    -- Range gates new submissions. Once engaged in combat, allow generous Boss-arena chase/switch range.
    if dist>combatRange and not (s.pending and hero==a.hero) then return end
    local sync=d.skillSyncInfo
    local cur=number(sync.curSkillId)
    if not cur then
      local cap=a.slot=="UltraSkill" and endCap(s.pending and s.pending.timeline) or 2.2
      if explicit then cap=window(a,s.pending and s.pending.timeline)
      elseif s.pending and s.pending.repeatCast then cap=2 end
      if not a.commitFrame and not a.quickCharge and s.pending and s.pending.started and (explicit or a.wait=="timeline" or a.slot=="UltraSkill") and now-s.pending.started>=math.max(cap,(a.holdMs or 0)/1000) then
        return finish("timeline cap")
      end
      return
    end
    local empty=isQueueReady(cur,sync.nextSkillId)
    if a.slot=="Q" and not s.pending then
      local target=hero==a.hero and d or liveHeroes()[a.hero]
      local pet=liveSkill(target,"Q")
      if not pet or (number(field(pet,"id")) or 0)<=0 or type(field(manager("L_PlayerManager"),"firePetSkill"))~="function" then
        return finish("skip no_pet",true)
      end
      if cooling(field(pet,"coolDown")) then
        return finish(hero==a.hero and "skip cooldown" or "off-field cooldown -> skip",true)
      end
    end
    if hero~=a.hero then
      if not s.pending and (s.rep==1 or a.independentRepeat) and a.slot=="Skill2" then
        local target=liveHeroes()[a.hero]
        -- A shared skill property cannot establish which hero owns the cooldown.
        local other=field(target,"skillProperty")~=field(d,"skillProperty") and liveSkill(target,a.slot) or nil
        if cooling(field(other,"coolDown")) then return finish("off-field cooldown -> skip",true) end
      end
      if not empty or now<s.readyAt then return end
      s.attempts=(s.attempts or 0)+1
      s.firstSwitch=s.firstSwitch or now
      local force=not (coop.enabled and coop.locked) and not s.forced and s.attempts>=4 and now-s.firstSwitch>=p.options.switchForceAfter
      if force then s.forced=true end
      s.switchAt=now
      s.readyAt=now+0.20
      local slot=byHero[a.hero].slot
      local ok=pcall(function() manager("L_FormationManager"):switchMyPlayerMainControl(slot,force,false,false) end)
      log(s.label.." switch slot="..slot.." force="..tostring(force).." ok="..tostring(ok))
      return
    end
    s.control=true
    local function failed(why)
      if a.quickCharge and coop.enabled and coop.locked then return finish("skip co-op tap "..why,true) end
      if a.quickCharge or a.commitFrame~=nil then
        if (s.chargeRetries or 0)>=2 then return finish("skip "..why.." retries exhausted",true) end
        s.chargeRetries=(s.chargeRetries or 0)+1
        s.pending=nil
        s.waitIdle=now
        log(s.label.." "..why.." -> retry #"..s.chargeRetries)
        return
      end
      if rubyAttack(a) and why:find("confirm timeout",1,true) then
        log(s.label.." attack unconfirmed live="..tostring(field(liveSkill(d,"Attack"),"id"))
          .." next="..tostring(sync.nextSkillId).." dist="..tostring(dist))
      end
      if cur<=0 and why:find("confirm timeout",1,true) then
        s.idleFailures=(s.failedHp==hp and s.idleFailures or 0)+1
        s.failedHp=hp
        if s.idleFailures>=6 then log("generic paused after repeated idle timeouts") end
      end
      if s.pending.repeatCast and not s.retryId then
        s.retryId=s.pending.id
        s.pending=nil
        log(s.label.." "..why.." -> fallback sub=1")
        return
      end
      if a.directSkill and not s.fallback then
        local id=number(get(liveSkill(d,"Skill1"),"id"))
        if id and id>0 and id~=a.skillId then
          s.pending=nil
          s.fallback=id
          log(s.label.." "..why.." -> fallback id="..id)
          return
        end
      end
      return finish("skip "..why,true)
    end
    if s.pending then return waitAction(s,a,s.pending,d,cur,finish,failed,dist<=combatRange) end
    -- A committed derived hit may still be playing across reps and action boundaries.
    -- Wait only through its actual hits (lastHit+2), not its 265-frame cosmetic pose tail.
    if a.confirmSkillId and cur==a.confirmSkillId then
      local player,sub,frame=motion(d,cur)
      local t=genericTimeline(player,cur,sub)
      local goal=math.max(type(t.last)=="number" and (t.last+2) or 62,80)
      if type(frame)~="number" or frame<goal then return end
    end
    -- Never spam Attack during an active dodge/EvadeBack (prevents EasyRotation dodge-cancel moonwalking out of range).
    if a.slot=="Attack" and (cur==hero*100+14 or cur==hero*100+24) then
      s.readyAt=math.max(s.readyAt or 0,now+0.35)
      return
    end
    if now<(s.readyAt or 0) and (a.quickCharge or a.commitFrame~=nil or a.slot=="Attack") then return end
    if s.waitIdle and cur>0 and now-s.waitIdle<0.45 then return end
    s.waitIdle=nil
    local sp=optional(function() return d.aliveProperty.sp end) or optional(function() return d.skillProperty.sp end)
    if a.slot=="UltraSkill" and type(sp)=="number" and sp<99.5 then return finish("skip low_sp sp="..sp,true) end
    if not empty then return end
    local id,index,cd=nil,a.skillIndex,nil
    local repeatCast=s.rep>1 and not a.independentRepeat and not a.directSkill and (a.slot=="Skill1" or a.slot=="Skill2")
    local bridging=false
    if a.directSkill then
      id=s.fallback or a.skillId
    elseif a.slot=="Attack" and cur>0 then
      local player,sub,frame=motion(d,cur)
      local timeline=genericTimeline(player,cur,sub)
      local cont=timeline.continuous
      if not cont then
        local interrupt=tonumber(timeline.interrupt) or 0
        local goal=type(timeline.last)=="number" and math.max(timeline.last+2,interrupt)
          or (interrupt>0 and interrupt or 30)
        if type(frame)~="number" or frame<goal then return end
        id=chiyo0.skillReady(d,"Attack")
        if not id or id<=0 then return end
      else
        bridging=true
        if type(frame)~="number" or frame<bridgeFrame(timeline) then return end
        id,index=cont.skillId,cont.skillIndex
        -- An enhanced bridge back to base #0 can select the normal branch.
        -- Let the current shot clear, then resolve Attack again from idle.
        local base=number(field(liveSkill(d,"Attack"),"id"))
        if sub and sub>0 and index==0 and (id==base or id==a.skillId or (id==cur and cur==base)) then
          if rubyAttack(a) then
            -- Past the hit guard, never wait an entire step for a stuck enhanced tail.
            s.tailAt=s.tailAt or now
            if now-s.tailAt>=0.5 then return finish("enhanced tail still active; defer to next block",true) end
          end
          return
        end
        if not id or id<=0 or not index or index<0 or (id==cur and (index==sub or (sub and sub>0 and index==0))) then
          local interrupt=tonumber(timeline.interrupt) or 0
          local goal=type(timeline.last)=="number" and math.max(timeline.last+2,interrupt)
            or (interrupt>0 and interrupt or 30)
          if type(frame)~="number" or frame<goal or not base or base<=0 or base==cur then return end
          bridging=false
          id,index=base,a.skillIndex or 0
        end
      end
    elseif repeatCast then
      -- Stage one starts the slot cooldown, but the follow-up remains castable.
      if cur>0 and cur==s.previousId and now-s.previousStart<1.05 then return end
      id=s.retryId or number(field(liveSkill(d,a.slot),"id"))
      if not id or id<=0 then id=a.skillId or s.previousId end
      index=s.retryId and 1 or a.skillIndex
    else
      local why,rel
      id,why,rel,cd=chiyo0.skillReady(d,a.slot)
      if why=="skill_not_ready" then
        if cooling(cd) then return finish("skip cooldown",true) end
        local skill=a.slot=="Skill1" or a.slot=="Skill2"
        local grace=skill and 0.40 or 0.55
        if (skill and rel==false) or s.switchAt then
          s.readyWaitAt=s.readyWaitAt or now
          if now-s.readyWaitAt<grace then return end
        end
      end
      if why=="no_skill" or why=="no_slot" or why=="no_prop" then id=a.skillId
      elseif why~="ready" then return finish("skip "..why,true) end
    end
    if a.slot=="Attack" and not a.directSkill and not bridging and a.skillId then
      local base=number(field(liveSkill(d,"Attack"),"id"))
      if base and base>0 and base~=a.skillId then
        local normal=math.floor(base/100)==a.hero and base%100>=1 and base%100<=9
        if a.requireExactSkillId or not normal then return finish("attack chain broken -> skip",true) end
      end
    end
    if a.slot~="Q" and (not id or id<=0) then return finish("skip no_skill",true) end
    if sync.curSkillId~=cur or not isQueueReady(cur,sync.nextSkillId) then return end
    local handle,live=controlledHero()
    if not live or number(live.configId)~=a.hero or number(d.configId)~=a.hero then
      s.control=false
      log(s.label.." control drift -> retry")
      return
    end
    h=handle
    s.pending={index=index,retries=0,lastTry=now,repeatCast=repeatCast,id=id or a.skillId,sent=now,direct=a.directSkill and not s.fallback,
      fallback=s.fallback,base=chiyo0.fpNumber(get(cd,"coolTime"))}
    if cur>0 and (cur==id or cur==a.skillId or cur==a.confirmSkillId or a.slot=="Attack" or repeatCast) then
      local _,sub,frame=motion(d,cur)
      s.pending.previous,s.pending.previousSub,s.pending.previousFrame=cur,sub,frame
    end
    log(s.label.." submit id="..tostring(id).."#"..index.." cur="..cur.." sp="..tostring(sp))
    local ok,result=pcall(function()
      if a.slot=="Q" then return manager("L_PlayerManager"):firePetSkill() end
      return BigWorld.SkillUtility.CastNextSkill(h,id,index)
    end)
    if a.slot=="Q" then
      -- A void return is normal. Only the pet, not the hero, needs to start a skill.
      local confirmed=petConfirmed(d,nil,s.pending)
      if (ok and result~=false) or confirmed then
        if confirmed then s.idleFailures=0 end
        return finish("cast confirmed (pet confirmed)")
      end
      return finish("skip pet rejected",true)
    end
    if not ok or (result==false and (a.quickCharge or a.commitFrame or a.directSkill or repeatCast or not retrySlots[a.slot])) then
      return failed("rejected")
    end
  end
end


local function currentMapId()
  local function valid(id)
    id=tonumber(id)
    if id and id>0 and id%1==0 then return id end
  end
  return valid(optional(function() return CS.Lens.Gameplay.Modules.Azur.AzurWorld.proxyCenter.sceneProxy.curSceneId end))
    or valid(optional(function() return L_SceneManager:getCurSceneId() end))
    or valid(optional(function() return BigWorld.WorldManager.curMapId end))
end

local function run(h,d,team,dist,details,byHero,inDungeon,team2,kibo,inB,boss,hp,abyss)
  if not cfg.enabled then lastBlock=nil return end
  -- Check the selected plan before either runner can switch, cast or resume.
  team2=team2 and not genericRunner.plan
  local plan=genericRunner.plan or (team2 and rotation)
  local options=plan and plan.options or {}
  local bossOnly = cfg.bossOnly == true or options.bossOnly == true
  local maps=options.mapIds
  local denied=options.dungeonOnly~=false and options.abyssOnly~=false and inDungeon~=true
  if denied or (maps and #maps>0) then
    if denied and lastBlock=="not_in_dungeon" and state.phase==0 then return end
    local mapId=currentMapId()
    local allowed=false
    if not denied then
      for _,id in ipairs(maps) do
        if id==mapId then allowed=true break end
      end
    end
    if not allowed then
      return blocked(denied and "not_in_dungeon" or "wrong_map",
        "inDungeon="..tostring(inDungeon).." mapId="..tostring(mapId).." "..details)
    end
  end
  if not h then return blocked("no_control",details) end
  local reason
  if kibo==true then reason="kibo"
  elseif kibo~=false then reason="kibo_unknown"
  elseif boss~=true and inB~=true then reason="not_in_battle"
  elseif bossOnly and boss~=true then reason="boss_only"
  elseif not team2 and not genericRunner.plan then reason="no_team"
  elseif not hp then reason="hp_unknown"
  elseif hp<=0 then reason="hp<=0"
  elseif (not team2 or state.phase==0) and dist==math.huge then reason="no_enemy"
  elseif state.phase==0 and dist>cfg.triggerRange then reason="too_far" end
  local gap=reason=="not_in_battle" or reason=="no_enemy"
  if gap and state.phase~=0 and inDungeon and kibo==false and hp and hp>0 then
    state.waveGraceAt=state.waveGraceAt or now
    if now-state.waveGraceAt<2.5 then return end
  end
  if reason then
    return blocked(reason,string.format("inB=%s boss=%s kibo=%s hp=%s range=%.2f %s",
      tostring(inB),tostring(boss),tostring(kibo),tostring(hp),cfg.triggerRange,details))
  end
  lastBlock=nil
  local resumed=state.waveGraceAt~=nil
  if resumed and now-state.waveGraceAt>=2.5 then return blocked("wave_timeout",details) end
  state.waveGraceAt=nil
  if not team2 then return genericRunner.run(h,d,byHero,dist,boss,resumed,abyss) end
  if state.generic then
    transition(0,"Team 2 restored")
    if dist>cfg.triggerRange then return end
  end
  if state.phase=="D" then return end
  if state.phase==0 then
    maxWp=type(wp)=="number" and wp>0 and wp<math.huge and wp or nil
    transition(1,"engage "..dist)
  end
  local s=state
  local n=s.phase
  local finisher=n==rotation.finisherStep
  local opt=rotation.options
  local burst=n=="B"
  local hero=number(d.configId)
  local target=team[burst and 3 or rotation.roles[n]]
  local sync=d.skillSyncInfo
  local cur=number(sync.curSkillId)
  local function context()
    return " hero="..tostring(hero).." cur="..tostring(cur).." nextId="..tostring(sync.nextSkillId)
  end
  if (not s.control or hero==target.id) and (not burst or hero==104001) and genericRunner.joint(s,h,d,dist,opt) then return end
  if burst then
    if hero~=104001 then return transition("D","manual switch") end
    observeBreak(s)
  elseif s.finishAt and isBroken() then
    return transition(n+1,"broken")
  elseif s.finishAt and now-s.finishAt>=opt.finisherTimeout then
    return transition(n+1,"finisher timeout")
  elseif not s.finishAt and now-s.entered>=9 then
    if cur==11200110 then return transition("D","charge timeout; stop"..context()) end
    return transition(n==rotation.burstStep and "D" or n+1,"step timeout"..context())
  end
  if now<s.readyAt or dist==math.huge then return end
  local empty=isQueueReady(cur,sync.nextSkillId)
  if not cur then return end
  if hero~=target.id then
    if s.control then return transition("D","manual switch") end
    if not empty then
      if not s.queueLogged then log("switch waiting"..context()) s.queueLogged=true end
      return
    end
    if now >= (s.retryAt or 0) then
      s.attempts=(s.attempts or 0)+1
      s.firstSwitch=s.firstSwitch or now
      local force=not (coop.enabled and coop.locked) and not s.forced and s.attempts>=4 and cur~=11200110
        and (cur<=0 or now-s.firstSwitch>=1.2)
      if force then s.forced=true end
      s.retryAt=now+0.20
      local ok,result=pcall(function()
        return manager("L_FormationManager"):switchMyPlayerMainControl(target.slot,force,false,false)
      end)
      if s.attempts<=4 or force then
        log(string.format("switch slot=%d attempt=%d force=%s%s ok=%s result=%s",
          target.slot,s.attempts,tostring(force),context(),tostring(ok),tostring(result)))
      end
    end
    return
  end
  if not burst and not s.control then
    s.control=true
    log("arrived"..context())
  end
  if n==rotation.burstStep then
    local rid,why,rel=chiyo0.skillReady(d,"UltraSkill")
    rid=rid or optional(function()
      return d.skillProperty:GetSkillBySlot(number(BigWorld.ESkillSlotType.UltraSkill)).id
    end)
    local sp=optional(function() return d.aliveProperty.sp end) or optional(function() return d.skillProperty.sp end)
    transition("B",string.format("BURST_HANDOFF rId=%s rWhy=%s rRel=%s currentSp=%s",
      tostring(rid),tostring(why),tostring(rel),tostring(sp or "?")))
    observeBreak(state)
    return
  end
  local fire=hero==104001 and chiyo0.fireStacks(d) or nil
  if burst then
    if cur==1040010113 or cur==10400113 then s.ultimate=true end
    if s.ultimate and cur==10400112 then s.refill=true end
    if s.refill and cur==10400103 and fire==0 then s.finalA3=true end
    if fire and fire>0 then s.finalA3=nil end
    local safe=empty and (cur<=0 or (cur==10400101 and fire==0))
    if not isBroken() and (not pinned or targetId==pinned) then
      if remaining() and s.sawBreak and fire==0 and (s.finalA3 or eCooling(d)) then
        local full=maxWp and wp>=maxWp-1
        local stable=s.regenStableAt and now-s.regenStableAt>=0.45
        if safe and (full or stable) then
          return transition(1,"boss recovered -> next cycle")
        end
        -- Let the last normal finish without queuing another chain during regeneration.
        return
      end
      if safe and now-s.entered>=24 and (not s.sawBreak or not remaining()) then
        return transition(1,"burst safety -> next cycle")
      end
    end
    if cur<=0 then s.idleSince=s.idleSince or now else s.idleSince=nil end
    if s.lastCur~=cur then s.bridge=nil s.lastCur=cur end
    if not cfg.autoBurstAttack or dist>cfg.triggerRange or not empty then return end
    if option("chiyoBurstQ") and burstPet(s,d,cur,empty) then return end
    local function refill(idle)
      if now<(s.skillAt or 0) then return end
      local skill=chiyo0.skillReady(d,"Skill2")
      if skill~=10400112 then
        if not idle or not isBroken() or chiyo0.skillReady(d,"Skill1")~=10400110 then return end
        skill=10400110
      end
      if sync.curSkillId~=cur or not isQueueReady(cur,sync.nextSkillId) then return end
      s.skillAt=now+0.45
      log("zero-fire refill id="..skill..context())
      BigWorld.SkillUtility.CastNextSkill(h,skill,0)
    end
    local id,index
    if cur<=0 then
      if fire==0 then
        if now-s.idleSince>=0.08 then refill(true) end
        return
      end
      if (s.startAt and now-s.idleSince<0.12) or now<(s.startAt or 0) then return end
      if not chiyo0.skillReady(d,"Attack") then return end
      id,index=10400101,0
    elseif cur==10400101 or cur==10400102 or cur==10400103 then
      local player,sub,frame=motion(d,cur)
      local bridge=s.bridge
      if not bridge or bridge.sub~=sub then
        bridge={sub=sub}
        s.bridge=bridge
      end
      if bridge.sent then return end
      if not bridge.target then
        local timeline=optional(function() return readTimeline(player) end)
        bridge.target=timeline and timeline.continuous
      end
      local cont=bridge.target
      id,index=cont and cont.skillId,cont and cont.skillIndex
      local valid=(cur==10400101 and id==10400102) or (cur==10400102 and id==10400103)
        or (cur==10400103 and (id==10400104 or (id==10400103 and index~=sub)))
      if not valid or type(index)~="number" or index<0 or index%1~=0
          or type(sub)~="number" or type(frame)~="number" then
        if not bridge.warned then
          log("ContinuousAttack unavailable cur="..cur.." sub="..tostring(sub)
            .." frame="..tostring(frame).." target="..tostring(id).."#"..tostring(index))
          bridge.warned=true
        end
        bridge.target=nil
        return
      end
      if frame<cont.from or now<(s.attackAt or 0) then return end
      if peek(player,"currentSubSkillIndex")~=sub then return end
      if id==10400104 and fire==0 then return refill(false) end
    else
      return
    end
    if sync.curSkillId~=cur or not isQueueReady(cur,sync.nextSkillId) then return end
    if s.bridge then s.bridge.sent=true end
    if cur<=0 then s.startAt=now+0.25 else s.attackAt=now+0.10 end
    log("Attack submit target="..id.."#"..index.." fire="..tostring(fire)..context())
    BigWorld.SkillUtility.CastNextSkill(h,id,index)
    return
  end
  local a=rotation.plan[n]:sub(s.index,s.index)
  if finisher and a=="" and opt.maxExtraActions>0 then
    local reliable=remaining()
    if not s.pending and not reliable then
      return transition(n+1,"complete")
    end
    if s.pending then
      a=s.action
    else
      -- Compare only after the last off-field hit (+1.198s in the recording).
      if s.committed and now-s.committed<1.25 then return end
      if s.zBefore then
        s.stalls=wp<s.zBefore and 0 or (s.stalls or 0)+1
        log("step "..n..".5 Z wp="..s.zBefore.." -> "..wp.." stalls="..s.stalls)
        s.zBefore=nil
        if s.stalls>=2 then return transition(n+1,"finisher no progress") end
      end
      if s.eBefore then
        log("step "..n..".5 E wp="..s.eBefore.." -> "..wp)
        s.eBefore=nil
      end
      if (s.extra or 0)>=opt.maxExtraActions then return transition(n+1,"finisher cap") end
      if not empty or (cur>0 and cur~=11200141 and not (s.woveE and cur==11200112)) then return end
      a="Z"
      if not s.woveE and not s.retryZ and chiyo0.skillReady(d,"Skill2")==11200112 then a="E" end
    end
  end
  s.action=a
  if a=="" then return transition(n+1,"complete") end
  if a=="Z" and ((hero==108002 and not option("luluChargeZ")) or
      (hero==104001 and (not fire or fire>=6) and not s.pending)) then return advance("omit") end
  local req=s.pending
  if req and req.maid then
    -- A queued Z can leave the previous heavy visible until its frame counter resets.
    if req.tail and cur==11200141 then
      local _,_,current=motion(d,cur)
      if type(current)=="number" and current<req.tail then
        req.tail=nil
      elseif now-req.sent<0.65 then return
      else req.failed=true end
    else req.tail=nil end
    if cur==11200141 and not req.failed then
      local _,sub,frame=motion(d,cur)
      if not req.attack then
        req.attack=now
        log("maid Z cur="..cur.." sub="..tostring(sub).." frame="..tostring(frame))
      end
      if (type(frame)=="number" and frame>=4) or now-req.attack>=0.10 then
        s.committed=req.attack
        s.retries=0
        if s.finishAt then
          s.extra=(s.extra or 0)+1
          s.zBefore=req.beforeWp
          s.woveE=false
          log("step "..n..".5 extra Z #"..s.extra.." committed wp="..tostring(wp))
        end
        if s.index<#rotation.plan[n] then return advance("charge committed") end
        if finisher and remaining() and wp<=opt.lethalBreakWp then
          return transition(n+1,"committed lethal break")
        end
        log("Z committed cur="..cur.." frame="..tostring(frame).." wp="..tostring(wp))
        if not finisher or not remaining() or opt.maxExtraActions==0 then
          return transition(n+1,"complete")
        end
        s.finishAt=s.finishAt or now
        return advance("charge committed")
      end
      return
    end
    if cur==11200110 then req.started=now return end
    local dodge=cur==11200114 or cur==11200115
    if req.failed or dodge or req.attack or (cur<=0 and req.started) or now-req.sent>=0.65 then
      s.pending=nil
      if (s.retries or 0)>=2 then
        if s.finishAt then return transition(n+1,"extra Z retry limit") end
        return advance("unconfirmed; retry limit")
      end
      s.retries=(s.retries or 0)+1
      s.retryZ=true
      log("Z "..(dodge and "dodge-cancelled" or "unconfirmed").." -> retry #"..s.retries..context())
    end
    return
  end
  if s.retryZ and cur>0 and not (s.finishAt and cur==11200141) then return end
  if req then
    if not req.started then
      local confirmed=req.id and cur==req.id
      if a=="Q" then confirmed=petConfirmed(d,cur,req) end
      if confirmed then
        req.started=now
        log(a.." confirmed id="..tostring(req.id)..context())
      elseif now-req.sent>=(a=="Q" and 0.25 or 0.65) then
        return advance("confirm timeout")
      end
      if not confirmed then return end
    end
    local frames=(now-req.started)*60
    if hero~=104001 and (a=="E" or a=="R") then
      if cur==req.id then
        local player,sub,frame=motion(d,cur)
        if not req.timeline or req.sub~=sub then
          req.sub=sub
          req.timeline=optional(function() return readTimeline(player) end) or {}
          local t=req.timeline
          log(a.." timeline sub="..tostring(sub).." lastHit="..tostring(t.last)
            .." interrupt="..tostring(t.interrupt).." continuous="..tostring(t.continuous and t.continuous.from))
        end
        local last=req.timeline.last
        local guard=math.max(a=="E" and 45 or 180,(last or 0)+1)
        local at=type(frame)=="number" and frame>=0 and frame or frames
        if at<guard then return end
        s.chain=req.id
        return advance("guard frame="..at.." target="..guard)
      end
      return advance("ended cur="..cur.." elapsed="..math.floor(frames).."f")
    end
    local gained=fire and req.fire and fire>req.fire
    local guard=a=="Z" and 45 or 4
    if hero==104001 then guard=gained and (a=="Z" and 18 or 6) or (a=="E" and 25 or 45) end
    local sub
    if a=="Z" and cur==req.id then
      local skill=invoke(d.skillProperty,"GetSkill",cur,false)
      sub=get(get(skill,"skillPlayer"),"currentSubSkillIndex")
      -- Let EasyRotation finish the opener. Never advance its skill player here.
      if sub==0 and frames<45 then return end
    end
    if frames>=guard then
      if a=="E" then s.chain=req.id end
      return advance(string.format("guard %.1ff fire=%s->%s sub=%s",frames,tostring(req.fire),tostring(fire),tostring(sub)))
    end
    return
  end
  if a=="Q" and cur>0 then
    s.waitQ=s.waitQ or now
    if now-s.waitQ<0.30 then return end
  end
  local chain=a=="Z" and cur>0 and cur==s.chain
  if not empty then return end
  local id,why,rel,cd=chiyo0.skillReady(d,slots[a])
  if a=="R" and rel~=true then
    local curSp=optional(function() return d.aliveProperty.sp end)
    if type(curSp)=="number" and curSp<99.5 then
      return advance("skip low_sp sp="..tostring(curSp))
    end
  end
  if finisher and a=="E" and (why=="cooldown" or why=="skill_not_ready") then
    if not s.waitE then s.waitE=now log("E wait "..why) end
    if now-s.waitE<1.5 then return end
  end
  if why~="ready" and s.finishAt and s.retryZ then return end
  if why~="ready" and s.finishAt then return transition(n+1,"finisher unavailable "..why) end
  if why~="ready" and s.retryZ and now-s.entered<8 then return end
  if why~="ready" then return advance("skip "..why.." CanReleaseState="..tostring(rel)) end
  if sync.curSkillId~=cur or not isQueueReady(cur,sync.nextSkillId) then return end
  if chain then log("queue Z after "..cur) end
  if s.finishAt and a=="E" then
    s.woveE=true
    s.eBefore=wp
    s.extra=(s.extra or 0)+1
    log("step "..n..".5 extra E #"..s.extra.." wp="..wp)
  end
  local maid=hero==112001 and a=="Z"
  if maid then
    id=11200110
    s.retryZ=nil
    if s.finishAt then
      log("step "..n..".5 extra Z #"..((s.extra or 0)+1).." submit wp="..tostring(wp))
    end
  end
  local sub=maid and 1 or 0
  log(a.." submit id="..tostring(id).." sub="..sub.." CanReleaseState="..tostring(rel)..context())
  local result
  if a=="Q" then
    s.pending={id=id,sent=now,base=chiyo0.fpNumber(get(cd,"coolTime"))}
    result=manager("L_PlayerManager"):firePetSkill()
  else
    s.pending={id=id,sent=now,fire=fire,maid=maid,beforeWp=wp}
    if maid and cur==11200141 then
      local _,_,frame=motion(d,cur)
      s.pending.tail=tonumber(frame) or 0
    end
    result=BigWorld.SkillUtility.CastNextSkill(h,id,sub)
  end
  if result==false then
    if maid and s.finishAt then s.pending.failed=true else advance("rejected") end
  end
end

-- Read-only snapshot. Yield between batches and discard reflection caches on completion.
local dumpJob
local function dumpUniversalFormulaTables()
  local function try(fn,...)
    local ok,result=pcall(fn,...)
    if ok then return result end
    return nil
  end
  local function getv(o,k) return try(function() return o[k] end) end
  local function call(o,k,...) return try(getv(o,k),o,...) end
  local function str(v) return try(tostring,v) or "?" end
  local function count(t) local n=0 for _ in pairs(t) do n=n+1 end return n end
  local arrTag,none={},{}
  local function array() return setmetatable({},arrTag) end
  local function quote(s)
    if utf8 and not utf8.len(s) then s=s:gsub("[\128-\255]","?") end
    return '"'..s:gsub('[%z\1-\31\\"]',function(c) return string.format("\\u%04x",c:byte()) end)..'"'
  end
  local function encode(v)
    if v==none or v==nil then return "null" end
    local t=type(v)
    if t=="boolean" then return tostring(v) end
    if t=="number" then return v>-math.huge and v<math.huge and tostring(v) or "null" end
    if t~="table" then return quote(str(v)) end
    local out={}
    if getmetatable(v)==arrTag then
      for i,x in ipairs(v) do out[i]=encode(x) end
      return "["..table.concat(out,",").."]"
    end
    for k,x in pairs(v) do out[#out+1]=quote(str(k))..":"..encode(x) end
    return "{"..table.concat(out,",").."}"
  end
  local function walk(seq,visit,limit)
    if not seq then return end
    try(function()
      if type(seq)=="table" and not seq.GetEnumerator then
        local n=0
        for k,v in pairs(seq) do
          n=n+1
          if n>(limit or 64) then break end
          if try(visit,v,k)==false then break end
        end
      else
        local e=seq:GetEnumerator()
        for i=1,limit or 64 do
          if not e:MoveNext() or try(visit,e.Current,i)==false then break end
        end
      end
    end)
  end
  local flags=try(function() return CS.System.Enum.ToObject(typeof(CS.System.Reflection.BindingFlags),20) end)
  local cache,seen={},{}
  local function members(typ)
    local name=getv(typ,"FullName") or getv(typ,"Name")
    if not name then return {} end
    if cache[name] then return cache[name] end
    local list={}
    for _,kind in ipairs({"GetProperties","GetFields"}) do
      local seq=flags and call(typ,kind,flags) or call(typ,kind)
      walk(seq,function(m)
        if #list>=64 then return false end
        local key=getv(m,"Name")
        local prop=kind=="GetProperties"
        local getter=prop and call(m,"GetGetMethod")
        if not key or getv(getter or m,"IsStatic") or getv(m,"CanRead")==false then return end
        if prop and (getv(call(m,"GetIndexParameters"),"Length") or 0)>0 then return end
        list[#list+1]={key=key,m=m,prop=prop}
      end)
    end
    cache[name]=list
    return list
  end
  local schemas={}
  local budget=500000
  local function inspect(v,depth,primitive)
    local t=type(v)
    if t=="number" or t=="string" or t=="boolean" then return v end
    if t~="table" and t~="userdata" then return nil end
    if seen[v] or budget<=0 then return nil end
    local typ=call(v,"GetType")
    local name=getv(typ,"FullName") or getv(typ,"Name")
    if t=="userdata" or typ then
      local n=try(chiyo0.fpNumber,v)
      if n~=nil then return n end
      if getv(typ,"IsEnum") then return str(v) end
    end
    if primitive and depth>0 then return nil end
    if depth>=3 then return name and ("<"..name..">") or nil end
    budget=budget-1
    seen[v]=true
    local out={}
    if getv(v,"GetEnumerator") then
      out=array()
      walk(v,function(x) local value=inspect(x,depth+1) if value==nil then value=none end out[#out+1]=value end)
    elseif t=="table" and not typ then
      local n,dense=0,true
      walk(v,function(x,k)
        if type(k)~="string" and type(k)~="number" then return end
        local val=inspect(x,depth+1)
        if val~=nil then
          n=n+1
          if type(k)~="number" or k%1~=0 or k<1 then dense=false end
          out[k]=val
        end
      end)
      if dense and n>0 and #out==n then setmetatable(out,arrTag) end
    else
      out._type=name
      for _,desc in ipairs(members(typ)) do
        local mt=getv(desc.m,desc.prop and "PropertyType" or "FieldType")
        local tn=getv(mt,"Name") or ""
        if name then
          schemas[name]=schemas[name] or {}
          schemas[name][desc.key]=getv(mt,"FullName") or tn
        end
        -- Do not dereference arbitrary managed pointers or navigate game object graphs.
        local scalar=not mt or getv(mt,"IsPrimitive") or getv(mt,"IsEnum") or tn=="String"
          or tn:find("Fixed") or tn:find("^FP") or tn=="Fix64" or tn=="MyFloat" or desc.key=="coolTime"
        local nested=not primitive and depth<2 and (tn:find("^ConfigArray") or
          tn=="ConfigFormulaParams" or tn:find("^List") or getv(mt,"IsArray"))
        if scalar or nested then
          local x=getv(v,desc.key)
          if x==nil and scalar then
            if desc.prop then x=call(desc.m,"GetValue",v,nil)
            else x=call(desc.m,"GetValue",v) end
          end
          local value=try(inspect,x,depth+1,primitive)
          if value~=nil then out[desc.key]=value end
        end
      end
    end
    seen[v]=nil
    return out
  end
  local function snap(v,primitive) return try(inspect,v,0,primitive) end
  local function matches(s,words)
    if type(s)~="string" then return false end
    for w in words:gmatch("%w+") do if s:lower():find(w,1,true) then return true end end
    return false
  end
  local meta={schemas=schemas,templates=array(),types=array(),liveIds=array()}
  local data={meta=meta,liveHeroes={},skills={},buffs={},heroes={},skillLevels={},heroTables={}}
  local tpl=getv(_G,"L_GameTpl")
  local function template(k) return call(tpl,k) end
  local function row(tab,id)
    return call(tab,"getTplById",id) or getv(getv(tab,"data"),id)
  end
  local methods={}
  for _,obj in pairs({tpl,getv(try(getmetatable,tpl),"__index")}) do
    if type(obj)=="table" then
      for k in next,obj do
        if matches(k,"skill buff hero pet kibo star rank break talent element attr weapon tune over constel") and not methods[k] then
          methods[k]=true
          if #meta.templates<64 then meta.templates[#meta.templates+1]=k end
        end
      end
    end
  end
  local mm=try(function() return CS.Azur.Core.MMap end)
  local types={"ConfigTBuffElementParams"}
  local assembly=try(function() return typeof(mm.ConfigObject).Assembly end)
  walk(call(assembly,"GetTypes"),function(typ)
    local name=getv(typ,"Name")
    if getv(typ,"Namespace")=="Azur.Core.MMap" and matches(name,"skill buff element damage attr hero pet") then
      if #meta.types<64 then meta.types[#meta.types+1]=name end
      if name:match("^ConfigT.*ElementParams$") and name~=types[1] and #types<64 then types[#types+1]=name end
    end
  end,65536)
  local current=optional(function() return BigWorld.EntityManager.ControllingHeroEntity.entity.data end)
  meta.activeHero=getv(current,"configId")
  local ids={10101001,10101002,10101003,10101004,10101005,10101010,10101012,10101013,1010100113,10101026,10101027,10101042,10101049,
    19900101,19900110,19900112,19900113,19900122,19900801,19900802,19900810,19900812,19900813,19900822,19900842,
    50020601,50020603,50039901,50039902,508022,508051,50018502,50018503,50018504,
    10400110,10400112,10400113,1040010113,11200110,11200112,11200113,11200141,10800210,10800212,10800213}
  local slots={}
  for i=0,8 do slots[str(i)]=i end
  for _,k in ipairs({"Attack","Skill1","Skill2","UltraSkill","EvadeBack","EvadeAttack","Jump","Block"}) do
    slots[k]=try(number,getv(BigWorld.ESkillSlotType,k))
  end
  walk(try(function() return CS.System.Enum.GetNames(typeof(BigWorld.ESkillSlotType)) end),function(k)
    slots[k]=try(number,getv(BigWorld.ESkillSlotType,k))
  end)
  local live=try(liveHeroes) or {}
  if meta.activeHero then live[meta.activeHero]=current end
  for id,d in pairs(live) do
    meta.liveIds[#meta.liveIds+1]=id
    local h={configId=id,aliveProperty=snap(getv(d,"aliveProperty"),true),existElements=array(),skills={}}
    h.propertyComponent=snap(getv(d,"propertyComponent"),true)
    data.liveHeroes[id]=h
    walk(getv(getv(d,"elementProperty"),"existElements"),function(el)
      local e=snap(el,true) or {}
      for _,k in ipairs({"elementConfigId","numberLayers","duration","totalTime","remainingTime"}) do
        e[k]=snap(getv(el,k)) or e[k]
      end
      h.existElements[#h.existElements+1]=e
    end)
    for k,i in pairs(slots) do
      local sk=call(getv(d,"skillProperty"),"GetSkillBySlot",i)
      local sid=getv(sk,"id")
      if type(sid)=="number" and sid>0 then
        ids[#ids+1]=sid
        h.skills[k]={id=sid,fields=snap(sk,true),coolDown=snap(getv(sk,"coolDown"),true)}
      end
    end
  end
  local api=getv(BigWorld,"SkillConfigManager")
  local skillTpl,buffTpl=template("getSkillTpl"),template("getBuffTpl")
  local skillCount,buffCount=0,0
  local store=getv(_G,"L_HeroStore")
  local heroTpl=template("getHeroTpl")
  local function rows(t)
    return getv(t,"data") or getv(t,"_data") or call(t,"getData")
  end
  local function keys(t)
    local out=array()
    for _,o in pairs({t,getv(try(getmetatable,t),"__index")}) do
      if type(o)=="table" then for k in next,o do
        if type(k)=="string" and #out<160 then out[#out+1]=k end
      end end
    end
    return out
  end
  data.owned={}
  meta.tables={}
  meta.storeKeys=keys(store)
  meta.attributes=keys(_G.L_AttributeManager)
  meta.manager=keys(_G.L_HeroManager)
  local function pause()
    if getv(mm,"ConfigUObjectTable") then coroutine.yield() end
  end
  local function addHero(t,id)
    id=tonumber(getv(t,"id") or id)
    if not id or id<100000 or id>=200000 or not t then return end
    local h={}
    for k in ("englishName mainElementld mainElementId subElement skillSystem passiveSkillList attackSkill gradeTemplate propertyId rarity"):gmatch("%S+") do h[k]=snap(getv(t,k)) end
    h.id=id
    h.name=call(heroTpl,"getName",t) or call(_G.L_WordsManager,"getText",getv(t,"name"))
    if type(h.name)~="string" then h.name=snap(getv(t,"name")) end
    data.heroes[id]={tpl=h}
  end
  walk(rows(heroTpl),addHero,4096)
  walk(call(store,"getAllHero"),function(h)
    local id=getv(h,"configId")
    if not id then return end
    if not data.heroes[id] then addHero(row(heroTpl,id),id) end
    data.owned[id]=snap(h)
    if data.heroes[id] then data.heroes[id].store=data.owned[id] end
  end,256)
  local roster={}
  for id in pairs(data.owned) do roster[#roster+1]=id end
  for id in pairs(data.liveHeroes) do if not data.owned[id] then roster[#roster+1]=id end end
  table.sort(roster)

  data.formations=array()
  local fm,fs=_G.L_FormationManager,_G.L_FormationStore
  meta.formationManager=keys(fm)
  meta.formationStore=keys(fs)
  local typesToRead={}
  for i=1,12 do typesToRead[i]=true end
  local function addType(id)
    if type(id)=="number" and id>=0 and id<=256 and id%1==0 then typesToRead[id]=true end
  end
  addType(call(fm,"getCurFormationType"))
  walk(getv(_G.L_FormationConst,"FormationType"),addType)
  local function preset(ft,idx)
    local pos=call(fm,"getAllPosData",ft,idx) or call(fs,"getAllPosData",ft,idx)
    local direct=call(fm,"getFormationPosData",ft,idx) or call(fs,"getFormationPosData",ft,idx)
    local slots=array()
    local used=false
    for i=1,4 do
      local entry=getv(pos,i)
      local guid=getv(entry,"hero_guid") or getv(direct,i)
      local slot={slot=i-1}
      if guid and str(guid)~="0" then
        local hero=call(store,"getHero",guid)
        slot.guid=str(guid)
        slot.heroId=getv(hero,"configId") or call(store,"getHeroConfigId",guid)
        used=true
        local pg=call(fm,"getFormationPosPetGuid",ft,idx,i)
        if not pg or str(pg)=="0" then pg=call(fs,"getFormationPosPetGuid",ft,idx,i) end
        if not pg or str(pg)=="0" then pg=getv(entry,"pet_guid") end
        if pg and str(pg)~="0" then
          local pet=call(_G.L_PetStore,"getPetItem",pg) or call(_G.L_PetStore,"getPet",pg)
          slot.pet={guid=str(pg),configId=getv(pet,"petId") or getv(pet,"id"),lv=getv(pet,"lv")}
        end
      end
      if i<4 or slot.guid then slots[i]=slot end
    end
    if used then
      local name=call(fm,"getFormationName",ft,idx) or call(fs,"getFormationName",ft,idx)
        or call(fm,"getTeamName",ft,idx)
      data.formations[#data.formations+1]={formationType=ft,index=idx,name=type(name)=="string" and name or nil,slots=slots}
    end
  end
  for ft in pairs(typesToRead) do
    for idx=1,10 do try(preset,ft,idx) end
    pause()
  end

  meta.matchedTplGetters=array()
  data.recommendedTeams={}
  data.abyssBuffs={}
  local discovered={}
  for _,obj in pairs({tpl,getv(try(getmetatable,tpl),"__index")}) do
    if type(obj)=="table" then for k in next,obj do
      if type(k)=="string" and k:match("^get") and matches(k,"recommend team formation strategy guide combo synergy abyss") and not discovered[k] then
        discovered[k]=true
        meta.matchedTplGetters[#meta.matchedTplGetters+1]=k
      end
    end end
  end
  table.sort(meta.matchedTplGetters)
  local function readTemplate(k)
    local t=template(k)
    if t then
      local group=matches(k,"abyss") and data.abyssBuffs or data.recommendedTeams
      local out={}
      group[k]=out
      local raw=rows(t) or call(t,"getAllData")
      if type(raw)=="table" then
        -- Some table proxies expose sparse IDs only through __pairs.
        local n=0
        for id,v in pairs(raw) do
          out[str(id)]=snap(v)
          n=n+1
          if n%32==0 then pause() end
          if n>=300 then break end
        end
      else
        for id=1,300 do
          local v=row(t,id)
          if v then out[id]=snap(v) end
          if id%40==0 then pause() end
        end
      end
      pause()
    end
  end

  meta.unavailableTemplates=array()
  for _,k in ipairs(meta.matchedTplGetters) do
    if not pcall(readTemplate,k) then meta.unavailableTemplates[#meta.unavailableTemplates+1]=k end
  end
  meta.globals=array()
  meta.methods=array()
  meta.stores={}
  for k,v in pairs(_G) do
    if matches(k,"store manager attr weapon equip soul access suit set buff skill hero property formula battle") then
      meta.globals[#meta.globals+1]=k
      if matches(k,"soul access hero property attr equip rune petstore") then meta.stores[k]=keys(v) end
    end
  end
  for _,obj in pairs({tpl,getv(try(getmetatable,tpl),"__index")}) do
    if type(obj)=="table" then for k in next,obj do
      if matches(k,"attr prop weapon soul access suit set over tune reson react elem formula damage abyss monster enemy skill buff grade rank talent battle") then
        meta.methods[#meta.methods+1]=k
      end
    end end
  end
  local levelTpl=template("getSkillLevelTpl")
  for k in pairs(methods) do
    if k:match("^get%w+Tpl$") and (matches(k,"skill") or k:match("^getHero") or k=="getTalentRankTpl") then
      local t=template(k)
      local info={keys=keys(t),kind=type(t),rawKeys=array(),methods=array()}
      if type(t)=="table" then
        for key in next,t do
          if #info.rawKeys>=48 then break end
          info.rawKeys[#info.rawKeys+1]=str(key)
        end
      end
      for method in ("getData getTplById getTplBySkillId getSkillLevelInfo getTplBySkillIdAndLevel getSkillLevel getLevel getSkillId getSkillDescribe getTplListBySkillId getAllData getTplByLevel getTplByGroupId getTplBySkillIdAndLv getTplByIdAndLevel getTplBySkillIdAndLvId getTplBySkillIdAndLevelId getSkillLevelTpl getTplBySkillIdAndSkillLevel getSkillLevelData getSkillLevelDescribe getSkillLevelById getSkillLevelBySkillId getSkillLevelConfig getSkillData getSkillInfo getSkillDesc getSkillDescribeParam getSkillParam getTplByHeroId getTplByGrade getTplByRank getTplBySkillLevel getTplByHeroIdAndLevel getSkillLevelList getSkillLevelByLevel getTplByIdAndLv"):gmatch("%S+") do
        if type(getv(t,method))=="function" then info.methods[#info.methods+1]=method end
      end
      if matches(k,"skill") then
        info.probes={}
        for _,key in ipairs({10300212,1030021201,103002121,10300212001,103002,1}) do
          info.probes[key]=snap(call(t,"getTplById",key,1) or getv(rows(t),key))
        end
      end
      meta.tables[k]=info
      walk(rows(t),function(v,key) info.sample={key=str(key),value=snap(v)} end,1)
      if not info.sample and type(getv(t,"getTplById"))=="function" then
        for _,id in ipairs({10300212,103002,1,1001,101,4001,401,90}) do
          local value=snap(row(t,id))
          if value then info.sample={key=id,value=value} break end
        end
      end
      pause()
    end
  end
  local generic=try(function() return xlua.get_generic_method(mm.ConfigObject,"TryReadAs") end)
  local function timeline(cfg)
    local out=array()
    walk(cfg.skillPlayers,function(p)
      local x={behaviors=array(),hitCount=0,elementIds=array(),frames=snap(p.frameCountDict)}
      local counts={}
      for _,r in ipairs(x.frames or {}) do
        if r.key then counts[r.key]=r.frameCount end
      end
      x.frames=counts x.totalFrames=counts[0]
      out[#out+1]=x
      walk(p.skillTrackDatas,function(tid)
        local track=generic(mm.ConfigBehaviorlineTrackControlData)(mm.ConfigUObjectTable.GetConfigObject(tid))
        walk(track.behaviorlineControl,function(line)
          walk(line.behaviorList,function(bid)
            local raw=mm.ConfigUObjectTable.GetConfigObject(bid)
            local kind=str(raw.runtimeType):match("([%w_]+):") or str(raw.runtimeType)
            local hit=matches(kind,"injecttotarget injecttoown createbullet independentskill")
            if not hit and kind~="ConfigEventBridgeBehaviorData" then return end
            local b=generic(mm[kind])(raw)
            local f=b.startFrame
            if hit then
              x.hitCount=x.hitCount+1
              x.lastHitFrame=math.max(x.lastHitFrame or 0,f+b.frameCount)
              local first=#x.elementIds+1
              local event={kind=kind,startFrame=f,endFrame=f+b.frameCount,elementIds=array(),bulletId=snap(getv(b,"bulletId")),skillId=snap(getv(b,"skillId"))}
              x.behaviors[#x.behaviors+1]=event
              event.shootTemplateIds=snap(getv(b,"shootTemplateIds"))
              event.independentSkillGroup=snap(getv(b,"independentSkillGroup"))
              local eid=getv(b,"elementId") or getv(b,"elementConfigId")
              if eid then x.elementIds[#x.elementIds+1]=eid end
              for _,key in ipairs({"elementBaseDatas","toOwnElementBaseDatas","elementIdDatas","toOwnElementDatas"}) do
                walk(getv(b,key),function(ref)
                  local obj=mm.ConfigUObjectTable.GetConfigObject(ref)
                  local rt=str(obj.runtimeType):match("([%w_]+):") or str(obj.runtimeType)
                  if not rt:match("^Config%w*Element%w*") then return end
                  local item=generic(mm[rt])(obj)
                  local id=getv(item,"elementId") or getv(item,"elementConfigId") or getv(item,"id")
                  if type(id)=="number" and id>0 then x.elementIds[#x.elementIds+1]=id end
                  meta.elementExamples=meta.elementExamples or {}
                  if not meta.elementExamples[rt] then meta.elementExamples[rt]=snap(item,true) end
                end)
              end
              for i=first,#x.elementIds do event.elementIds[#event.elementIds+1]=x.elementIds[i] end
              meta.examples=meta.examples or {}
              if not meta.examples[kind] then meta.examples[kind]=snap(b) end
            elseif str(b.bridge):find("InterruptSkill") then
              x.interruptFrame=math.min(x.interruptFrame or f,f)
            elseif str(b.bridge):find("ContinuousAttack") and f<(x.continuousFrame or math.huge) then
              x.continuousFrame=f x.skillId=b.skillId x.skillIndex=b.skillIndex
            end
          end,256)
        end)
      end,256)
    end)
    return out
  end
  for _,key in ipairs({"getHeroGradeTpl","getHeroRankTpl","getHeroLevelTpl","getTalentRankTpl"}) do
    local t=template(key)
    local group={}
    data.heroTables[key]=group
    if key=="getHeroGradeTpl" or key=="getTalentRankTpl" then
      local misses=0
      for i=1,1024 do
        local v=row(t,i)
        misses=v and 0 or misses+1
        if misses>16 then break end
        local id=getv(v,"heroId")
        if id and data.heroes[id] then
          group[id]=group[id] or array()
          table.insert(group[id],snap(v))
        end
        if i%24==0 then pause() end
      end
    elseif t then
      for id,h in pairs(data.owned) do
        group[id]=snap(row(t,key=="getHeroLevelTpl" and h.lv or id))
      end
    end
    pause()
  end
  local function skill(id)
    if data.skills[id] then return end
    local cfg=try(function() return api.GetById(id) end)
    local entry={tpl=snap(row(skillTpl,id))}
    if cfg and getv(cfg,"isValidConfig")~=false then
      entry.config=snap(cfg)
      entry.timeline=try(timeline,cfg)
    end
    if next(entry) then data.skills[id]=entry skillCount=skillCount+1 end
  end
  for _,id in ipairs(ids) do skill(id) pause() end
  for _,id in ipairs(roster) do
    local h=data.heroes[id] or {tpl={}}
    for _,sid in ipairs(h.tpl.passiveSkillList or {}) do skill(sid) end
    local levels=h.store and h.store.systemSkillLevel or {}
    for i,sid in ipairs(h.tpl.skillSystem or {}) do
      skill(sid)
      local lv=levels[i] or 1
      local function lookup(l)
        return snap(call(levelTpl,"getTplByIdAndLevel",sid,l) or call(levelTpl,"getTplBySkillIdAndLevel",sid,l) or call(levelTpl,"getSkillLevelInfo",sid,l)
          or call(levelTpl,"getTplBySkillId",sid,l) or call(levelTpl,"getTplById",sid,l)
          or row(levelTpl,sid*100+l) or row(levelTpl,sid*1000+l) or row(levelTpl,sid*10+l))
      end
      local function description(l)
        local value=call(levelTpl,"getTplByIdAndLevel",sid,l)
        return snap(call(levelTpl,"getSkillDescribe",value or sid,l))
      end
      data.skillLevels[sid]={base=lookup(1),level=lv,owned=lookup(lv),
        baseDescription=description(1),ownedDescription=description(lv)}
    end
    pause()
    for i=1,99 do
      local sid=id*100+i
      skill(sid)
      if i%10==0 then pause() end
    end
    skill(id*10000+113)
  end
  for _,kind in ipairs({"ChangeProperty","Damage","DotDamage"}) do types[#types+1]="ConfigT"..kind.."ElementParams" end
  local readers={}
  for _,name in ipairs(types) do readers[name]=try(generic,getv(mm,name)) end
  local done={}
  local refs={}
  local function element(id,explicit)
    if done[id] then return end
    done[id]=true
    local raw=refs[id] or try(function() return api.GetElement(id) end)
    refs[id]=nil
    local valid=raw and getv(raw,"isValid")~=false
    if not valid and not explicit then return end
    local entry={tpl=snap(row(buffTpl,id))}
    if valid then
      entry.raw=snap(raw,true) or {}
      entry.raw.runtimeType=str(getv(raw,"runtimeType"))
      for _,name in ipairs(types) do
        if entry.raw.runtimeType:find(name,1,true) or (entry.raw.runtimeType=="nil" and name=="ConfigTBuffElementParams") then
        local obj=try(readers[name],raw)
        if obj and getv(obj,"isValidConfig")~=false then
          local values=snap(obj)
          if type(values)=="table" and count(values)>(values._type and 1 or 0) then
            entry.params=values entry.paramsType=name
            entry.children=array()
            local function link(ref,source)
              local child=mm.ConfigUObjectTable.GetConfigObject(ref)
              if not child or child.isValid==false then return end
              local rt=str(child.runtimeType):match("([%w_]+):") or str(child.runtimeType)
              if readers[rt] then
                local item=readers[rt](child)
                local cid=getv(item,"elementConfigId") or getv(item,"elementId") or getv(item,"id")
                if type(cid)=="number" and cid>0 then
                  entry.children[#entry.children+1]={id=cid,kind=rt,source=source}
                  if not done[cid] then refs[cid]=child end
                end
              end
            end
            walk(getv(obj,"injectElementDataList"),function(ref) link(ref,"injectElementDataList") end)
            for _,fieldName in ipairs({"triggerEffectList","finishEffectList","zeroEffectList","baseEffectParams"}) do
              walk(getv(obj,fieldName),function(effect)
                local uid=getv(effect,"targetElementUID")
                if uid and getv(uid,"isValid")==true then link(uid,fieldName) end
              end)
            end
            break
          end
        end
      end
    end
    end
    if next(entry) then data.buffs[id]=entry buffCount=buffCount+1 end
  end
  for _,id in ipairs({104001000,108002157,199008407,101003215,103002000,101010598}) do element(id,false) end
  for _,id in ipairs(roster) do
    for i=0,600 do element(id*1000+i,false) if i%24==0 then pause() end end
  end
  for _,base in ipairs({17002000,500206000,500260000,500220000,500558000}) do
    for i=0,(base==17002000 and 399 or 20) do element(base+i,false) if i%24==0 then pause() end end
  end
  data.heroBuilds={}
  data.propertyMap={}
  data.formulas={}
  local pending={}
  local function collect(t,depth)
    if type(t)~="table" or depth>5 then return end
    for k,v in pairs(t) do
      if type(v)=="number" and v>=10000000 and v<1000000000 and v%1==0 and not str(k):find("Offset") then pending[v]=true
      elseif type(v)=="table" then collect(v,depth+1) end
    end
  end
  for _,k in ipairs({"L_HeroStore","L_HeroManager","L_AttributeManager","L_SoulEssenceStore","L_AccessoryStore","L_RuneStore","L_PetStore","C_AttributeManager","C_HeroManager","C_AccessoryMgr","C_SoulEssenceMgr","C_RuneStore"}) do
    local t=_G[k]
    local info={keys=keys(t),methods=array(),kind=type(t)}
    meta.stores[k]=info
    local typ=call(t,"GetType") or try(function() return typeof(t) end)
    info.typeName=getv(typ,"FullName")
    info.probes=array()
    for name in ("getsoulessenceItem GetSoulEssence GetSoulEssenceByGuid GetSoulEssenceData GetSoulEssenceInfo getAccessory GetAccessory GetAccessoryByGuid GetAccessoryData GetAccessoryInfo GetHeroPropertyMap GetHeroAllProperty GetHeroAttribute GetHeroAttributes GetHeroProperty GetHeroAttr"):gmatch("%S+") do
      if type(getv(t,name))=="function" then info.probes[#info.probes+1]=name end
    end
    walk(call(typ,"GetMethods",flags) or call(typ,"GetMethods"),function(method)
      if not method.Name:match("^Get") and not method.Name:match("^get") then return end
      local args=array()
      walk(method:GetParameters(),function(a) args[#args+1]=a.ParameterType.Name end)
      info.methods[#info.methods+1]=str(method.Name).."("..table.concat(args,",")..")"
    end,512)
    pause()
  end
  for _,k in ipairs({"getBattleInfoTpl","getUnitPropertyTpl","getElementTypeTpl","getTowerBattleTpl","getEnemyTpl","getDungeonEnemyTpl","getEnemyPackTpl","getMonsterTpl","getBattleTpl","getAccessorySetTpl","getSoulessenceTpl","getTalentRuneTpl"}) do
    local t=template(k)
    local group={}
    data.formulas[k]=group
    for _,id in ipairs({6853,6854,400122,1,1001}) do group[id]=snap(row(t,id)) end
    if k=="getBattleInfoTpl" or k=="getUnitPropertyTpl" or k=="getElementTypeTpl" then
      for id=1,400 do
        local v=row(t,id)
        if v then
          local item=snap(v)
          group[id]=item
          if k=="getBattleInfoTpl" and type(item)=="table" then
            local label=call(t,"getName",v) or call(t,"getShowName",v)
            if type(label)=="string" then item.label=label end
          end
        end
        if id%32==0 then pause() end
      end
    end
    pause()
  end
  local function gear(store,names,guid,tplName)
    local t=_G[store]
    for name in names:gmatch("%S+") do
      local v=call(t,name,guid)
      if v and type(v)~="boolean" then
        local id=getv(v,"accessoryId") or getv(v,"soulEssenceId") or getv(v,"configId") or getv(v,"confId") or getv(v,"configID") or getv(v,"id")
        local r=id and row(template(tplName),id)
        local set=getv(r,"setId")
        local result={value=snap(v),tpl=snap(r),via=name,configId=id}
        if tplName=="getAccessoryTpl" then
          result.attributes=snap(call(t,"getPackAtt",v))
          result.merged=snap(call(t,"getMergeAttDic",v))
          if set and set>0 then
            result.set=snap(row(template("getAccessorySetTpl"),set))
            result.setDescription=snap(call(t,"getSuitDescByAccConfigId",id))
            for _,pair in ipairs(result.set and result.set.skill or {}) do
              local sid=pair[2]
              local lv=call(levelTpl,"getTplByIdAndLevel",sid,1)
              if lv then data.skillLevels[sid]={base=snap(lv),baseDescription=snap(call(levelTpl,"getSkillDescribe",lv))} end
            end
          end
        end
        if tplName=="getSoulessenceTpl" then
          result.attributes=snap(call(t,"getAttListByGuid",guid))
          result.exclusive=snap(call(t,"getExclusiveSkill",id,getv(v,"star")))
          result.skillEntry=snap(call(t,"getSkillEntry",id,getv(v,"star"),false))
          result.rank=snap(row(template("getSoulessenceRankTpl"),id))
          result.effects=snap(row(template("getSoulessenceValueTpl"),id))
        end
        return result
      end
    end
  end
  for _,id in ipairs(roster) do
    local h=data.owned[id]
    if h then
      local b={hero=h,accessories={},runes={},live=data.liveHeroes[id],panels={}}
      data.heroBuilds[id]=b
      local hero=call(store,"getHero",h.guid)
      for _,k in ipairs({"L_AttributeManager","L_HeroManager","L_HeroStore"}) do
        for name in ("getHeroAllProperty getHeroProperty getHeroAttr getHeroAttributes getHeroAttribute getHeroAllAttr getHeroBattleProperty getHeroAttributeList getHeroAttrList"):gmatch("%S+") do
          local result=call(_G[k],name,h.guid)
          if result then b.panels[name]=snap(result) end
        end
      end
      b.computed={}
      for _,attr in ipairs({1,3,5,7,8,229,125,126,127,128,129,130,51,52,53,54,55,56,57,58,59}) do
        b.computed[attr]=snap(call(_G.C_AttributeManager,"GetAttValueByHeroGuid",h.guid,attr))
      end
      local panel=call(store,"getHeroPropertyMap",h.guid)
      if type(panel)=="table" then
        local vals={}
        walk(panel,function(v,k) vals[str(k)]=snap(v) end,512)
        b.panels.store=vals
      else b.panels.store=snap(panel) end
      if panel and getv(panel,"GetEnumerator") then
        local vals={}
        walk(panel,function(pair) vals[str(pair.Key)]=snap(pair.Value) end,512)
        b.panels.values=vals
      end
      b.soul=gear("C_SoulEssenceMgr","getsoulessenceItem GetSoulEssence GetSoulEssenceByGuid GetSoulEssenceData GetSoulEssenceInfo",h.soulEssenceGuid,"getSoulessenceTpl") or gear("L_SoulEssenceStore","getSoulEssence getSoulessence getSoulEssenceByGuid getSoulEssenceData getSoulEssenceItem",h.soulEssenceGuid,"getSoulessenceTpl")
      for _,guid in ipairs(h.accessoryGuidList or {}) do
        b.accessories[guid]=gear("C_AccessoryMgr","getAccessory GetAccessory GetAccessoryByGuid GetAccessoryData GetAccessoryInfo",guid,"getAccessoryTpl") or gear("L_AccessoryStore","getAccessory getAccessoryByGuid getAccessoryData getAccessoryItem",guid,"getAccessoryTpl")
      end
      for _,rid in ipairs(h.runeIds or {}) do b.runes[rid]=snap(row(template("getTalentRuneTpl"),rid)) end
      b.pet=gear("L_PetStore","getPetItem getPet getPetByGuid",h.petId,"getPetTpl")
      collect(b.soul,0)
      collect(b.accessories,0)
      collect(b.runes,0)
      collect(b.pet,0)
      if data.heroes[id] then collect(data.heroes[id].tpl.passiveSkillList,0) end
    end
    pause()
  end
  for id in pairs(pending) do
    if not data.skills[id] and id<100000000 then
      skill(id)
      pause()
    end
  end
  for _,v in pairs(data.skills) do
    for _,x in ipairs(v.timeline or {}) do for _,id in ipairs(x.elementIds) do pending[id]=true end end
  end
  for _,v in pairs(data.skillLevels) do collect(v.base,0) end
  local function abyssIds(v,depth)
    if depth>8 then return end
    if type(v)=="table" then
      for k,x in pairs(v) do abyssIds(k,depth+1) abyssIds(x,depth+1) end
    elseif type(v)=="string" or type(v)=="number" then
      for id in str(v):gmatch("1700%d%d%d%d") do pending[tonumber(id)]=true end
    end
  end
  abyssIds(data.abyssBuffs,0)
  for _,id in ipairs({17002100,17002200,17002300}) do pending[id]=true end
  local queue,queued={},{}
  local function enqueue(id,depth)
    if not queued[id] then
      queued[id]=true
      queue[#queue+1]={id,depth}
    end
  end
  for id in pairs(pending) do enqueue(id,0) end
  for id in pairs(data.buffs) do enqueue(id,0) end
  local cursor=1
  while cursor<=#queue and cursor<=40000 do
    local id,depth=table.unpack(queue[cursor])
    if not done[id] or (not data.buffs[id] and refs[id]) then
      done[id]=nil
      element(id,false)
    end
    local e=data.buffs[id]
    if e then
      if depth<6 then
        for _,c in ipairs(e.children or {}) do enqueue(c.id,depth+1) end
      end
      local a=e.params and e.params.attributeID
      if type(a)=="string" then
        local label,num=a:match("^(.-): (%d+)$")
        if num then data.propertyMap[num]={name=label} end
      end
    end
    if cursor%40==0 then pause() end
    cursor=cursor+1
  end
  meta.graphTruncated=cursor<=#queue
  -- Keep decoded MMap roots distinct from discovered Lua template rows.
  local trees={}
  data.abyssBuffs.elementTrees=trees
  for id,e in pairs(data.buffs) do
    if str(id):match("^1700%d%d%d%d$") and e.paramsType=="ConfigTBuffElementParams" then
      local tree={ids=array(),propertyChanges=array(),missing=array()}
      trees[id]=tree
      local seen={}
      local function visit(key,depth)
        if depth>6 or seen[key] then return end
        seen[key]=true
        local node=data.buffs[key]
        if not node then tree.missing[#tree.missing+1]=key return end
        tree.ids[#tree.ids+1]=key
        if node.paramsType=="ConfigTChangePropertyElementParams" then
          tree.propertyChanges[#tree.propertyChanges+1]=key
        end
        for _,child in ipairs(node.children or {}) do visit(child.id,depth+1) end
      end
      visit(id,0)
    end
  end
  for id,v in pairs(data.formulas.getBattleInfoTpl) do
    data.propertyMap[str(v.attrVal or id)]={name=v.attrID,label=v.label,isRatio=v.isRatio,isCalRatio=v.isCalRatio,showType=v.showType}
  end
  meta.truncated=budget<=0
  data.elements=data.buffs
  data.buffs=nil
  data.skillHits={}
  for id,v in pairs(data.skills) do data.skillHits[id]=v.timeline end
  local chunks={"{"}
  for k,entries in pairs(data) do
    if #chunks>1 then chunks[#chunks+1]="," end
    local sequence=getmetatable(entries)==arrTag
    chunks[#chunks+1]=quote(k)..(sequence and ":[" or ":{")
    local i=0
    for id,v in (sequence and ipairs or pairs)(entries) do
      chunks[#chunks+1]=(i>0 and "," or "")..(sequence and "" or quote(str(id))..":")..encode(v)
      i=i+1
      if i%40==0 then pause() end
    end
    chunks[#chunks+1]=sequence and "]" or "}"
  end
  chunks[#chunks+1]="}"
  local payload=table.concat(chunks)
  local path=paths.root.."logs/universal_formula_tables.json"
  if not io or not io.open then error("io.open unavailable",0) end
  local file,err=io.open(path,"wb")
  assert(file,err)
  local ok,written=pcall(function() return file:write(payload) end)
  local closed=file:close()
  assert(ok and written and closed,"snapshot write failed")
  return string.format("saved %d bytes skills=%d buffs=%d live=%d",#payload,skillCount,buffCount,#meta.liveIds)
end


local M={}
function M.configure(options)
  local wasEnabled=cfg and cfg.enabled
  local dir=options.pluginDir
  if type(dir)=="string" and dir~="" then
    dir=dir:gsub("\\","/"):gsub("/+$","").."/"
  else dir=nil end
  if dir~=paths.pluginDir then
    paths.pluginDir,paths.roots,paths.probed=dir,nil,nil
    paths.authoritative=false
    paths.root="Cabbird/"
    if dir and io and io.open then
      local ok,f=pcall(io.open,dir.."manifest.json","rb")
      if ok and f then
        f:close()
        paths.authoritative=true
        paths.root=dir:match("^(.*/)[Pp]lugins/[^/]+/$") or dir
      end
    end
    reloadPlan=true
  end
  cfg=options
  if not cfg.enabled then lastBlock=nil state={phase=0}
  elseif not wasEnabled then reloadPlan=true end
  return "configured"
end
local lastError
function M.tick(fresh)
  if fresh then coop.locked=false end
  if not cfg.enabled then lastBlock=nil return "0","" end
  logs,fault={},nil
  if reloadPlan or (fresh and not paths.checked) then
    paths.checked=true
    paths.enabled=paths.diagnostics()
    if not paths.enabled then dumpJob=nil end
    paths.request=paths.enabled
  end
  if paths.request and not dumpJob then
    paths.request=false
    dumpJob=coroutine.create(function()
      local ok,result=pcall(dumpUniversalFormulaTables)
      if not ok then error(result,0) end
      return result
    end)
  end
  if dumpJob then
    local ok,msg=coroutine.resume(dumpJob)
    if not ok or coroutine.status(dumpJob)=="dead" then
      dumpJob=nil
      logs[#logs+1]=(ok and "ITeam1Dump: " or "WTeam1Dump: ")..(optional(function() return tostring(msg) end) or "failed").." path="..paths.root.."logs/universal_formula_tables.json"
    end
  end
  if fresh or reloadPlan then
    reloadPlan=false
    genericRunner.load()
    local ok,result=pcall(readPlan)
    rotation=ok and result or defaults
    cache={}
    genericRunner.anyOpenWorldPlan=genericRunner.openWorld(rotation)
    if ok and not result then
      logs[#logs+1]="Irotation_plan.json: using built-in defaults"
    else
      logs[#logs+1]="Irotation_plan.json "..(ok and "loaded" or
        ("fallback ("..tostring(result):gsub("%c"," "):sub(1,180)..")"))..
        " name="..(rotation.name or "custom").." finisher="..rotation.finisherStep.." burst="..rotation.burstStep
    end
  end
  if state.phase==0 then genericRunner.jointTarget,genericRunner.jointTries,genericRunner.jointAt,genericRunner.wpRecovering=nil,0,0,false end
  genericRunner.breakCombine=false
  wp,broken,targetId=nil,nil,nil
  if fresh or state.phase==0 then pinned=nil end
  if fresh then state={phase=0} end
  local details=""
  local engaged=state.phase~=0
  local ok,err=pcall(function()

    local abyss=optional(function() return CS.Lens.Gameplay.Modules.Azur.AzurWorld.abyssMgr.isInAbyss end)==true
    local inDungeon=abyss or optional(function() return CS.Lens.Gameplay.Modules.Azur.AzurWorld.DungeonMgr:CheckIsDungeonScene() end)==true
    if not inDungeon then coop.locked=false end
    if not inDungeon and not genericRunner.anyOpenWorldPlan then
      if lastBlock=="not_in_dungeon" and state.phase==0 then return end
      cache={}
      return blocked("not_in_dungeon","inDungeon=false")
    end
    now=gameTime()
    local h,d=controlledHero()
    if not h then cache={} return blocked("no_control","") end
    activeData=d
    local b=BigWorld.BattleManager
    local kibo,inB,boss=b.IsInKiBoBattle(),b.IsInBattle(h),b.IsInBossBattle()
    local hp=number(get(get(d,"aliveProperty"),"hp"))
    if state.phase==0 then
      local reason=kibo==true and "kibo" or kibo~=false and "kibo_unknown"
        or not hp and "hp_unknown" or hp<=0 and "hp<=0"
        or (boss~=true and inB~=true and "not_in_battle")
      if reason then
        if lastBlock~=reason then cache={} return blocked(reason,"idle") end
        return
      end
    end
    local id=number(d.configId)
    local f=cache.formation
    if not f or f.id~=id or f.abyss~=abyss or f.dungeon~=inDungeon or not f.map[id]
        or now<f.at or now-f.at>=0.5 then
      if f and (f.abyss~=abyss or f.dungeon~=inDungeon or not f.map[id]) then cache.scan=nil end
      local team,source,map=formation(abyss,d)
      map=map or {}
      local previous=genericRunner.currentKey
      local team2=genericRunner.route(map,inDungeon,id,liveHeroes)
      if previous~=genericRunner.currentKey then pinned,lastBlock,cache.scan=nil,nil,nil end
      local function slot(i) return team[i] and team[i].slot or "-" end
      f={id=id,abyss=abyss,dungeon=inDungeon,at=now,team=team,map=map,team2=team2,
         slots=string.format("%s %s %s",slot(1),slot(2),slot(3)),source=source}
      cache.formation=f
    end
    local selected=genericRunner.plan or (f.team2 and rotation)
    coop.enabled=inDungeon and not (selected and selected.options and selected.options.coopLock==false)
    local dist,scan=nearest(h,d,genericRunner.plan~=nil)
    if cache.scan~=f.scan then
      f.scan=cache.scan
      f.info=string.format("hero=%s dist=%.2f slots=%s %s %s",id,dist,f.slots,f.source,scan)
    end
    details=tostring(id).." / "..(dist<math.huge and string.format("%.2fm",dist) or "-").." / "..f.slots
    run(h,d,f.team,dist,f.info,f.map,inDungeon,f.team2,kibo,inB,boss,hp,abyss)
  end)
  if engaged and state.phase==0 then cache={} end
  activeData,bossData=nil,nil
  if not ok then
    fault=tostring(err)
    if cfg.enabled and state.phase==0 then blocked("fault",details)
    else state={phase="D"} end
  end
  if fault and fault~=lastError then logs[#logs+1]="W"..fault end
  lastError=fault
  if coop.enabled and coop.locked then details=details.." [Co-op]" end
  return state.phase..details,table.concat(logs,"\n")
end
function M.release()
  if rawget(_G,"CabbirdChiyoTeamAuto")==M then rawset(_G,"CabbirdChiyoTeamAuto",nil) end
  return "released",""
end
local previous=rawget(_G,"CabbirdChiyoTeamAuto")
if previous and type(previous.release)=="function" then pcall(previous.release) end
rawset(_G,"CabbirdChiyoTeamAuto",M)
return "installed"
