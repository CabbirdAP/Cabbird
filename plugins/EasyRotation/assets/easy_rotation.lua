-- EasyRotation game-side module. The EasyRotation plugin installs this chunk into the game's
-- xLua VM, passes the settings to CabbirdEasyRotation.configure when they change, and calls
-- CabbirdEasyRotation.tick once per Game frame while it is active.
-- All of the module's own timing is in ticks of game time (TICK_RATE per second), never in rendered frames, so
-- it behaves the same at any frame rate. The game's skill clock (curFrame, startFrame, endFrame) ran at the
-- same 60 per second in the live log, so a skill frame and a tick are the same length.
-- Every name below is a C# member read through xLua (generated wrapper, reflection, or
-- xlua.private_accessible), not layout data. A member that cannot be read is reported once and treated as nil.
local M = {}

local BigWorld = CS.Lens.Gameplay.Modules.BigWorld
local Time = CS.UnityEngine.Time
local TICK_RATE = 60

-- Compared between updates and printed in this order; the skill frame of each update is printed
-- with each change but never triggers one by itself.
local FIELDS = {
  "hero", "entity", "attackSkill", "lastNormal", "nextSlot",
  "slotSkill", "slotIndex", "slotSub",
  "cur", "curSlot", "curSub", "last", "state",
  "cont", "contGroup", "contIndex", "nextId", "nextIndex", "hp", "rebound", "reboundSkill",
}
local PENDING_TICKS = 30

local lines = {}
local reported = {}
local previous = nil
local normal = {}           -- [hero] = { [skillId] = true }: Attack-slot skill and its combo continuations
local pending = nil
local attackSlot = nil
local blockSlot = nil       -- ESkillSlotType.Countermeasures: the hero's block skill
local evadeSlot = nil       -- ESkillSlotType.Evade: the hero's dodge
local alertStart = nil      -- EAttackAlertType.Start, kept once read
-- A hit the block does not parry (unparryable hit or projectile, ground marker about to land) asks
-- for a dodge on this update; evade.wanted names what asked.
local evade = { wanted = nil, tick = nil }
-- The game's own pre-check of an incoming attack (an enemy skill's PreCheckBehavior, a bullet's
-- PreCollisionHit) marks the hero as inside its witch-time area (BaseData.IsInWitchTimeArea) before the
-- hit lands; a dodge while it is set is a perfect evade. { tick, from, dodged } while the hero is inside.
local witch = nil
-- A perfect evade (the game sets BaseData.InWitchTime for one update) starts a witch time of
-- BaseData.witchTimeLeftTime seconds. In the live log hits landed only in the first 5 ticks of a witch time,
-- where a second dodge cannot start yet, so every dodge request is held until it runs out; whatever is still
-- a threat then asks again.
local witchUntil = nil      -- tick the current witch time runs out
local holdNoted = false     -- the first dodge request each witch time holds is logged
-- A witch-time area whose dodge was held by a witch time and that ended before the witch time did: in the live
-- log an area's hit landed up to AREA_HIT_TICKS after the area ended. { from, out = ticks it began and ended, who }
local heldArea = nil
local AREA_HIT_TICKS = 15
-- Ticks beyond one that passed since the last update. Below TICK_RATE updates per second the next update can
-- come after a deadline has passed, so every lead is widened by this much.
local late = 0
local lastTick = nil
local LATE_CAP = 4          -- a longer stall does not make anything act earlier than this
local EVADE_GAP = 20        -- ticks between two auto dodges
-- EvadeState grants witch time only while its own timer is within BattleConfigData.dodgeWitchTimeFrame
-- ticks of the dodge; witch time then lasts dodgeWitchTimeDuration + witchTimeAttackExtendTime seconds
-- (BaseData.InWitchTime). Read once from the game: { window = ticks }; false when unreadable.
local dodgeCfg = nil
local MOVING_STEP = 0.1     -- m per tick above which a projectile counts as moving (its markers are then its path)
-- The user's options and the host's parry window, set by the host through M.configure.
local opt = {
  parryWindow = 0,   -- ticks the block skill's parry window lasts: the host's kParryWindowTicks, not a user option
  dodgeLead = 2,     -- ticks before the expected damage a dodge is cast, once per threat
  bulletReach = 1.0, -- metres beyond a projectile's own collision shape within which its course counts as a hit, and to which its arrival is timed
  markerFill = 0.95, -- a marker's fill (scanPercent) from which its hit is taken as imminent
  area = true, bullets = true, rings = true, markers = true, -- which threats ask for a dodge
  interrupt = false, -- a block or dodge may cut the hero's Skill1, Skill2 or UltraSkill short
  cancelHero = 0,    -- hero config ID whose normal attacks are dodge-cancelled (cancelAttack below); 0 for none
  chiyoSkill = false, -- Chiyo S0 auto Skill2 & mid-A3 refill state machine (chiyo0 below)
  quickCharge = false, -- charge skills are run forward to full charge (chargeAttack below)
  chargeOff = {},    -- [hero config ID] = true: quick charge leaves this hero alone
}
local blocking = false      -- this update may cast a block, and the hero has a block skill
local tracked = false       -- attacks were followed since the tracking state was last dropped
local skillSlots = {}       -- [slot] = name: ESkillSlotType Skill1, Skill2 and UltraSkill (星響, 星極): interrupted only with opt.interrupt
local windowSub = {}        -- [blockSkillId] = sub-skill index whose timeline opened the rebound (parry) window
local blockOf = {}          -- [hero] = block skill last seen running in the block slot
local autoTry = nil         -- auto block cast in flight: { tick, hp, opened, enemy, skill, hit }
-- An auto block's window is kept from dodges only until its hit is past (lead + PROTECT_SLACK ticks
-- after the cast); a projectile arriving later is dodged even with the window open.
local protectUntil = nil
local PROTECT_SLACK = 6
local leadNow = 0
local BLOCK_PENDING_TICKS = 3 -- a block cast this recently whose window has not opened yet is not cut by a dodge
local AUTO_WATCH_TICKS = 45 -- an auto block is judged by what happens this long after its cast
local alerts = {}           -- [enemy entity] = { skill, handle, hits, next, cast, at, ended } while it attacks
local hitsOf = {}           -- [enemy skill] = its hits { from, to } from the skill timeline (game config, read once)
local HIT_AFTER_TICKS = 4  -- a hit's area still counts this long after its step ends
local held = nil            -- block step an auto cast started: { block, sub, tick, started, opened }
local HELD_START_TICKS = 15 -- a cast whose block step has not started by then is forgotten
local colliderTimesOf = {}  -- [bullet config id] = ms of life at which its rules switch the damage collider on
local bulletWarnings = 0    -- followed projectiles whose own warning area holds the hero, this update
local bulletWarningIds = nil -- their ids, for the log
local bullets = {}          -- [bullet entity] = { owner, parryable, p = position, tick, near, threat, arrive, answered }
local BULLET_RANGE = 40     -- metres: bullets farther from the hero are not followed
-- Ground markers drawn by a monster or its projectile are dodged when the hero stands in one as its hit
-- comes, however far its centre is.
local bulletMarkers = {}    -- [bullet entity] = { list = markers, tries, first = tick first seen }
-- [enemy entity] = { skill, steps }: SkillEarlyWaringBehavior steps of the skill it is using. The steps are
-- that entity's own objects (each holds its live marker), so they are not shared between entities.
local skillMarkersOf = {}
local markerInside = {}     -- [marker description] = shape the hero stood in on the last update
local markerDodged = {}     -- [marker description] = tick a dodge was first asked for while the hero stands in it
-- A skill marker step is followed by the hit it warns of: the skill's InjectToTarget step starting
-- around the marker's end, which hits anyone in its area at any frame of its window. The marker's last
-- shape stands for that area until the window ends; without such a step, for POST_MARKER_TICKS.
local markerAfter = {}      -- [marker description] = { enemy, skill, to, untilFrame, shape }
local POST_MARKER_TICKS = 30
local HIT_LINK_BEFORE, HIT_LINK_AFTER = 5, 15 -- frames around a marker's end in which its hit step starts
local MARKER_MARGIN = 0.5   -- metres added around a marker for the hero's own size
local MARKER_SEARCH_TICKS = 10 -- ticks a projectile's markers are looked for after it is first seen
local privateOpened = false
local hostile = {}          -- [entity] = true: entities that sent an attack alert for one of their skills, while they or their projectiles exist
-- A module (re)load or a tracking reset loses the alerts of attacks already running; on the next scan the
-- monsters near the hero that are mid-skill are followed as if alerted, until that skill ends.
local reseed = true
local RESEED_RANGE = 25
local BULLET_NEAR = 6.0     -- metres: a parryable enemy bullet first seen this close is blocked at once
-- A bullet that reaches the hero without a measured approach (it moved sideways, hovered, or the
-- time between two reads was too short) is taken as arriving once it is this much beyond opt.bulletReach.
local BULLET_CLOSE_EXTRA = 1.0
-- metres per second: a bullet type configured no faster than this, whose collider is on from its first
-- tick, is a zone left on the ground. A dodge does not stop its contact hit and the dash can carry the
-- hero into the next one, so it is not dodged while it stays where it is.
local BULLET_STILL_SPEED = 0.01
-- A moving bullet that has the hero in its own warning area (a dodge there is a perfect evade, and its witch
-- time outlasts this) is dodged once it is this many ticks from reaching the hero by its own speed, not in
-- the last ticks before contact: the bullet's position advances in steps, so the last ticks cannot be timed.
-- Longer than a dodge's perfect window, so the dodge by its measured course can still follow when this one
-- was not perfect.
local WARNED_DODGE_TICKS = EVADE_GAP + 4
-- A bullet's block or dodge is retried this long after it became due, while a parry window still
-- open from an earlier attack or the gap between dodges holds it back.
local THREAT_RETRY_TICKS = 30
local BULLET_PAST_TICKS = 3  -- a dodge for a bullet on a measured course is dropped this long after it was due to arrive
local STUCK_TICKS = 90     -- an auto cast whose block step is still running this long after it is reported
local ALERT_GRACE = 10      -- ticks an alert is kept after its End
local PARRY_STOP_TICKS = 3 -- a parried enemy skill stopped within this many ticks of its hit in the live log
local slotResolved = false
local trace = false         -- verbose: state changes, actions and misses are logged only then

-- Each returned line starts with its log level: W warning, I info, T trace.
local function emit(level, format, ...)
  lines[#lines + 1] = level .. string.format(format, ...)
end

-- Verbose dumps (state changes, UI events): trace level, callers run only in verbose mode.
local function log(format, ...)
  emit("T", format, ...)
end

-- What the module did and how it ended (casts, parries, hits taken, state changes): info, verbose mode only.
-- What it follows on the way there (alerts, each projectile, markers, areas, timings) goes to detail: a fight
-- writes hundreds of those lines a minute.
local function note(format, ...)
  if trace then emit("I", format, ...) end
end

-- Actions repeated every block step or attack, and everything followed per entity: trace, verbose mode only.
local function detail(format, ...)
  if trace then emit("T", format, ...) end
end

-- Failures: a warning the first time per kind; repeats are info in verbose mode, until the same action
-- succeeds again (recovered) and the next failure of that kind is a warning once more.
local function warn(kind, format, ...)
  if reported[kind] then
    note(format, ...)
    return
  end
  reported[kind] = true
  emit("W", format, ...)
end

local function recovered(...)
  for _, kind in ipairs({ ... }) do reported[kind] = nil end
end

local function report(name, err)
  if not reported[name] then
    reported[name] = true
    emit("W", "read failed: %s: %s", name, tostring(err))
  end
end

local function get(object, name)
  if object == nil then return nil end
  local ok, value = pcall(function() return object[name] end)
  if ok then return value end
  report(name, value)
  return nil
end

-- Game time in seconds. Time.time is a 32-bit float, about half a tick coarse after a day of play;
-- timeAsDouble is the same clock in double precision.
local function gameTime()
  local ok, value = pcall(function() return Time.timeAsDouble end)
  if ok and type(value) == "number" then return value end
  return get(Time, "time")
end

local function invoke(object, name, ...)
  if object == nil then return nil end
  local count, args = select("#", ...), { ... }
  local ok, value = pcall(function() return object[name](object, table.unpack(args, 1, count)) end)
  if ok then return value end
  report(name, value)
  return nil
end

-- xLua hands enums over as userdata unless the enum is GC-optimised to a number.
local function number(value)
  if value == nil or type(value) == "number" then return value end
  local ok, result = pcall(function() return CS.System.Convert.ToInt32(value) end)
  if ok and type(result) == "number" then return result end
  ok, result = pcall(function() return value:GetHashCode() end)
  if ok and type(result) == "number" then return result end
  return nil
end

local function text(value)
  if value == nil then return nil end
  return tostring(value)
end

local function resolveAttackSlot()
  if not slotResolved then
    slotResolved = true
    attackSlot = number(get(BigWorld.ESkillSlotType, "Attack"))
    blockSlot = number(get(BigWorld.ESkillSlotType, "Countermeasures"))
    evadeSlot = number(get(BigWorld.ESkillSlotType, "Evade"))
    for _, name in ipairs({ "Skill1", "Skill2", "UltraSkill" }) do
      local slot = number(get(BigWorld.ESkillSlotType, name))
      if slot ~= nil then skillSlots[slot] = name end
    end
    note("ESkillSlotType.Attack = %s, Countermeasures = %s, Evade = %s", tostring(attackSlot), tostring(blockSlot), tostring(evadeSlot))
  end
  return attackSlot
end

local function controlledHero()
  local handle = get(BigWorld.EntityManager, "ControllingHeroEntity")
  if handle == nil or not invoke(handle, "IsValid") then return nil end
  local data = get(get(handle, "entity"), "data")
  if data == nil then return nil end
  return handle, data
end

local function snapshot(data)
  local s = {}
  s.hero = get(data, "configId")
  s.entity = get(data, "entityId")
  local property = get(data, "skillProperty")
  s.attackSkill = get(property, "attackSkillId")
  s.lastNormal = get(property, "lastCastNormalAttackId")
  s.nextSlot = get(property, "nextSkillSlot")
  if attackSlot ~= nil then
    local skill = invoke(property, "GetSkillBySlot", attackSlot)
    s.slotSkill = get(skill, "id")
    local player = get(skill, "skillPlayer")
    s.slotIndex = get(player, "skillIndex")
    s.slotSub = get(player, "currentSubSkillIndex")
  end
  if blockSlot ~= nil then s.blockSkill = get(invoke(property, "GetSkillBySlot", blockSlot), "id") end
  if evadeSlot ~= nil then s.evadeSkill = get(invoke(property, "GetSkillBySlot", evadeSlot), "id") end
  local sync = get(data, "skillSyncInfo")
  s.cur = get(sync, "curSkillId")
  s.curSlot = get(sync, "curSkillSlot")
  s.last = get(sync, "lastSkillId")
  s.state = text(get(sync, "skillState"))
  s.cont = get(sync, "inContinuousAttack")
  s.contGroup = get(sync, "nextContinuousAttackGroupId")
  s.contIndex = get(sync, "nextContinuousAttackGroupIndex")
  s.nextId = get(sync, "nextSkillId")
  s.nextIndex = get(sync, "nextSkillIndex")
  s.frame = get(sync, "curFrame")
  s.hp = get(get(data, "aliveProperty"), "hp")
  -- The just-block (rebound) window opened by the block skill's HeroReboundBehavior.
  s.rebound = get(sync, "isReboundTime")
  s.reboundSkill = get(sync, "curReboundSkillId")
  s.reboundCount = get(sync, "reboundCount")
  if s.cur ~= nil and s.cur ~= 0 then
    local current = invoke(property, "GetSkill", s.cur, false)
    s.curSub = get(get(current, "skillPlayer"), "currentSubSkillIndex")
  end
  return s
end

local function stamp(tick, now, s)
  return string.format("tick=%s t=%s skillFrame=%s", tostring(tick),
    type(now) == "number" and string.format("%.3f", now) or tostring(now), tostring(s.frame))
end

-- The block key as the game's input layer last saw it.
local function blockHeld()
  local key = get(CS.Lens.Framework.Managers.EInputKeyType, "EMainCountermeasures")
  if key == nil then return nil end
  local ok, value = pcall(CS.Lens.Framework.Managers.InputManager.GetKeyCache, key)
  if ok then return value end
  report("InputManager.GetKeyCache", value)
  return nil
end

-- The block skill's step whose timeline opens the rebound (parry) window; a cast starts that step.
local function learnWindow(s)
  if blockSlot ~= nil and s.curSlot == blockSlot and s.cur ~= nil and s.cur > 0 and s.rebound == true and s.curSub ~= nil then
    windowSub[s.cur] = s.curSub
  end
end

local function logChanges(before, s, tick, now)
  local parts = {}
  if before == nil or before.entity ~= s.entity then
    for _, key in ipairs(FIELDS) do parts[#parts + 1] = key .. "=" .. tostring(s[key]) end
    log("%s hero %s", stamp(tick, now, s), table.concat(parts, " "))
    return
  end
  for _, key in ipairs(FIELDS) do
    if before[key] ~= s[key] then
      parts[#parts + 1] = key .. " " .. tostring(before[key]) .. "->" .. tostring(s[key])
    end
  end
  if #parts > 0 then log("%s %s", stamp(tick, now, s), table.concat(parts, " ")) end
end

local function entityData(handle)
  if handle == nil or not invoke(handle, "IsValid") then return nil end
  return get(get(handle, "entity"), "data")
end

-- ConfigArray<T> has no exposed indexer; walk its enumerator.
local function each(array, visit)
  if array == nil then return end
  local ok, err = pcall(function()
    local enumerator, i = array:GetEnumerator(), 0
    while enumerator:MoveNext() do visit(i, enumerator.Current) i = i + 1 end
  end)
  if not ok then report("enumerate", err) end
end

-- UI events the game sends to the main player entity (EntityManager.MainPlayer, not the controlled
-- hero), the attack alert (EUIEventType.AttackAlertNotice) among them. The callback runs in the game's LateUpdate, so it only
-- queues; tick logs the queue with the tick each event arrived on. The registration lives in a
-- global so a reinstalled module removes the previous closure.
local UI_HOOK = "CabbirdEasyRotationUI"
local UI_IGNORED = { SwitchEnergyChange = true, SwitchCD = true, KiBoVersusCostChange = true }
local UI_QUEUE_LIMIT = 64  -- the closure outlives an unloaded plugin; nothing drains it then
local uiEvents = {}

local function unhookUI()
  local hook = rawget(_G, UI_HOOK)
  if hook == nil then return end
  rawset(_G, UI_HOOK, nil)
  local ok, err = pcall(function() hook.handler:RemoveUIEventHandler(hook.fn) end)
  if not ok then report("BaseHandler.RemoveUIEventHandler", err) end
  uiEvents = {}
end

local function onUIEvent(kind, args)
  local name = tostring(kind)
  local key = name:match("^(%a+)") or ""
  if UI_IGNORED[key] or #uiEvents >= UI_QUEUE_LIMIT or
     (not trace and key ~= "AttackAlertNotice") then return end
  local event = { kind = name, attack = key == "AttackAlertNotice" }
  pcall(function() event.tick = math.floor(gameTime() * TICK_RATE) end)
  pcall(function() event.args = args:GetType().Name end)
  pcall(function() event.source = args.entityId end)
  pcall(function() event.handle = args.entity end)
  if event.attack then pcall(function() event.alert = args.attackAlertType end) end
  uiEvents[#uiEvents + 1] = event
end

local function hookUI(s, tick, now)
  local player = get(BigWorld.EntityManager, "MainPlayer")
  if player == nil or not invoke(player, "IsValid") then return end
  local entity = get(player, "entity")
  local id = get(get(entity, "data"), "entityId")
  local hook = rawget(_G, UI_HOOK)
  if hook ~= nil and hook.module == M and hook.entity == id then return end
  unhookUI()
  local handler = get(entity, "handler")
  if handler == nil then return end
  local ok, err = pcall(function() handler:AddUIEventHandler(onUIEvent) end)
  if not ok then
    report("BaseHandler.AddUIEventHandler", err)
    return
  end
  rawset(_G, UI_HOOK, { handler = handler, fn = onUIEvent, entity = id, module = M })
  note("%s ui events hooked on main player entity %s", stamp(tick, now, s), tostring(id))
end

local function drainUI(s, tick, now)
  local queue = uiEvents
  if #queue == 0 then return queue end
  uiEvents = {}
  for _, e in ipairs(queue) do
    if trace then log("%s ui event %s args=%s source=%s at tick=%s", stamp(tick, now, s), e.kind, tostring(e.args),
      tostring(e.source), tostring(e.tick)) end
  end
  return queue
end

-- Reads a member without reporting a failure: for optional members of timeline steps.
local function peek(object, name, call)
  if object == nil then return nil end
  local ok, value = pcall(function() if call then return object[name](object) end return object[name] end)
  if ok then return value end
  return nil
end

local function stepKind(b)
  return peek(peek(b, "GetType", true), "Name")
end

local function describeStep(b)
  return string.format("%s [%s-%s]", tostring(stepKind(b)), tostring(peek(b, "startFrame")), tostring(peek(b, "endFrame")))
end

local RING_HIT_SLACK = 5    -- frames a hit may start after its ring ended
local function member(object, name)
  local value = peek(object, name)
  if value == nil then value = peek(object, "get_" .. name, true) end
  return value
end
-- The ring drawn before a boss hit is a game effect: pre_boss_attackhint_1 is the gold ring (the hit can
-- be parried), pre_boss_attackhint_2 the red one (it cannot), matched against the live log and video.
-- These are game asset names (data, compared as-is).
local function ringColor(b)
  local path = member(peek(b, "m_warningData"), "_effectPath")
  if type(path) ~= "string" then return nil end
  if path:find("pre_boss_attackhint_1", 1, true) then return "yellow" end
  if path:find("pre_boss_attackhint_2", 1, true) then return "red" end
  return nil
end
local function openPrivate()
  if privateOpened then return end
  privateOpened = true
  for _, name in ipairs({ "BulletEntity", "BulletLogicSystem", "BulletLogic", "BulletTriggerEarlyWarning", "SkillEarlyWaringBehavior",
    "InjectToTargetBehaviorV2", "InjectToTargetKeyFrameBehavior", "InjectToTargetElementBehavior", "BulletConditionHitInfo",
    "CreateBulletBehavior", "BulletData", "EventBridgeBehavior" }) do
    local kind = get(BigWorld, name)
    local ok, err = pcall(function() xlua.private_accessible(kind) end)
    if not ok then report("xlua.private_accessible " .. name, err) end
  end
end

-- A config vector (MyVector3, fixed point) reaches Lua as userdata whose text starts "(x, y, z)".
local function triple(value)
  local x, y, z = tostring(value):match("^%(([%-%d%.eE+]+), ([%-%d%.eE+]+), ([%-%d%.eE+]+)%)")
  x, y, z = tonumber(x), tonumber(y), tonumber(z)
  if x == nil or y == nil or z == nil then return nil end
  return { x, y, z }
end

local bulletShape          -- defined with the projectile code below
local configShape
-- Whether the damage of a hit step can be parried: the game's own flag on the damage elements the step
-- applies. nil when no damage element of the step can be read.
local readDamage = nil      -- ConfigObject.TryReadAs<ConfigTDamageElementParams>; false when it cannot be resolved
local function countered(b)
  if readDamage == nil then
    local ok, reader = pcall(function()
      local MMap = CS.Azur.Core.MMap
      return xlua.get_generic_method(MMap.ConfigObject, "TryReadAs")(MMap.ConfigTDamageElementParams)
    end)
    readDamage = ok and reader or false
    if not readDamage then report("ConfigObject.TryReadAs", reader) end
  end
  if not readDamage then return nil end
  local found = nil
  pcall(function()
    local objects = CS.Azur.Core.MMap.ConfigUObjectTable
    local walk = (peek(b, "m_injectToTargetElementDatas") or peek(b, "m_injectToTargetElementData")):GetEnumerator()
    while walk:MoveNext() do
      local damage = readDamage(objects.GetConfigObject(walk.Current))
      if peek(damage, "isValidConfig") == true then found = found or peek(damage, "useCountermeasures") == true end
    end
  end)
  return found
end
-- A hit is parried when the game says so; the gold ring decides only when that cannot be read.
local function canParry(hit)
  if hit.counter ~= nil then return hit.counter end
  return hit.ring == "yellow"
end
-- The area a hit step covers, from its key frames (game config): { lock, keys = { { frame, position, size } } }.
-- Only an InjectToTargetBehaviorV2 placed on its attacker and moving with it is understood. One placed
-- elsewhere, left behind (unFollow), bound to a bone or cast as a ray returns nil, and so does any other kind
-- of hit step: those keep the frame timing. Enum values are compared by their game names (data).
local function hitArea(b, kind)
  if kind ~= "InjectToTargetBehaviorV2" then return nil end
  if tostring(peek(b, "m_positionType")):match("^[^:]+") ~= "Self" or peek(b, "m_unFollow") ~= false
    or peek(b, "m_useRaycast") ~= false or (peek(b, "m_bindTransformName") or "") ~= "" then
    return nil
  end
  local area = { lock = tostring(peek(b, "m_lockType")):match("^[^:]+"), keys = {} }
  local ok = pcall(function()
    local walk = peek(b, "m_keyFrameData"):GetEnumerator()
    while walk:MoveNext() do
      local key = walk.Current
      local position, size = triple(peek(key, "position")), triple(peek(key, "size"))
      if position == nil or size == nil then error("key frame unread") end
      area.keys[#area.keys + 1] = { frame = peek(key, "frame"), position = position, size = size }
    end
  end)
  if not ok or #area.keys == 0 then return nil end
  return area
end

-- A skill step that creates projectiles (CreateBulletBehavior) is a hit when a projectile's damage collider is on
-- from its first tick: whoever stands inside it where it appears is hit at once, before the projectile can be seen
-- (live log: three such projectiles appeared at the boss with the hero 1.8 m away and each registered its hit on
-- its first tick). Returns the areas of those projectiles, attached to the enemy like a melee hit's, and whether
-- every one of them can be parried. The projectile's config comes from the game's own lookup by id.
local function spawnAreas(b)
  local data = peek(b, "m_data")
  local areas, parryable = {}, true
  each(peek(data, "bulletShootDataConfigs"), function(_, shot)
    if tostring(peek(shot, "positionType")):match("^[^:]+") ~= "Self" then return end
    local offset = peek(shot, "shootOffset")
    local ox, oy, oz = peek(offset, "x"), peek(offset, "y"), peek(offset, "z")
    if type(ox) ~= "number" or type(oy) ~= "number" or type(oz) ~= "number" then return end
    each(peek(shot, "bullets"), function(_, entry)
      local bulletId = peek(entry, "bulletId")
      if type(bulletId) ~= "number" or number(peek(entry, "delayTime")) ~= 0 then return end
      local ok, cfg = pcall(function() return BigWorld.SkillConfigManager.GetBulletConfig(bulletId) end)
      if not ok then report("SkillConfigManager.GetBulletConfig", cfg) return end
      local reach, low, high = configShape(cfg)
      if reach == nil then return end
      areas[#areas + 1] = { lock = "Spawn", spawn = true,
        keys = { { position = { ox, oy + (low + high) / 2, oz }, size = { reach, high - low, reach }, half = (high - low) / 2 } } }
      if peek(cfg, "canBeRebound") ~= true then parryable = false end
    end)
  end)
  return areas, parryable
end

-- A hit step aimed at the attacker's own side (ETargetType Ally or Self, game names) is not a hit on the hero:
-- in the live log three boss skills carry a 50 m Ally box that drew a block each time and never hit.
local function hitsFoes(b)
  local target = tostring(peek(b, "m_targetType")):match("^[^:]+")
  return target ~= "Ally" and target ~= "Self"
end

-- One enemy's own hit steps, by start frame and in timeline order (the order of a hit's areas): the game
-- works out a key-framed area on the step object itself.
local function hitSteps(enemy, cur)
  local steps = peek(get(invoke(get(enemy, "skillProperty"), "GetSkill", cur, false), "skillPlayer"), "GetSkillPlayer", true)
  local found = {}
  each(steps, function(_, pair)
    local b = peek(pair, "Value")
    local kind, from = stepKind(b), peek(b, "startFrame")
    if type(kind) == "string" and kind:find("^InjectToTarget") and type(from) == "number" and hitsFoes(b) then
      found[from] = found[from] or {}
      found[from][#found[from] + 1] = b
    end
  end)
  return found
end

-- A step's area at skill frame `at`: a list of { position, size }. One key frame is the area for the whole
-- step. Between several the game interpolates (GetCurrentPosition and GetCurrentSize on the step, by the
-- key frames' own frame count); its answer is taken when it lies within the key frames, and every key frame
-- counts when it does not or cannot be read.
local function areaNow(area, b, at)
  local keys = area.keys
  if #keys == 1 or b == nil then return keys end
  local first, last, frame = keys[1].frame, keys[#keys].frame, nil
  if type(first) == "number" and type(last) == "number" then
    if last <= area.to - area.from then frame = math.max(at - area.from, 0)
    elseif first >= area.from then frame = math.max(at, area.from) end
  end
  if frame == nil then return keys end
  local ok, position, size = pcall(function() return triple(b:GetCurrentPosition(frame)), triple(b:GetCurrentSize(frame)) end)
  if not ok or position == nil or size == nil then return keys end
  for i = 1, 3 do
    local low, high, small, large = math.huge, -math.huge, math.huge, -math.huge
    for _, key in ipairs(keys) do
      low, high = math.min(low, key.position[i]), math.max(high, key.position[i])
      small, large = math.min(small, key.size[i]), math.max(large, key.size[i])
    end
    if position[i] < low - 0.01 or position[i] > high + 0.01 or size[i] < small - 0.01 or size[i] > large + 0.01 then return keys end
  end
  return { { position = position, size = size } }
end

-- An attack alert (AttackAlertNotice Start/End) marks the start and end of an enemy skill. The skill's
-- timeline (SkillPlayer.GetSkillPlayer) holds its steps with their start frames on the skill's own
-- clock; an InjectToTarget step is where a hit lands. On the skills seen, the parry ring
-- (SkillEarlyWaringBehavior) starts 42 frames and a PreCheckBehavior about 20 frames before it.
-- Returns the skill's hits { from, to, areas, ring, counter } sorted by start, read once per skill; nil
-- while the timeline is not built yet.
local function hitFrames(enemy, cur, s, tick, now)
  if hitsOf[cur] ~= nil then return hitsOf[cur] end
  local steps = peek(get(invoke(get(enemy, "skillProperty"), "GetSkill", cur, false), "skillPlayer"), "GetSkillPlayer", true)
  if steps == nil then return nil end
  openPrivate()
  local hits, byStart, count, listed, rings, spawns = {}, {}, 0, {}, {}, {}
  each(steps, function(_, pair)
    count = count + 1
    local b = peek(pair, "Value")
    local kind = stepKind(b)
    if kind == "SkillEarlyWaringBehavior" or kind == "PreCheckBehavior" or kind == "CreateBulletBehavior"
      or (type(kind) == "string" and kind:find("^InjectToTarget")) then
      listed[#listed + 1] = describeStep(b)
    end
    local from, to = peek(b, "startFrame"), peek(b, "endFrame")
    if kind == "CreateBulletBehavior" and type(from) == "number" then
      local areas, parryable = spawnAreas(b)
      if #areas > 0 then
        -- One hit per frame for all the projectiles created on it; it is over once they exist.
        local hit = spawns[from]
        if hit == nil then
          hit = { from = from, to = from, areas = {}, spawn = true, unparryable = false }
          spawns[from] = hit
          hits[#hits + 1] = hit
        end
        for _, area in ipairs(areas) do
          area.from, area.to = from, from
          hit.areas[#hit.areas + 1] = area
        end
        if not parryable then hit.unparryable = true end
      end
    end
    if kind == "SkillEarlyWaringBehavior" and type(from) == "number" and type(to) == "number" then
      local color = ringColor(b)
      if color ~= nil then rings[#rings + 1] = { from = from, to = to, color = color } end
    end
    if type(kind) == "string" and kind:find("^InjectToTarget") and type(from) == "number" and hitsFoes(b) then
      to = type(to) == "number" and to > from and to or from
      local hit = byStart[from]
      if hit == nil then
        hit = { from = from, to = to, areas = {} }
        byStart[from] = hit
        hits[#hits + 1] = hit
      elseif to > hit.to then
        hit.to = to
      end
      -- One step without a known area leaves the whole hit on the frame timing.
      local area = hitArea(b, kind)
      if area ~= nil then
        area.from, area.to = from, to
        hit.areas[#hit.areas + 1] = area
      else
        hit.open = true
      end
      local counter = countered(b)
      if counter ~= nil then hit.counter = hit.counter or counter end
    end
  end)
  if count == 0 then return nil end
  table.sort(hits, function(x, y) return x.from < y.from end)
  -- A step that starts while a parryable hit is still running is part of that attack.
  for i = 2, #hits do
    local p, h = hits[i - 1], hits[i]
    if h.counter == false and p.counter == true and h.from <= p.to then h.counter = true end
  end
  -- A hit takes the colour of the latest ring running when it starts (rings end at or just after the hit).
  for _, h in ipairs(hits) do
    local best = nil
    for _, r in ipairs(rings) do
      if h.from >= r.from and h.from <= r.to + RING_HIT_SLACK and (best == nil or r.from > best.from) then best = r end
    end
    if not h.spawn then h.ring = best and best.color or nil end
  end
  hitsOf[cur] = hits
  local shown = {}
  for i, h in ipairs(hits) do
    local area = "no area"
    if not h.open then
      local locks = {}
      for j, a in ipairs(h.areas) do locks[j] = tostring(a.lock) .. (#a.keys > 1 and (" x" .. #a.keys) or "") end
      area = "area " .. table.concat(locks, "+")
    end
    shown[i] = h.from .. "-" .. h.to .. (h.ring and (" " .. h.ring) or "")
      .. (h.counter == nil and "" or (h.counter and " parryable" or " not parryable"))
      .. (h.spawn and (" projectiles appear" .. (h.unparryable and "" or ", parryable")) or "") .. " " .. area
  end
  note("%s enemy skill %s: hits at its frames {%s}; %s", stamp(tick, now, s), tostring(cur), table.concat(shown, ","),
    table.concat(listed, ", "))
  return hits
end

-- what: describes the attack for the log; enemy, skill: what the outcome is matched against.
-- source: the opt switch of the threat that asks (area, bullets, rings, markers).
local function wantEvade(what, source)
  if opt[source] and evade.wanted == nil then evade.wanted = what end
end

-- The enemy's next hit that is not over yet is the block's: one the hero can parry, and either still to come or
-- inside the parry window of the block already cast for it. Such a hit is not dodged as well.
local function blockAnswers(id)
  local a = alerts[id]
  if not blocking or a == nil or a.hits == nil or type(a.at) ~= "number" then return false end
  for _, hit in ipairs(a.hits) do
    if not hit.spawn and a.at <= math.max(hit.to, hit.from) then
      if not canParry(hit) then return false end
      return a.at < hit.from or (a.cast ~= nil and hit.from <= a.cast + opt.parryWindow)
    end
  end
  return false
end

local function readDodgeConfig()
  local data = get(BigWorld.BattleConfigManager, "Data")
  local window = get(data, "dodgeWitchTimeFrame")
  if type(window) ~= "number" then
    warn("dodgeConfig", "dodge config unreadable: perfect evade window unknown")
    return false
  end
  detail("dodge config: perfect evade within %d ticks of the dodge", window)
  return { window = window }
end

-- Ticks after a dodge during which the game still turns an entered witch-time area into a perfect evade.
local function perfectWindow()
  if dodgeCfg == nil then dodgeCfg = readDodgeConfig() end
  return dodgeCfg and dodgeCfg.window or 0
end

local function castEvade(handle, s, tick, now)
  local what, witchArea = evade.wanted, evade.witch
  evade.wanted, evade.witch = nil, nil
  if what == nil or type(tick) ~= "number" then return end
  if witchUntil ~= nil and tick < witchUntil then
    if witchArea and witch ~= nil then witch.held = true end
    if not holdNoted then
      holdNoted = true
      detail("%s auto dodge for %s: held, witch time for %d more ticks", stamp(tick, now, s), what, math.ceil(witchUntil - tick))
    end
    return
  end
  if s.rebound == true and (protectUntil == nil or tick <= protectUntil) then
    detail("%s auto dodge for %s: parry window open", stamp(tick, now, s), what)
    return
  end
  if autoTry ~= nil and not autoTry.opened and tick - autoTry.tick <= BLOCK_PENDING_TICKS then
    detail("%s auto dodge for %s: block cast %d ticks ago", stamp(tick, now, s), what, tick - autoTry.tick)
    return
  end
  -- The game's own pre-check (witch time area) is held back only by a dodge still inside its perfect window.
  -- The gap between two dodges holds only while the last one can still become a perfect evade. Once the game's
  -- window for that (dodgeWitchTimeFrame after the dodge began) has passed with no witch time, it protects
  -- nothing more and the next threat is dodged without waiting.
  local window = perfectWindow()
  local spent = window > 0 and evade.tick ~= nil and tick - (evade.began or evade.tick) > window
  local gap = (witchArea or spent) and window + 1 or EVADE_GAP
  if (evadeSlot ~= nil and s.curSlot == evadeSlot) or (evade.tick ~= nil and tick - evade.tick < gap) then return end
  local skill = s.evadeSkill
  if skill == nil or skill <= 0 then
    warn("autoEvadeSkill", "%s auto dodge: hero %s has no dodge skill", stamp(tick, now, s), tostring(s.hero))
    return
  end
  local ok, err = pcall(function() BigWorld.SkillUtility.CastNextSkill(handle, skill, 0) end)
  if not ok then
    warn("autoEvade", "%s auto dodge cast failed: %s", stamp(tick, now, s), tostring(err))
    return
  end
  recovered("autoEvadeSkill", "autoEvade")
  pending = nil  -- the cast replaces a follow-up still queued, which will not start
  local after = spent and tick - evade.tick < EVADE_GAP
    and string.format(", %d ticks after a dodge that was not perfect", tick - evade.tick) or ""
  evade.tick, evade.began = tick, nil
  note("%s auto dodge: %s, dodge %s cast%s", stamp(tick, now, s), what, tostring(skill), after)
end

local function castBlock(handle, s, tick, now, what, enemy, skill)
  -- s.rebound is this update's snapshot: a second threat due on the same tick is covered by the block just cast.
  if held ~= nil and held.tick == tick then return true end
  local block = s.blockSkill or blockOf[s.hero]
  if block == nil or block <= 0 then
    warn("autoBlockSkill", "%s auto parry: hero %s has no known block skill; block once by hand", stamp(tick, now, s),
      tostring(s.hero))
    return
  end
  if s.rebound == true then
    detail("%s auto parry for %s: parry window already open", stamp(tick, now, s), what)
    return false
  end
  local sub = windowSub[block] or 0
  local ok, err = pcall(function() BigWorld.SkillUtility.CastNextSkill(handle, block, sub) end)
  if not ok then
    warn("autoBlock", "%s auto parry cast failed: %s", stamp(tick, now, s), tostring(err))
    return
  end
  recovered("autoBlockSkill", "autoBlock")
  pending = nil  -- the cast replaces a follow-up still queued, which will not start
  note("%s auto parry: %s, block %s index %s cast", stamp(tick, now, s), what, tostring(block), tostring(sub))
  autoTry = { tick = tick, hp = s.hp, opened = false, enemy = enemy, skill = skill, block = block, sub = sub }
  protectUntil = tick + leadNow + PROTECT_SLACK
  held = { block = block, sub = sub, tick = tick }
end

local function castRelease(handle, s, tick, now, why)
  local release = held.sub + 1
  local ok, err = pcall(function() BigWorld.SkillUtility.CastNextSkill(handle, held.block, release) end)
  if ok then
    recovered("release")
  else
    warn("release", "%s auto parry release failed: %s", stamp(tick, now, s), tostring(err))
  end
  note("%s auto parry %s, release block %s index %s: %s", stamp(tick, now, s), why, tostring(held.block),
    tostring(release), ok and "requested" or tostring(err))
end

-- A cast starts the block's held step, which only moves on to its release step when the key is
-- released. With the key up, the release step is started once the parry window has closed.
local function releaseBlock(handle, s, tick, now)
  if held == nil then return end
  if s.cur ~= held.block or s.curSub ~= held.sub then
    if held.started or type(tick) ~= "number" or tick - held.tick > HELD_START_TICKS then held = nil end
    return
  end
  held.started = true
  if s.rebound == true then
    held.opened = true
    return
  end
  if not held.opened or blockHeld() == true then return end
  castRelease(handle, s, tick, now, "window closed")
  held = nil
end

-- Forgets the auto cast block; one whose held step is still running is released unless the player
-- holds the block key, because nothing else would start its release step once auto evade/parry stops.
local function dropHeld(handle, s, tick, now)
  if held ~= nil and s.cur == held.block and s.curSub == held.sub and blockHeld() ~= true then
    castRelease(handle, s, tick, now, "stopped")
  end
  held = nil
end

local function worldPosition(handle)
  local p = get(get(get(handle, "entity"), "transform"), "worldPosition")
  if p == nil then return nil end
  local x, y, z = number(p.x), number(p.y), number(p.z)
  if x == nil or y == nil or z == nil then return nil end
  return { x, y, z }
end

-- The direction an entity faces on the ground plane, as a unit vector (x, z); nil when unread.
local function facing(handle)
  local entity = get(handle, "entity")
  local forward = peek(peek(entity, "transform"), "forward")
  if forward == nil then forward = peek(peek(peek(entity, "gameObject"), "transform"), "forward") end
  local x, z = number(peek(forward, "x")), number(peek(forward, "z"))
  if x == nil or z == nil then return nil end
  local length = math.sqrt(x * x + z * z)
  if length < 1e-4 then return nil end
  return x / length, z / length
end

-- How far the hero stands outside a hit's areas at skill frame `at`, 0 when one covers the hero; nil when
-- the hit has a step without an area or the enemy cannot be placed. steps: the enemy's own step objects
-- for this hit (hitSteps). Live log (monster skills 31001601 and 31001602): a Box reaches its key frame
-- position plus half its size along and across the attacker's facing, a Sphere its size.x as a radius, and
-- contact came with the hero 0.5 m outside either. Sector, Capsule and Ring were not measured: they count
-- as a circle of their larger size, which only makes the answer come earlier. Heights were not measured
-- either: an area is taken to span its half height (a Box) or its radius above and below its centre, with
-- CONTACT_HEIGHT_SLACK to spare, so only an enemy well above or below the hero is out of reach by height.
local CONTACT_MARGIN = 0.75      -- metres around an area: the hero's own size and slack
local HERO_HEIGHT = 2.0          -- metres above its position the hero's body is taken to reach
local CONTACT_HEIGHT_SLACK = 1.0 -- metres of room above and below
local CONTACT_BLOCK_TICKS = 8    -- ticks added to the block lead: the approach speeds up and slows down
local CONTACT_DODGE_TICKS = 3    -- the same for a dodge, whose protection is shorter
local function outsideOf(hit, steps, enemy, hero, at)
  if hit.open or #hit.areas == 0 or hero == nil then return nil end
  local p = worldPosition(enemy)
  local fx, fz = facing(enemy)
  if p == nil or fx == nil then return nil end
  local dx, dz = hero[1] - p[1], hero[3] - p[3]
  local right = dx * fz - dz * fx
  local along, across, flat = dx * fx + dz * fz, math.abs(right), math.sqrt(dx * dx + dz * dz)
  local best = nil
  for j, area in ipairs(hit.areas) do
    for _, key in ipairs(areaNow(area, steps and steps[j], at)) do
      local position, size, out, reach = key.position, key.size, nil, nil
      if area.lock == "Box" then
        out = math.max(math.abs(along - position[3]) - size[3] / 2, across - math.abs(position[1]) - size[1] / 2)
        reach = size[2] / 2
      elseif area.spawn then
        -- A spawn step's offset is in the enemy's own frame, x to its right and z ahead (live log: five projectiles
        -- appeared exactly at their step's offset), so the area is a circle at that point.
        reach = size[1]
        out = math.sqrt((right - position[1]) ^ 2 + (along - position[3]) ^ 2) - reach
      else
        reach = area.lock == "Sphere" and size[1] or math.max(size[1], size[3])
        out = flat - math.sqrt(position[1] * position[1] + position[3] * position[3]) - reach
      end
      local centre, tall = p[2] + position[2], key.half or reach
      local high = math.max(centre - tall - hero[2] - HERO_HEIGHT, hero[2] - centre - tall) - CONTACT_HEIGHT_SLACK
      out = math.max(out - CONTACT_MARGIN, high, 0)
      if best == nil or out < best then best = out end
    end
  end
  return best
end

-- Follows every alerted enemy skill on its own clock. cast: the block skill is cast `lead` ticks before
-- each hit the game lets the hero parry and a dodge opt.dodgeLead ticks before each one it does not;
-- otherwise alerts, hits and outcomes are only logged.
local function trackAlerts(handle, s, tick, now, lead, cast, hurt)
  local hero = cast and next(alerts) ~= nil and worldPosition(handle) or nil
  local function follow(id, a)
    local enemy = entityData(a.handle)
    local sync = get(enemy, "skillSyncInfo")
    local cur, at = get(sync, "curSkillId"), get(sync, "curFrame")
    local over = enemy == nil or (a.ended ~= nil and tick - a.ended > ALERT_GRACE)
    if cur ~= a.skill or over then
      -- A skill that stops within PARRY_STOP_TICKS of a hit was cut short there: parried (or interrupted).
      for _, h in ipairs(a.hits or {}) do
        if not h.spawn and type(a.at) == "number" and a.at >= h.from - 2 and a.at <= h.to + PARRY_STOP_TICKS then
          detail("%s enemy %s skill %s stopped at its frame %d, hit at %d-%d: parried", stamp(tick, now, s), tostring(id),
            tostring(a.skill), a.at, h.from, h.to)
          if autoTry ~= nil and autoTry.enemy == id and autoTry.skill == a.skill then
            note("%s auto parry landed on enemy %s skill %s", stamp(tick, now, s), tostring(id), tostring(a.skill))
            autoTry = nil
          end
          break
        end
      end
      -- An attack can move on to another skill (or pause) without a new alert; it is followed until
      -- the alert ends.
      if over or a.ended ~= nil or a.seeded then
        alerts[id] = nil
      else
        if type(cur) == "number" and cur > 0 then
          detail("%s enemy %s continues with skill %s after %s", stamp(tick, now, s), tostring(id), tostring(cur), tostring(a.skill))
        end
        a.skill, a.hits, a.steps, a.next, a.cast, a.at, a.asked, a.gap = cur, nil, nil, 1, nil, nil, nil, nil
      end
    end
    if alerts[id] == a and cur == a.skill then
      a.at = at
      if a.hits == nil and type(cur) == "number" and cur > 0 then
        a.hits, a.next = hitFrames(enemy, cur, s, tick, now), 1
        a.steps = a.hits ~= nil and hitSteps(enemy, cur) or nil
      end
      if hurt then
        note("%s hit taken during enemy %s skill %s at its frame %s", stamp(tick, now, s), tostring(id), tostring(cur), tostring(at))
      end
      if cast and a.hits ~= nil and type(at) == "number" then
        while a.hits[a.next] ~= nil do
          local hit = a.hits[a.next]
          -- With projectile dodging switched off, a spawn step that would be dodged is passed over at once, so it
          -- never holds back the skill's own hits behind it.
          if hit.spawn and hit.unparryable and not opt.bullets then
            a.next = a.next + 1
            goto continue
          end
          local hitAt = hit.from
          -- A hit the game does not let the hero parry is dodged: in the live log no block on such a hit parried
          -- and 14 of 43 took the hit through the open window. A spawn step goes by its bullets.
          local red = hit.unparryable == true or (not hit.spawn and not canParry(hit))
          -- A red hit is due opt.dodgeLead ticks before its damage, whatever the block lead is.
          if at < hitAt - (red and opt.dodgeLead or lead) - late then break end
          -- A hit with a known area is answered when the hero is about to be inside it, not at its first frame:
          -- in the live log a lunge from 9 m away made contact 25 to 29 ticks after its step began. It is held
          -- while the hero is farther outside than the approach covers in the lead.
          local gap, waiting, flagged = a.gap, false, false
          local out = nil
          if at <= hit.to then out = outsideOf(hit, a.steps and a.steps[hit.from], a.handle, hero, at) end
          if out ~= nil then
            local closing = gap ~= nil and gap.hit == a.next and tick > gap.tick and (gap.out - out) / (tick - gap.tick) or 0
            local within = (red and opt.dodgeLead + CONTACT_DODGE_TICKS or lead + CONTACT_BLOCK_TICKS) + late
            -- The game's own pre-check outranks this estimate: while it has the hero in this enemy's witch time
            -- area the hit is taken to reach, and a block is not held (that area's dodge is already left to it).
            flagged = not red and witch ~= nil and witch.from == id
            waiting = not flagged and out > math.max(closing, 0) * within
            a.gap = { hit = a.next, out = out, tick = tick, noted = gap ~= nil and gap.hit == a.next and gap.noted }
            if waiting and not a.gap.noted then
              a.gap.noted = true
              detail("%s enemy %s skill %s hit at its frames %d-%d held, now %s: hero %.1f m outside its area", stamp(tick, now, s),
                tostring(id), tostring(a.skill), hit.from, hit.to, tostring(at), out)
            end
          elseif gap ~= nil and gap.hit == a.next then
            if gap.out > 0 then
              note("%s enemy %s skill %s hit at its frames %d-%d ended with the hero %.1f m outside its area: not answered",
                stamp(tick, now, s), tostring(id), tostring(a.skill), hit.from, hit.to, gap.out)
            end
            a.gap = nil
          end
          if waiting then
            -- A later hit that is due is not kept waiting by this one.
            local following = a.hits[a.next + 1]
            if following == nil or at < following.from - lead - late then break end
          elseif red then
            -- A hit the game does not parry is dodged; the request stands until a dodge is cast or the hit is over.
            -- With its dodge switched off the hit is passed over at once and does not hold back the hits behind it.
            if (hit.spawn or opt.rings) and at <= math.max(hit.to, hitAt) then
              a.asked = a.asked or tick
              if evade.tick == nil or evade.tick < a.asked then
                wantEvade(string.format("enemy %s skill %s hits at its frames %d-%d (%s), now %s%s", tostring(id),
                  tostring(a.skill), hit.from, hit.to,
                  hit.spawn and "projectiles appear" or (hit.ring == "red" and "red ring" or "not parryable"), tostring(at),
                  out ~= nil and string.format(", hero %.1f m outside its area", out) or ""), hit.spawn and "bullets" or "rings")
                break
              end
            end
            a.asked = nil
          -- A hit inside the window of the last cast is already covered; one already past is not blocked.
          elseif (at < hitAt or out ~= nil) and (a.cast == nil or hit.to > a.cast + opt.parryWindow - 2) then
            -- A window still open from another attack holds the cast back; it is retried on the next update.
            if castBlock(handle, s, tick, now, string.format("enemy %s skill %s hits at its frames %d-%d, now %s (lead %d)%s",
              tostring(id), tostring(a.skill), hit.from, hit.to, tostring(at), lead,
              out ~= nil and string.format(", hero %.1f m outside its area%s", out,
                flagged and out > 0 and ", inside its witch time area: not held" or "") or ""),
              id, a.skill) == false then
              break
            end
            a.cast = at
          end
          a.next = a.next + 1
          ::continue::
        end
      end
    end
  end
  -- Like the bullet and marker scans: an enemy whose skill cannot be followed is dropped, the others are still answered.
  for id, a in pairs(alerts) do
    local ok, err = pcall(follow, id, a)
    if not ok then
      report("enemy skill scan", err)
      alerts[id] = nil
    end
  end
end

local function apart(a, b)
  local dx, dy, dz = a[1] - b[1], a[2] - b[2], a[3] - b[3]
  return math.sqrt(dx * dx + dy * dy + dz * dz)
end

-- Wall-clock seconds from System.Diagnostics.Stopwatch, for the verbose scan timing; nil when unreadable.
local stopwatch = nil       -- seconds per tick of Stopwatch.GetTimestamp; false when it cannot be read
local function seconds()
  if stopwatch == nil then
    local ok, frequency = pcall(function()
      local f = CS.System.Diagnostics.Stopwatch.Frequency
      return type(CS.System.Diagnostics.Stopwatch.GetTimestamp() / f) == "number" and f or nil
    end)
    stopwatch = ok and type(frequency) == "number" and frequency > 0 and 1 / frequency or false
    if not stopwatch then report("Stopwatch.GetTimestamp", ok and "no number" or frequency) end
  end
  if not stopwatch then return nil end
  return CS.System.Diagnostics.Stopwatch.GetTimestamp() * stopwatch
end

-- Time spent in the scans of each update, summed over SCAN_REPORT_SCANS updates and logged with the worst one.
local SCAN_REPORT_SCANS = 600
local scanStats = nil       -- { scans, entities, [1..4] = { total, max } } for the entity list, alerts, bullets, markers
local entityCount = 0       -- entities the last update listed
local function scanTiming(tick, now, s, ...)
  if scanStats == nil then scanStats = { scans = 0, entities = 0, { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 } } end
  scanStats.scans = scanStats.scans + 1
  scanStats.entities = math.max(scanStats.entities, entityCount)
  for i, spent in ipairs({ ... }) do
    local stat = scanStats[i]
    stat[1], stat[2] = stat[1] + spent, math.max(stat[2], spent)
  end
  if scanStats.scans < SCAN_REPORT_SCANS then return end
  local function ms(stat) return string.format("avg %.3f max %.3f ms", stat[1] * 1000 / scanStats.scans, stat[2] * 1000) end
  detail("%s scan time over %d updates (up to %d entities): entity list %s, alerts %s, bullets %s, markers %s", stamp(tick, now, s),
    scanStats.scans, scanStats.entities, ms(scanStats[1]), ms(scanStats[2]), ms(scanStats[3]), ms(scanStats[4]))
  scanStats = nil
end

-- Every entity, listed once per update: entities = { id, handle, data, class, owner }, classOf and ownerOf by
-- ID, owned = IDs that own a listed entity. EntityManager.GetALLBullets has no xLua wrapper and reflection
-- lists no methods in this build, so bullets are taken from this list by class name. Returns nil when the
-- list cannot be read.
local function listEntities()
  local ok, list = pcall(BigWorld.EntityManager.GetAllEntities)
  if not ok then
    report("EntityManager.GetAllEntities", list)
    return nil
  end
  local world = { entities = {}, classOf = {}, ownerOf = {}, owned = {} }
  each(list, function(_, entity)
    local data = entityData(entity)
    local id = peek(data, "entityId")
    if id == nil then return end
    local class, owner = peek(peek(entity, "entity"), "className"), peek(data, "ownerEntityId")
    world.classOf[id], world.ownerOf[id] = class, owner
    if owner ~= nil then world.owned[owner] = true end
    world.entities[#world.entities + 1] = { id = id, handle = entity, data = data, class = class, owner = owner }
  end)
  entityCount = #world.entities
  return world
end

-- A projectile's own collision shape (ConfigBulletConfig and its key frames, game names): how far it reaches
-- sideways from its axis, and from where to where above its position that axis runs. Sphere and Capsule are
-- round, so their axis is shortened by the radius; a Box counts as a cylinder as wide as its longer side.
-- Returns nothing for a projectile with no collision or one that cannot be read: it is then a point, as before.
configShape = function(cfg)
  if cfg == nil or peek(cfg, "collision") ~= true then return nil end
  local kind = tostring(peek(cfg, "collisionType")):match("^[^:]+")
  local function xyz(v)
    local x, y, z = number(peek(v, "x")), number(peek(v, "y")), number(peek(v, "z"))
    if x == nil or y == nil or z == nil then return nil end
    return x, y, z
  end
  local reach, low, high = nil, nil, nil
  local function take(c, offsetName)
    local sx, sy, sz = xyz(peek(c, "collisionSize"))
    local ox, oy, oz = xyz(peek(c, offsetName))
    local radius, height = number(peek(c, "radius")), number(peek(c, "height"))
    if sx == nil or ox == nil or radius == nil or height == nil then return end
    local side, half
    if kind == "Box" then side, half = math.max(sx, sz) / 2, sy / 2
    elseif kind == "Sphere" then side, half = radius, 0
    elseif kind == "Capsule" then side, half = radius, math.max(height / 2 - radius, 0)
    else side, half = radius, height / 2 end
    if side <= 0 then return end
    side = side + math.sqrt(ox * ox + oz * oz)
    if reach == nil or side > reach then reach = side end
    if low == nil or oy - half < low then low = oy - half end
    if high == nil or oy + half > high then high = oy + half end
  end
  take(cfg, "colliderOffset")
  each(peek(cfg, "keyBulletCollisionInfos"), function(_, key) take(key, "offset") end)
  if reach == nil then return nil end
  return reach, low, high, kind
end
bulletShape = function(data) return configShape(peek(data, "bulletConfig")) end

-- The projectile's damage collider as it is now (BulletConditionHitInfo.bulletHitParameter): whether it is on and
-- how far it reaches. The config shape is only what it starts with: its rules switch and resize the collider
-- (live log: one was off for its first 1.2 s; another grew from radius 1 to 2 before its hit).
local function liveCollider(data)
  local hit = peek(peek(data, "bulletConditionInfo"), "bulletHitParameter")
  local on = peek(hit, "collision")
  if type(on) ~= "boolean" then return nil end
  local live = { on = on, kind = tostring(peek(hit, "collisionType")):match("^[^:]+") }
  local size, offset = peek(hit, "collisionSize"), peek(hit, "colliderOffset")
  local sx, sy, sz = peek(size, "x"), peek(size, "y"), peek(size, "z")
  local ox, oy, oz = peek(offset, "x"), peek(offset, "y"), peek(offset, "z")
  local radius, height = peek(hit, "radius"), peek(hit, "height")
  if type(sx) ~= "number" or type(sy) ~= "number" or type(sz) ~= "number" or type(ox) ~= "number" or type(oy) ~= "number"
    or type(oz) ~= "number" or type(radius) ~= "number" or type(height) ~= "number" then
    return live
  end
  local side, half
  if live.kind == "Box" then side, half = math.max(sx, sz) / 2, sy / 2
  elseif live.kind == "Sphere" then side, half = radius, 0
  elseif live.kind == "Capsule" then side, half = radius, math.max(height / 2 - radius, 0)
  else side, half = radius, height / 2 end
  if side > 0 then live.reach, live.low, live.high = side + math.sqrt(ox * ox + oz * oz), oy - half, oy + half end
  return live
end

-- When the projectile's own rules switch its damage collider on, in ms of its life, sorted. Only a rule whose
-- one condition is LifeTime is a clock; a rule waiting on a distance or an event gives no time to read.
local function colliderTimes(cfg)
  local id = peek(cfg, "bulletId")
  if id ~= nil and colliderTimesOf[id] ~= nil then return colliderTimesOf[id] end
  local times = {}
  each(peek(cfg, "bulletLogicObjects"), function(_, rule)
    local at, conditions = nil, 0
    each(peek(rule, "conditionObjects"), function(_, c)
      conditions = conditions + 1
      if tostring(peek(c, "conditionType")):match("^[^:]+") == "LifeTime" then at = number(peek(c, "lifeTime")) end
    end)
    if at ~= nil and conditions == 1 then
      each(peek(rule, "actionObjects"), function(_, a)
        if tostring(peek(a, "actionType")):match("^[^:]+") == "ModifyCollider" and peek(peek(a, "actionModifyCollider"), "collider") == true then
          times[#times + 1] = at + (number(peek(a, "doDelayActionTime")) or 0)
        end
      end)
    end
  end)
  table.sort(times)
  if id ~= nil then colliderTimesOf[id] = times end
  return times
end

-- Projectiles have no attack alert of their own skill. Every bullet of an enemy that sent an attack
-- alert is followed while it is within BULLET_RANGE; its closing speed comes from its distance on
-- consecutive updates. A parryable one (canBeRebound) due within `lead` ticks is blocked; any other one
-- due within opt.dodgeLead ticks is dodged. A projectile is due only when its damage collider is on, or will be
-- by its own clock: while the collider is off and no rule times it, the projectile is not answered.
local function trackBullets(handle, s, tick, now, lead, cast, world, hurt)
  local hero = worldPosition(handle)
  bulletWarnings, bulletWarningIds = 0, nil
  if hero == nil or type(tick) ~= "number" then return end
  openPrivate()
  local heroId = peek(peek(peek(handle, "entity"), "data"), "entityId")
  local seen = {}
  local function follow(bullet, data, id, owner)
    local p = worldPosition(bullet)
    if p == nil then return end
    local d = apart(p, hero)
    if d > BULLET_RANGE then return end
    seen[id] = true
    local b = bullets[id]
    -- With a shape, heights are compared body to axis: 0 while the hero's body is level with some part of it.
    local up = p[2] - hero[2]
    if b ~= nil and b.reach ~= nil then
      local above, below = p[2] + b.low - hero[2] - HERO_HEIGHT, hero[2] - p[2] - b.high
      up = above > 0 and above or (below > 0 and -below or 0)
    end
    local live = liveCollider(data)
    if b ~= nil and live ~= nil and live.reach ~= nil then
      b.reach, b.low, b.high, b.kind = live.reach, live.low, live.high, live.kind
      local above, below = p[2] + b.low - hero[2] - HERO_HEIGHT, hero[2] - p[2] - b.high
      up = above > 0 and above or (below > 0 and -below or 0)
    end
    local reach = opt.bulletReach + (b ~= nil and b.reach or 0)
    local off = math.sqrt((p[1] - hero[1]) ^ 2 + up * up + (p[3] - hero[3]) ^ 2)
    -- Ticks until its collider is on: 0 when it is (or cannot be read), nil when it is off and no rule times it.
    local ready = 0
    if live ~= nil and not live.on then
      ready = nil
      local life = peek(data, "lifeTime")
      if type(life) == "number" then
        for _, ms in ipairs(b ~= nil and b.times or colliderTimes(peek(data, "bulletConfig"))) do
          if ms / 1000 > life then ready = (ms / 1000 - life) * TICK_RATE break end
        end
      end
    end
    -- The game lists who stands in this projectile's warning area (m_preEntity, keyed by entity id).
    local warned = heroId ~= nil and invoke(peek(peek(data, "bulletConditionInfo"), "m_preEntity"), "ContainsKey", heroId) == true
    if warned then
      bulletWarnings = bulletWarnings + 1
      bulletWarningIds = (bulletWarningIds and (bulletWarningIds .. ", ") or "") .. tostring(id)
    end
    local parryable = (b ~= nil and b.parryable) or (b == nil and get(data, "canBeRebound") == true)
    local due = parryable and lead or opt.dodgeLead
    local soon = ready ~= nil and ready <= due + late
    -- A projectile can come back (one that lands, waits and then rushes): once its hit is long past and it
    -- is out of reach of the hero again, its next approach is a new threat.
    if b ~= nil and b.threat ~= nil and tick - b.threat > THREAT_RETRY_TICKS and off > reach then
      b.threat, b.arrive, b.reason, b.answered = nil, nil, nil, nil
    end
    if b == nil then
      b = { owner = owner, parryable = get(data, "canBeRebound") == true, near = d }
      local cfg = peek(data, "bulletConfig")
      local speed = peek(cfg, "speed")
      b.times = colliderTimes(cfg)
      b.still = not b.parryable and type(speed) == "number" and speed <= BULLET_STILL_SPEED and peek(cfg, "collision") == true
      if live ~= nil and live.reach ~= nil then b.reach, b.low, b.high, b.kind = live.reach, live.low, live.high, live.kind
      else b.reach, b.low, b.high, b.kind = bulletShape(data) end
      bullets[id] = b
      if b.reach ~= nil then
        -- Where it appeared in its owner's frame, and whether it had hit the hero already: what a spawn step's
        -- area and answer are checked against.
        local born = ""
        for _, e in ipairs(world.entities) do
          if e.id == owner then
            local o = worldPosition(e.handle)
            local fx, fz = facing(e.handle)
            if o ~= nil and fx ~= nil then
              local dx, dz = p[1] - o[1], p[3] - o[3]
              born = string.format("; %.1f m right and %.1f m ahead of its owner, %.1f m above", dx * fz - dz * fx, dx * fx + dz * fz, p[2] - o[2])
            end
            break
          end
        end
        local struck = heroId ~= nil and invoke(peek(peek(data, "bulletConditionInfo"), "m_collisionEntityCount"), "ContainsKey", heroId)
        detail("%s bullet %s of enemy %s at %.1f m, parryable %s: %s reaching %.1f m, from %.1f to %.1f m above its position; collider %s%s; life %s s%s%s%s",
          stamp(tick, now, s), tostring(id), tostring(b.owner), d, tostring(b.parryable), tostring(b.kind), b.reach, b.low, b.high,
          live == nil and "unread" or (live.on and "on" or "off"),
          #b.times > 0 and string.format(", its rules switch it on at %s ms of life", table.concat(b.times, ", ")) or "",
          tostring(peek(data, "lifeTime")), born, struck == true and "; it has already hit the hero" or "",
          b.still and "; it does not travel: not dodged until it moves" or "")
      else
        detail("%s bullet %s of enemy %s at %.1f m, parryable %s", stamp(tick, now, s), tostring(id), tostring(b.owner), d,
          tostring(b.parryable))
      end
      -- A parryable bullet that appears next to the hero (a strike placed on the target) gives no approach
      -- to measure; a block costs nothing, so it is blocked at once.
      if d <= BULLET_NEAR and b.parryable and soon then b.threat, b.reason = tick, string.format("appeared at %.1f m", d) end
    elseif tick > b.tick then
      -- Its course since the last read: ticks until it is closest to the hero, and how close that is.
      -- One that passes farther than its reach is not answered.
      local dt = tick - b.tick
      local v = { (p[1] - b.p[1]) / dt, (p[2] - b.p[2]) / dt, (p[3] - b.p[3]) / dt }
      local r = { p[1] - hero[1], up, p[3] - hero[3] }
      if b.reach ~= nil and up == 0 then v[2] = 0 end
      local vv = v[1] * v[1] + v[2] * v[2] + v[3] * v[3]
      if vv > 1e-6 then
        b.course = true
        local closest = -(r[1] * v[1] + r[2] * v[2] + r[3] * v[3]) / vv
        if closest > 0 then
          local miss = math.sqrt((r[1] + v[1] * closest) ^ 2 + (r[2] + v[2] * closest) ^ 2 + (r[3] + v[3] * closest) ^ 2)
          if miss <= reach then
            -- ticks until it comes within reach of the hero
            local eta = math.max(closest - math.sqrt(reach * reach - miss * miss) / math.sqrt(vv), 0)
            -- Its speed value is its closing speed only while its movement type is Line (live log: within about
            -- 12% of the measured movement in flight; homing and arcing bullets cover less ground than it says).
            local own = warned and not b.parryable and b.early == nil and ready ~= nil
              and tostring(peek(data, "curBulletMoveType")):match("^Line") ~= nil and peek(data, "m_curSpeed")
            if type(own) == "number" and own > 0 then
              local gap = math.max(closest * math.sqrt(vv) - math.sqrt(reach * reach - miss * miss), 0)
              local ticks = gap / (own / TICK_RATE)
              if math.max(ticks, ready) <= WARNED_DODGE_TICKS then
                b.early = tick
                b.earlyWhy = string.format("has the hero in its warning area, %.1f m from its %.1f m reach at its own %.2f m/tick: %.1f ticks",
                  gap, reach, own / TICK_RATE, ticks)
              end
            end
            if ready ~= nil and math.max(eta, ready) <= due + late and b.threat == nil then
              b.threat, b.arrive, b.reason = tick, tick + eta, string.format(
                "at %.1f m, %.2f m/tick, passing %.1f m from the hero, within its %.1f m reach in %.1f ticks", off, math.sqrt(vv), miss, reach, eta)
            end
          end
        end
      end
    end
    -- Only a bullet whose course is not known yet (just appeared, or not moving) is taken as arriving
    -- when this close; a moving one is judged by its course above, unless the hero already stands inside its
    -- collider when that comes on.
    if b.threat == nil and soon then
      if off <= reach + BULLET_CLOSE_EXTRA and not b.course and not b.still then
        b.threat, b.reason = tick, string.format("came within %.1f m with no course measured", off)
      elseif off <= reach and live ~= nil and (not live.on or b.on == false) then
        b.threat, b.reason = tick, string.format("has the hero %.1f m inside its collider, on in %.1f ticks", reach - off, ready)
      end
    end
    if live ~= nil then
      if b.on ~= nil and b.on ~= live.on then
        detail("%s bullet %s of enemy %s: collider %s at %.2f s of life, hero %.1f m from its reach", stamp(tick, now, s), tostring(id),
          tostring(b.owner), live.on and "on" or "off", peek(data, "lifeTime") or -1, off - reach)
      end
      b.on = live.on
    end
    if b.threat == tick then
      detail("%s bullet %s of enemy %s %s (parryable %s)", stamp(tick, now, s), tostring(id), tostring(b.owner), b.reason,
        tostring(b.parryable))
    end
    if b.threat ~= nil and not b.answered and tick - b.threat <= THREAT_RETRY_TICKS then
      local what = string.format("bullet %s of enemy %s %s", tostring(id), tostring(b.owner), b.reason)
      if b.arrive ~= nil and tick > b.arrive + BULLET_PAST_TICKS then
        b.answered = true  -- it has arrived: a block or dodge now would come too late
      elseif b.parryable then
        -- Not cast while the hero's own skill holds it back: retried once that skill is over.
        if cast and castBlock(handle, s, tick, now, what, b.owner, "bullet " .. tostring(id)) ~= false then b.answered = true end
      elseif evade.tick ~= nil and evade.tick >= b.threat then
        b.answered = true
      else
        wantEvade(what, "bullets")
      end
    end
    if b.early ~= nil and (evade.tick == nil or evade.tick < b.early) and tick - b.early <= THREAT_RETRY_TICKS then
      if b.early == tick then detail("%s bullet %s of enemy %s %s", stamp(tick, now, s), tostring(id), tostring(b.owner), b.earlyWhy) end
      wantEvade(string.format("bullet %s of enemy %s %s", tostring(id), tostring(b.owner), b.earlyWhy), "bullets")
    end
    if hurt and off <= reach + 2 then
      note("%s hit taken with bullet %s of enemy %s %.1f m from its reach: collider %s, %s, %s, it %s the hero", stamp(tick, now, s),
        tostring(id), tostring(b.owner), off - reach, live == nil and "unread" or (live.on and "on" or "off"),
        ready == nil and "no time for it to come on" or string.format("on in %.1f ticks", ready),
        b.threat == nil and "not due" or (b.answered and string.format("answered %d ticks ago", tick - b.threat) or "due, not answered"),
        heroId ~= nil and invoke(peek(peek(data, "bulletConditionInfo"), "m_collisionEntityCount"), "ContainsKey", heroId) == true
          and "has hit" or "has not hit")
    end
    if d < b.near then b.near = d end
    b.p, b.tick = p, tick
  end
  -- One bullet that cannot be followed does not end the scan for the others.
  for _, e in ipairs(world.entities) do
    if e.class == "BulletEntity" and e.owner ~= nil and hostile[e.owner] then
      local ok, err = pcall(follow, e.handle, e.data, e.id, e.owner)
      if not ok then report("bullet scan", err) end
    end
  end
  for id, b in pairs(bullets) do
    if not seen[id] then
      if b.threat ~= nil then
        detail("%s bullet %s of enemy %s gone, nearest %.2f m", stamp(tick, now, s), tostring(id), tostring(b.owner), b.near)
      end
      bullets[id] = nil
    end
  end
end

-- A projectile's ground markers: BulletEntity.m_logicSystem (BulletLogicSystem) holds its triggers,
-- and BulletTriggerEarlyWarning.m_earlyWarningController the marker's live shape. These members are
-- private; xlua.private_accessible opens them.
-- Returns the projectile's markers ({ trigger, controller }), or nil when its triggers cannot be read.
local function markersOf(handle)
  openPrivate()
  local logic = get(get(handle, "entity"), "m_logicSystem")
  if logic == nil then return nil end
  local found = {}
  local function scan(list)
    each(list, function(_, trigger)
      local controller = peek(trigger, "m_earlyWarningController")
      if controller ~= nil then found[#found + 1] = { trigger = trigger, controller = controller } end
    end)
  end
  scan(get(logic, "m_bulletTriggers"))
  each(get(logic, "m_bulletLogics"), function(_, entry) scan(get(entry, "bulletActionBases")) end)
  return found
end

local function vector(value)
  if value == nil then return nil end
  local x, y, z = number(get(value, "x")), number(get(value, "y")), number(get(value, "z"))
  if x == nil or y == nil or z == nil then return nil end
  return { x, y, z }
end

-- The marker's shape where it is drawn now. Circle: radius around its position, within its angle
-- around its forward direction. Rectangle: width across and height along its forward direction. A
-- shape this module does not know (Line, Custom) counts as covering the hero.
local function markerShape(marker)
  if peek(marker.trigger, "m_running") == false then return nil end
  local c = marker.controller
  local transform = get(get(c, "effect"), "transform")
  local position, forward = vector(get(transform, "position")), vector(get(transform, "forward"))
  if position == nil or forward == nil then return nil end
  return {
    kind = tostring(get(c, "warningType")):match("^[^:]+") or "?",
    radius = number(get(c, "circleRadius")), inner = number(get(c, "circleInnerRadius")),
    angle = number(get(c, "circleAngle")), width = number(get(c, "rectangleWidth")),
    height = number(get(c, "rectangleHeight")), single = get(c, "singleDir"), scan = number(peek(c, "scanPercent")),
    position = position, forward = forward,
  }
end

-- Distance, along and across the marker's forward direction, on the ground plane.
local function local2d(shape, hero)
  local dx, dz = hero[1] - shape.position[1], hero[3] - shape.position[3]
  local fx, fz = shape.forward[1], shape.forward[3]
  local length = math.sqrt(fx * fx + fz * fz)
  if length < 1e-4 then fx, fz, length = 0, 1, 1 end
  fx, fz = fx / length, fz / length
  return math.sqrt(dx * dx + dz * dz), dx * fx + dz * fz, dx * fz - dz * fx
end

-- Unclear sizes are taken generously: the inner radius is ignored, and the circle's angle is taken
-- as either side of its forward direction, until live logs settle what they mean.
local function covers(shape, hero)
  local distance, along, across = local2d(shape, hero)
  if shape.kind == "CommonCircle" then
    if shape.radius == nil or distance > shape.radius + MARKER_MARGIN then return false end
    if shape.angle == nil or shape.angle <= 0 or shape.angle >= 360 or distance < MARKER_MARGIN then return true end
    local turn = math.deg(math.atan(math.abs(across), along))
    return turn <= shape.angle + 10
  elseif shape.kind == "CommonRectange" then
    if shape.width == nil or shape.height == nil then return true end
    return math.abs(along) <= shape.height + MARKER_MARGIN and math.abs(across) <= shape.width / 2 + MARKER_MARGIN
  end
  return true
end

local function describe(shape, hero)
  local distance, along, across = local2d(shape, hero)
  return string.format("%s radius %s inner %s angle %s width %s height %s single %s scan %s at (%.1f, %.1f) facing (%.2f, %.2f); hero %.1f m, along %.1f, across %.1f",
    shape.kind, tostring(shape.radius), tostring(shape.inner), tostring(shape.angle), tostring(shape.width),
    tostring(shape.height), tostring(shape.single), tostring(shape.scan), shape.position[1], shape.position[3], shape.forward[1],
    shape.forward[3], distance, along, across)
end

-- Ground markers drawn by monsters: their projectiles' markers and the SkillEarlyWaringBehavior steps of
-- the skill they are using. A projectile spawned by another projectile belongs to the first one's owner.
local function monsterOwner(id, classOf, ownerOf)
  for _ = 1, 4 do
    if id == nil then return nil end
    if classOf[id] == "MonsterEntity" then return id end
    if classOf[id] ~= "BulletEntity" then return nil end
    id = ownerOf[id]
  end
  return nil
end

local function skillMarkers(id, enemy, cur)
  local cached = skillMarkersOf[id]
  if cached ~= nil and cached.skill == cur then return cached.steps end
  local steps = peek(get(invoke(get(enemy, "skillProperty"), "GetSkill", cur, false), "skillPlayer"), "GetSkillPlayer", true)
  local found, count = {}, 0
  each(steps, function(_, pair)
    count = count + 1
    local b = peek(pair, "Value")
    if stepKind(b) == "SkillEarlyWaringBehavior" then found[#found + 1] = b end
  end)
  -- A timeline that is not built yet is read again on the next update.
  if count > 0 then skillMarkersOf[id] = { skill = cur, steps = found } end
  return found
end

-- A marker's hit is taken as imminent opt.dodgeLead ticks before the skill's hit step that follows it, or
-- once a stationary projectile's marker fill reaches opt.markerFill; a projectile's marker without either is
-- taken as imminent when the hero enters it. One dodge per marker. A skill's marker with no hit step of its
-- own is not dodged: its damage comes from what the skill spawns when it ends, which trackBullets times by
-- its arrival (live log: both dodges cast at such a marker's end were over 8 and 12 ticks before the hit).
local function trackMarkers(handle, s, tick, now, world)
  local hero = worldPosition(handle)
  if hero == nil then return end
  openPrivate()
  local classOf, ownerOf, entities = world.classOf, world.ownerOf, world.entities
  local inside, seen, afterSeen = {}, {}, {}
  local function consider(key, shape, left, path, blocked)
    if not covers(shape, hero) then return end
    inside[key] = shape
    if blocked then return end
    -- A projectile's path marker is answered by the projectile's course and the game's witch time area, not
    -- by the fill. Only a marker that is not a path asks a dodge here, once its projectile is seen standing
    -- still (path == false).
    if path ~= nil and path ~= false then return end
    local imminent
    if left ~= nil then imminent = left <= opt.dodgeLead + late
    elseif shape.scan ~= nil and shape.scan > 0 then imminent = shape.scan >= opt.markerFill
    else imminent = markerInside[key] == nil end
    -- The request stands until a dodge is cast after it (an open parry window or the dodge gap holds it back).
    local asked = markerDodged[key]
    if imminent and asked == nil then asked = tick; markerDodged[key] = asked end
    if asked ~= nil and (evade.tick == nil or evade.tick < asked) then wantEvade("marker of " .. key, "markers") end
  end
  local function follow(e)
    local class = e.class
    if class == "BulletEntity" then
      local owner = monsterOwner(ownerOf[e.id], classOf, ownerOf)
      if owner ~= nil then
        seen[e.id] = true
        local known = bulletMarkers[e.id]
        if known == nil or (#known.list == 0 and tick - known.first <= MARKER_SEARCH_TICKS) then
          known = known or { tries = 0, first = tick }
          known.tries = known.tries + 1
          known.list = markersOf(e.handle) or {}
          bulletMarkers[e.id] = known
          if #known.list > 0 then
            detail("%s projectile %s of %s: %d ground marker(s) after %d read(s)", stamp(tick, now, s), tostring(e.id), tostring(owner),
              #known.list, known.tries)
          end
        elseif #known.list == 0 and not known.gaveUp then
          known.gaveUp = true
          detail("%s projectile %s of %s: no ground marker after %d reads", stamp(tick, now, s), tostring(e.id), tostring(owner),
            known.tries)
        end
        local pos = worldPosition(e.handle)
        -- Moving: travelled more than MOVING_STEP m per tick since it was last seen.
        if pos ~= nil and known.pos ~= nil and tick > known.posTick then
          known.moving = apart(pos, known.pos) / (tick - known.posTick) > MOVING_STEP
        end
        if pos ~= nil then known.pos, known.posTick = pos, tick end
        for i, marker in ipairs(known.list) do
          local key = string.format("projectile %s of %s #%d", tostring(e.id), tostring(owner), i)
          local shape = markerShape(marker)
          if shape ~= nil then
            -- A rectangle is the line the projectile flies along, drawn while it still stands at its start: in the
            -- live log these are 35 to 80 m long, and the projectile launched up to a second after the fill.
            consider(key, shape, nil, shape.kind == "CommonRectange" or known.moving == nil and "unknown" or known.moving)
          end
        end
      end
    elseif class == "MonsterEntity" then
      local sync = peek(e.data, "skillSyncInfo")
      local cur, at = peek(sync, "curSkillId"), peek(sync, "curFrame")
      if reseed and alerts[e.id] == nil and type(cur) == "number" and cur > 0 and type(at) == "number" then
        local p = worldPosition(e.handle)
        if p ~= nil and apart(p, hero) <= RESEED_RANGE then
          alerts[e.id] = { skill = cur, handle = e.handle, seeded = true }
          hostile[e.id] = true
          note("%s enemy %s already in skill %s at its frame %d: followed until it ends", stamp(tick, now, s), tostring(e.id),
            tostring(cur), at)
        end
      end
      if type(cur) == "number" and cur > 0 and type(at) == "number" then
        for i, b in ipairs(skillMarkers(e.id, e.data, cur)) do
          local from, to = peek(b, "startFrame"), peek(b, "endFrame")
          if type(from) == "number" and type(to) == "number" then
            local key = string.format("enemy %s skill %s step %d [%d-%d]", tostring(e.id), tostring(cur), i, from, to)
            if at >= from and at <= to then
              afterSeen[key] = true
              local shape = markerShape({ trigger = b, controller = peek(b, "m_earlyWarningController") })
              if shape ~= nil then
                local after = markerAfter[key]
                if after == nil then
                  -- A marker carries nothing that names what it warns of (its group ids are all 0); the timeline does:
                  -- the step that starts where the marker ends. A hit step and a spawn step each have their own rule.
                  local untilFrame, hitFrom, linked, spawnAt = to + POST_MARKER_TICKS, to, false, nil
                  for _, hit in ipairs(hitFrames(e.data, cur, s, tick, now) or {}) do
                    if hit.from >= to - HIT_LINK_BEFORE and hit.from <= to + HIT_LINK_AFTER then
                      if hit.spawn then
                        spawnAt = spawnAt or hit.from
                      else
                        untilFrame, hitFrom, linked = hit.to + HIT_AFTER_TICKS, hit.from, true
                        break
                      end
                    end
                  end
                  after = { enemy = e.id, skill = cur, to = to, untilFrame = untilFrame, hitFrom = hitFrom, linked = linked }
                  markerAfter[key] = after
                  if linked then
                    detail("%s marker of %s: left to its hit step at frame %d", stamp(tick, now, s), key, hitFrom)
                  elseif spawnAt ~= nil then
                    detail("%s marker of %s: left to its spawn step at frame %d", stamp(tick, now, s), key, spawnAt)
                  else
                    detail("%s marker of %s has no hit step of its own: left to what it spawns", stamp(tick, now, s), key)
                  end
                end
                after.shape = shape
                -- The dodge is timed to the hit step that follows the marker.
                consider(key, shape, after.hitFrom - at, nil, not after.linked
                  or (opt.rings and alerts[e.id] ~= nil) or blockAnswers(e.id))
              end
            elseif markerAfter[key] ~= nil and at > to and at <= markerAfter[key].untilFrame then
              local after = markerAfter[key]
              afterSeen[key] = true
              -- The hit step's own rule answers it; the marker asks only when that rule is off or not following the enemy.
              if after.linked and not (opt.rings and alerts[e.id] ~= nil) and after.shape ~= nil
                and covers(after.shape, hero) and not blockAnswers(e.id) then
                inside[key .. " hit"] = after.shape
                -- One dodge per marker and its hit: asked for once the hit is opt.dodgeLead ticks away, kept until cast.
                local asked = markerDodged[key]
                if asked == nil and at >= after.hitFrom - opt.dodgeLead - late then asked = tick; markerDodged[key] = asked end
                if asked ~= nil and (evade.tick == nil or evade.tick < asked) then
                  wantEvade(string.format("hit after marker of %s, its frame %d of %d", key, at, after.untilFrame), "markers")
                end
              end
            end
          end
        end
      end
    end
  end
  -- One entity that cannot be followed does not end the scan for the others.
  for _, e in ipairs(entities) do
    if e.class == "BulletEntity" or e.class == "MonsterEntity" then
      local ok, err = pcall(follow, e)
      if not ok then report("marker scan", err) end
    end
  end
  for id in pairs(bulletMarkers) do if not seen[id] then bulletMarkers[id] = nil end end
  for id in pairs(skillMarkersOf) do if classOf[id] == nil then skillMarkersOf[id] = nil end end
  for key, shape in pairs(inside) do
    if markerInside[key] == nil then detail("%s hero entered marker of %s: %s", stamp(tick, now, s), key, describe(shape, hero)) end
  end
  for key in pairs(markerInside) do
    if inside[key] == nil then detail("%s hero left marker of %s", stamp(tick, now, s), key) end
  end
  for key in pairs(markerDodged) do
    if inside[key] == nil and not afterSeen[key] then markerDodged[key] = nil end
  end
  -- A marker's hit window is over once its skill moved past it or the monster changed skill.
  for key, after in pairs(markerAfter) do
    if not afterSeen[key] then markerAfter[key] = nil end
  end
  markerInside = inside
  reseed = false
end

-- The entity walk is most of an update's cost (live log: 0.7 to 1.3 ms with about 50 entities), so it runs only
-- while the game counts the hero as in battle, and after that until everything it followed has been dropped.
-- Attack alerts arrive through the UI hook without it, and an alert turns it back on. Enemies that sent an
-- alert earlier (hostile) do not keep it on: they stay listed for as long as they live.
local scanning = nil        -- whether the last update walked the entities; nil before the first update
local function scanNeeded(handle)
  if next(alerts) ~= nil or next(bullets) ~= nil or next(bulletMarkers) ~= nil or next(markerInside) ~= nil
    or next(markerAfter) ~= nil or next(markerDodged) ~= nil then
    return true
  end
  local ok, battle = pcall(function()
    local manager = BigWorld.BattleManager
    return manager.IsInBattle(handle) or manager.IsInBossBattle()
  end)
  if ok then return battle == true end
  report("BattleManager.IsInBattle", battle)
  return true
end

local function autoBlock(handle, s, before, tick, now, queue, lead, cast)
  if type(tick) ~= "number" then return end
  if alertStart == nil then alertStart = number(get(BigWorld.EAttackAlertType, "Start")) end
  local ownCamp = nil
  for _, e in ipairs(queue) do
    if e.attack and type(e.tick) == "number" and e.source ~= nil then
      local alert = number(e.alert)
      local data = entityData(e.handle)
      local skill = get(get(data, "skillSyncInfo"), "curSkillId")
      -- The hero's own pet raises the same alert for its attacks: in the live log a PetEntity of the hero's camp.
      if ownCamp == nil then ownCamp = number(get(entityData(handle), "campType")) or false end
      local camp = number(get(data, "campType"))
      local own = camp ~= nil and camp == ownCamp
      detail("%s attack alert %s from %s %s: skill %s", stamp(tick, now, s), tostring(e.alert), own and "own side" or "enemy",
        tostring(e.source), tostring(skill))
      local projectile = get(get(e.handle, "entity"), "className") == "BulletEntity"
      if projectile or own then
        -- Projectiles are followed through their owner's alert (trackBullets) and their markers; the hero's own
        -- side is not followed at all.
      elseif alert ~= nil and alert == alertStart and type(skill) == "number" and skill > 0 then
        alerts[e.source] = { skill = skill, handle = e.handle }
        hostile[e.source] = true
      elseif alerts[e.source] ~= nil then
        alerts[e.source].ended = e.tick
      end
    end
  end

  local hurt = before ~= nil and type(s.hp) == "number" and type(before.hp) == "number" and s.hp < before.hp
  if before ~= nil and s.rebound == true and before.rebound ~= true then
    detail("%s parry window opened: skill %s index %s", stamp(tick, now, s), tostring(s.cur), tostring(s.curSub))
  end
  if cast then releaseBlock(handle, s, tick, now) else dropHeld(handle, s, tick, now) end
  local t0 = trace and seconds() or nil
  local scan = scanNeeded(handle)
  if scan ~= scanning then
    scanning = scan
    -- Nothing prunes the timeline steps kept per monster while the entities are not listed.
    if not scan then skillMarkersOf = {} end
    note("%s entity scan %s", stamp(tick, now, s), scan and "on" or "off: not in battle, nothing followed")
  end
  local world = nil
  if scan then world = listEntities() else entityCount = 0 end
  local t1 = t0 and seconds()
  trackAlerts(handle, s, tick, now, lead, cast, hurt)
  local t2 = t0 and seconds()
  if world ~= nil then trackBullets(handle, s, tick, now, lead, cast, world, hurt) else bulletWarnings, bulletWarningIds = 0, nil end
  local t3 = t0 and seconds()
  if world ~= nil then
    trackMarkers(handle, s, tick, now, world)
    -- An enemy is forgotten once it is gone and none of its projectiles is left.
    for id in pairs(hostile) do
      if world.classOf[id] == nil and not world.owned[id] then hostile[id] = nil end
    end
  end
  if t0 ~= nil then scanTiming(tick, now, s, t1 - t0, t2 - t1, t3 - t2, seconds() - t3) else scanStats = nil end

  if autoTry ~= nil then
    local elapsed = tick - autoTry.tick
    if autoTry.block ~= nil and s.cur == autoTry.block and s.curSub == autoTry.sub then autoTry.last = tick end
    if not autoTry.opened and s.rebound == true then
      autoTry.opened = true
      note("%s auto parry window opened %d ticks after the cast", stamp(tick, now, s), elapsed)
    end
    if hurt and type(before.hp) == "number" then
      note("%s auto parry missed: hp %s->%s (window %s)", stamp(tick, now, s), tostring(before.hp), tostring(s.hp),
        autoTry.opened and "opened" or "never opened")
      autoTry = nil
    elseif elapsed > AUTO_WATCH_TICKS and not autoTry.quiet then
      note("%s auto parry: no hit within %d ticks of the cast (window %s)", stamp(tick, now, s), AUTO_WATCH_TICKS,
        autoTry.opened and "opened" or "never opened")
      autoTry.quiet = true
    end
    if autoTry ~= nil then
      -- The cast block skill should end by itself; one still running is reported with its state.
      if elapsed >= STUCK_TICKS and autoTry.last == tick then
        warn("stuck", "%s auto parry: block %s still running %d ticks after the cast: index %s state %s skillFrame %s",
          stamp(tick, now, s), tostring(autoTry.block), elapsed, tostring(s.curSub), tostring(s.state), tostring(s.frame))
        autoTry = nil
      elseif autoTry.last ~= tick and elapsed > AUTO_WATCH_TICKS then
        autoTry = nil
      end
    end
  end
end

-- Verbose only: what the game itself says about a dodge, so the timing and number of auto dodges can be
-- checked against it. DodgeBehavior is the step of the dodge skill's timeline that carries the dodge.
local dodgeStepsOf = {}     -- ["skill#index"] = its DodgeBehavior steps { from, to } (game config, read once)
local dodgeWatch = nil      -- { config, run, witch }: what the last update saw of the dodge config, skill and witch time
local DODGE_REPORT_TICKS = 60 -- a hit this long after an auto dodge is reported against that dodge

local function dodgeSteps(data, s, tick, now)
  local key = tostring(s.cur) .. "#" .. tostring(s.curSub)
  if dodgeStepsOf[key] ~= nil then return dodgeStepsOf[key] end
  local steps = peek(get(invoke(get(data, "skillProperty"), "GetSkill", s.cur, false), "skillPlayer"), "GetSkillPlayer", true)
  local found, listed, count = {}, {}, 0
  each(steps, function(_, pair)
    count = count + 1
    local b = peek(pair, "Value")
    listed[#listed + 1] = describeStep(b)
    local from, to = peek(b, "startFrame"), peek(b, "endFrame")
    if stepKind(b) == "DodgeBehavior" and type(from) == "number" and type(to) == "number" then
      found[#found + 1] = { from = from, to = to }
    end
  end)
  if count == 0 then return nil end
  dodgeStepsOf[key] = found
  note("%s dodge skill %s index %s timeline: %s", stamp(tick, now, s), tostring(s.cur), tostring(s.curSub), table.concat(listed, ", "))
  return found
end

local function reportDodge(data, s, before, tick, now, hurt)
  local dodging = evadeSlot ~= nil and s.curSlot == evadeSlot and s.cur ~= nil and s.cur > 0
  local steps = dodging and dodgeSteps(data, s, tick, now) or nil
  local shown = {}
  for i, w in ipairs(steps or {}) do shown[i] = w.from .. "-" .. w.to end
  local window = steps == nil and "unread" or (#shown > 0 and table.concat(shown, ",") or "none")
  local since = evade.tick ~= nil and type(tick) == "number" and tick - evade.tick or nil
  if dodging and (before == nil or before.cur ~= s.cur or before.curSub ~= s.curSub) then
    detail("%s dodge %s index %s started, last auto dodge cast %s ticks ago: DodgeBehavior at its frames %s", stamp(tick, now, s),
      tostring(s.cur), tostring(s.curSub), tostring(since), window)
  end
  if dodgeWatch == nil then dodgeWatch = {} end
  if not dodgeWatch.config then
    dodgeWatch.config = true
    local config = get(BigWorld.BattleConfigManager, "Data")
    note("dodge config: dodgeWitchTimeFrame %s, dodgeWitchTimeGap %s, dodgeWitchTimeDuration %s, witchTimeAttackExtendTime %s",
      tostring(peek(config, "dodgeWitchTimeFrame")), tostring(peek(config, "dodgeWitchTimeGap")),
      tostring(peek(config, "dodgeWitchTimeDuration")), tostring(peek(config, "witchTimeAttackExtendTime")))
  end
  -- How long each dodge skill stayed the hero's skill, and what followed it.
  if dodging and dodgeWatch.run == nil then
    dodgeWatch.run = { skill = s.cur, tick = tick }
  elseif not dodging and dodgeWatch.run ~= nil then
    detail("%s dodge %s was the hero's skill for %s ticks, then skill %s (slot %s)", stamp(tick, now, s),
      tostring(dodgeWatch.run.skill), tostring(type(tick) == "number" and tick - dodgeWatch.run.tick or nil), tostring(s.cur),
      tostring(s.curSlot))
    dodgeWatch.run = nil
  end
  -- BaseData.InWitchTime: the witch time a perfect evade grants.
  local inWitch = peek(data, "InWitchTime") == true
  if inWitch ~= (dodgeWatch.witch ~= nil) then
    if inWitch then
      dodgeWatch.witch = tick
      detail("%s witch time on, %s ticks after the last auto dodge cast, witchTimeLeftTime %s", stamp(tick, now, s), tostring(since),
        tostring(peek(data, "witchTimeLeftTime")))
    else
      detail("%s witch time off after %s ticks", stamp(tick, now, s),
        tostring(type(tick) == "number" and tick - dodgeWatch.witch or nil))
      dodgeWatch.witch = nil
    end
  end
  if hurt and (dodging or (since ~= nil and since <= DODGE_REPORT_TICKS)) then
    local where = dodging and "outside" or "after the dodge skill ended"
    if dodging and (steps == nil or type(s.frame) ~= "number") then where = "unknown" end
    for _, w in ipairs(dodging and type(s.frame) == "number" and steps or {}) do
      if s.frame >= w.from and s.frame <= w.to then where = "inside" end
    end
    note("%s hit taken %s ticks after the last auto dodge cast: %s DodgeBehavior %s, witch time %s",
      stamp(tick, now, s), tostring(since), where, window, tostring(inWitch))
  end
end

-- A Kibo battle is fought by the Kibos, and the other side's Kibos and their projectiles are hostile to the
-- controlled character like any monster's: in the live log three such battles brought 29 of their skills,
-- twelve auto dodges and no damage. Nothing is followed or cast for its length.
local kibo = nil            -- whether the last update was inside a Kibo battle; nil before the first one
local function inKiboBattle(s, tick, now)
  local ok, inside = pcall(function() return BigWorld.BattleManager.IsInKiBoBattle() end)
  if not ok then report("BattleManager.IsInKiBoBattle", inside) end
  inside = ok and inside == true
  if inside ~= kibo then
    if inside or kibo ~= nil then
      note("%s Kibo battle %s", stamp(tick, now, s), inside and "started: auto evade/parry off" or "over")
    end
    kibo = inside
  end
  return inside
end

-- Drops everything remembered about attacks in progress; the next scan follows monsters already mid-skill.
local function resetTracking()
  dodgeWatch = nil
  autoTry, held, protectUntil, witch, witchUntil, heldArea = nil, nil, nil, nil, nil, nil
  holdNoted = false
  alerts, bullets, bulletMarkers, skillMarkersOf = {}, {}, {}, {}
  markerInside, markerDodged, markerAfter = {}, {}, {}
  reseed = true
end

-- What the host last set through M.configure; everything is off until then.
local cfg = { enabled = false, verbose = false, targets = nil, autoOn = false, lead = nil }

-- The host calls this after installing the module and whenever a setting changes.
-- enabled: replace the normal attack a click asks for with the chosen follow-up hit;
-- verbose: log every state change and replacement (read failures are always reported, once each);
-- targets: [heroConfigId] = { entry = { skillId, index }, ["skillId#index"] = true, ... };
-- autoOn: auto evade/parry: block `lead` ticks before each parryable hit and dodge the others; while the
-- hero uses a 星響 or 星極 skill, only with options.interrupt;
-- options: the user's dodge options, the parry window, the dodge-cancel hero and the quick-charge switches, by the names of `opt`.
function M.configure(enabled, verbose, targets, autoOn, lead, options)
  cfg.enabled, cfg.verbose, cfg.targets, cfg.autoOn, cfg.lead = enabled, verbose, targets, autoOn, lead
  if type(options) == "table" then
    for name, default in pairs(opt) do
      if type(options[name]) == type(default) then opt[name] = options[name] end
    end
  end
  return "configured"
end

-- Dodge cancel (opt.cancelHero): the hero's dodge does not reset its normal-attack chain, so a back dodge cut
-- short by the next attack reaches the following chain step sooner than the step's own timeline lets it start.
-- The first two steps of the chain are cancelled before their hits, so the third step is reached as early as
-- possible and plays in full: as soon as the game lets a skill interrupt the step and the step's own opening
-- steps (InjectToOwnElement, BoardCast) are over. Cancelled at frame 0, before those ran, the second step lost
-- the chain in the live log and the dodge attack played out alone. A step is left alone once waiting for its
-- own next-attack window is as fast. Everything is read from the running skill's timeline.
-- From the cast of the back dodge to the next chain step, in the live log: 4-6 ticks.
local CANCEL_ATTACK_TICKS = 3 -- ticks into the back dodge after which the module asks for the dodge attack itself
-- steps["skill#index"] = { open = first frame it may be cancelled, window = first frame of its next-attack
-- window, next = "skill#index" that window leads to } or false; second[hero] = the chain's second step;
-- run = the step now running; dodge = the back dodge in flight; costFrames = the 4-6 ticks above in skill frames,
-- since it is compared with the frames left to the step's window (the cancelled steps have not hit yet, so no hit
-- stop slows their frames against game time).
local cancel = { steps = {}, second = {}, costFrames = 6 }

local function cancelStep(data, s)
  local key = tostring(s.cur) .. "#" .. tostring(s.curSub)
  local found = cancel.steps[key]
  if found ~= nil then return found end
  openPrivate()
  local steps = peek(get(invoke(get(data, "skillProperty"), "GetSkill", s.cur, false), "skillPlayer"), "GetSkillPlayer", true)
  local count, open, ready, window, target = 0, nil, 0, nil, nil
  each(steps, function(_, pair)
    count = count + 1
    local b = peek(pair, "Value")
    local kind, from, to = stepKind(b), peek(b, "startFrame"), peek(b, "endFrame")
    if type(from) ~= "number" then return end
    if kind == "InjectToOwnElementBehavior" or kind == "BoardCastBehavior" then
      if type(to) == "number" and to > ready then ready = to end
    end
    if kind ~= "EventBridgeBehavior" then return end
    local bridge = tostring(peek(b, "m_type"))
    if bridge:find("^InterruptSkill") then
      if open == nil or from < open then open = from end
    elseif bridge:find("^ContinuousAttack") then
      if window == nil or from < window then
        window, target = from, tostring(peek(b, "m_skillId")) .. "#" .. tostring(peek(b, "m_skillIndex"))
      end
    end
  end)
  if count == 0 then return nil end  -- the timeline is not there yet: read again on the next update
  found = open ~= nil and window ~= nil and { open = math.max(open, ready), window = window, next = target } or false
  cancel.steps[key] = found
  return found
end

local chiyo0

local function cancelCast(handle, data, slotName, s, tick, expected)
  local slot = number(get(BigWorld.ESkillSlotType, slotName))
  local skill = slot ~= nil
    and number(get(invoke(get(data, "skillProperty"), "GetSkillBySlot", slot), "id"))
    or nil
  if type(skill) ~= "number" or skill <= 0 then
    return nil, "the hero has no " .. slotName .. " skill"
  end

  if chiyo0 ~= nil and s ~= nil and s.hero == chiyo0.HERO then
    if type(tick) ~= "number" then
      return nil, "missing tick"
    end
    if chiyo0.flashTick == tick
      or (opt.chiyoSkill and chiyo0.lastActionTick == tick) then
      return nil, "another rotation action already submitted"
    end

    if slotName == "EvadeBack" then
      local ready, _, why, charges = chiyo0.skillReady(data, "EvadeBack")
      if ready ~= chiyo0.EVADE_BACK or ready ~= skill
        or type(charges) ~= "number" or charges <= 0 then
        return nil, "EvadeBack unavailable: " .. tostring(why)
      end
    elseif slotName == "EvadeAttack" then
      if skill ~= chiyo0.EVADE_ATTACK then
        return nil, "unexpected EvadeAttack skill"
      end
    end

    if expected ~= nil then
      if not chiyo0.liveCancelQueueAllowed(data, s, expected) then
        return nil, "live cancel queue changed"
      end
    else
      if not chiyo0.liveQueueAllowed(data, s, false) then
        return nil, "live skill queue changed"
      end
    end

    chiyo0.flashTick = tick
    if opt.chiyoSkill then chiyo0.lastActionTick = tick end
  end

  local ok, result = pcall(function() return BigWorld.SkillUtility.CastNextSkill(handle, skill, 0) end)
  if not ok then return nil, tostring(result) end
  if result == false then return nil, "CastNextSkill returned false" end
  return skill
end

local function cancelAttack(handle, data, s, tick, now)
  if opt.cancelHero == 0 or s.hero ~= opt.cancelHero or type(tick) ~= "number" then
    cancel.run, cancel.dodge = nil, nil
    return
  end

  local key = type(s.cur) == "number" and s.cur > 0
    and (tostring(s.cur) .. "#" .. tostring(s.curSub)) or nil

  local dodge = cancel.dodge
  if dodge ~= nil then
    if key == dodge.next then
      note("%s dodge cancel: %s started %d ticks after the dodge was cast (%s)",
        stamp(tick, now, s), key, tick - dodge.tick,
        dodge.asked and "dodge attack asked by the module" or "attack pressed by the player")
      recovered("cancelDodge")
      cancel.dodge = nil

    elseif tick < dodge.tick or tick - dodge.tick > PENDING_TICKS then
      if dodge.started == nil then
        warn("cancelDodge", "%s dodge cancel: back dodge %s did not start within %d ticks",
          stamp(tick, now, s), tostring(dodge.skill), PENDING_TICKS)
      else
        note("%s dodge cancel: %s not reached within %d ticks, now in skill %s",
          stamp(tick, now, s), tostring(dodge.next), PENDING_TICKS, tostring(key))
      end
      cancel.dodge = nil

    elseif s.cur == dodge.skill then
      dodge.started = dodge.started or tick

      if not dodge.asked and tick - dodge.started >= CANCEL_ATTACK_TICKS then
        if s.nextId == nil or (type(s.nextId) == "number" and s.nextId <= 0) then
          dodge.asked = true

          local skill, err = cancelCast(handle, data, "EvadeAttack", s, tick)
          if skill ~= nil then
            dodge.actualAttackSkill = skill
          else
            warn("cancelDodge", "%s dodge cancel: dodge attack not cast: %s",
              stamp(tick, now, s), tostring(err))
          end
        elseif s.nextId == dodge.attackSkill or s.nextId == dodge.actualAttackSkill then
          dodge.asked = true
        else
          note("%s dodge cancel: queued skill %s takes priority",
            stamp(tick, now, s), tostring(s.nextId))
          cancel.dodge = nil
        end
      end

    elseif dodge.started ~= nil and key ~= nil
      and s.cur ~= dodge.skill
      and s.cur ~= dodge.attackSkill
      and s.cur ~= dodge.actualAttackSkill then
      note("%s dodge cancel: %s superseded by %s after %d ticks",
        stamp(tick, now, s), tostring(dodge.next), key, tick - dodge.tick)
      cancel.dodge = nil
    end
  end

  local run = cancel.run
  if key == nil then
    cancel.run = nil
    return
  end

  if run == nil or run.key ~= key
    or (type(s.frame) == "number" and run.frame ~= nil and s.frame < run.frame) then
    run = { key = key }
    cancel.run = run
  end

  run.frame = type(s.frame) == "number" and s.frame or run.frame

  local opening = s.cur == s.attackSkill and s.curSub == 0
  if not opening and key ~= cancel.second[s.hero] then return end

  local step = cancelStep(data, s)
  if not step then return end

  if opening then
    cancel.second[s.hero] = step.next
  end

  if run.done or cancel.dodge ~= nil or type(s.frame) ~= "number" then return end
  if s.frame < step.open or step.window - s.frame <= cancel.costFrames then return end

  -- Preserve queued player skills. Only the expected normal continuation
  -- may be replaced by the existing back-dodge cancel.
  if s.nextId ~= nil then
    if type(s.nextId) ~= "number" then return end
    if s.nextId > 0 then
      local nextKey = tostring(s.nextId) .. "#" .. tostring(s.nextIndex)
      if nextKey ~= step.next then return end
    end
  end

  -- Retry an opener sharing the E tail tick while its window is open.
  if s.hero == chiyo0.HERO and (chiyo0.flashTick == tick
    or (opt.chiyoSkill and chiyo0.lastActionTick == tick)) then return end
  run.done = true

  local skill, err = cancelCast(handle, data, "EvadeBack", s, tick, step.next)
  if skill == nil then
    warn("cancelDodge", "%s dodge cancel: back dodge not cast: %s",
      stamp(tick, now, s), tostring(err))
    return
  end

  local eaSlot = number(get(BigWorld.ESkillSlotType, "EvadeAttack"))
  local eaSkill = eaSlot ~= nil
    and number(get(invoke(get(data, "skillProperty"), "GetSkillBySlot", eaSlot), "id"))
    or nil

  cancel.dodge = {
    skill = skill,
    tick = tick,
    next = step.next,
    attackSkill = eaSkill,
    actualAttackSkill = nil,
  }

  note("%s dodge cancel: %s at its frame %d (cancelled from %d, next attack from %d), back dodge %s cast",
    stamp(tick, now, s), key, s.frame, step.open, step.window, tostring(skill))
end

-- Quick charge (opt.quickCharge): a charge skill's opening step holds one Charging bridge per charge stage. Letting
-- go of the key inside a bridge's frames starts that bridge's skill; holding it past the last bridge plays the
-- fully charged attack from the step's own timeline. When the controlled hero enters such a step, the step is
-- run forward to the frame its last bridge ends, one frame per SkillPlayer.Update so every step on the way still
-- runs, and from there the game plays it as if the key had been held all along. Casting the last bridge's skill
-- instead was tried: one hero's is a weaker attack than the held one, and another's was refused in one variant.
-- A step with a LoopBehavior instead waits inside its loop, fully charged, for the key to be let go, which
-- starts the last bridge's skill: it is run forward to the loop's first frame only, since a pass of the loop
-- applies the step's effects again. A step may also start its charged attack by itself on the way; the run
-- forward ends there.
-- A step counts only when its stages lead to different skills (a block skill's bridges all lead to the same one)
-- and it deals no damage of its own before its last stage ends (a channelled skill hits while the key is held,
-- and its last bridge is the way out of it). A loop that starts outside the last stage is no shape met so far,
-- and such a step is left alone.
-- Which heroes have such a step is not written down anywhere: the game's hero table is scanned with the same
-- rule, a few skills per update, and the result is the list the settings window offers (M.chargeHeroes).
-- stages[skill] = { [step index] = { from, to = frames of the last stage, key = its "skill#index",
-- stop = the frame the step is run forward to } or false };
-- scan = the scan in progress; supported = { [hero] = true } and list = its "id=name" lines once it is done;
-- run = the step now running.
local CHARGE_SCAN_SECONDS = 0.002  -- time one update may spend on the scan
local charge = { stages = {} }

-- From the skill's static config, the same data for every hero whether or not it is in the scene.
local function chargeStages(skill)
  local found = charge.stages[skill]
  if found ~= nil then return found end
  found = {}
  charge.stages[skill] = found  -- kept when the read below fails: one unreadable skill is not read again
  local MMap = CS.Azur.Core.MMap
  charge.read = charge.read or xlua.get_generic_method(MMap.ConfigObject, "TryReadAs")
  local control = BigWorld.SkillConfigManager.GetById(skill)
  if control == nil or control.isValidConfig ~= true then return found end
  local function walk(array, visit)
    local enumerator = array:GetEnumerator()
    while enumerator:MoveNext() do visit(enumerator.Current) end
  end
  local index = 0
  walk(control.skillPlayers, function(player)
    local firstHit, first, last, loop = nil, nil, nil, nil
    walk(player.skillTrackDatas, function(trackId)
      local track = charge.read(MMap.ConfigBehaviorlineTrackControlData)(MMap.ConfigUObjectTable.GetConfigObject(trackId))
      walk(track.behaviorlineControl, function(line)
        walk(line.behaviorList, function(behaviorId)
          local object = MMap.ConfigUObjectTable.GetConfigObject(behaviorId)
          local kind = tostring(object.runtimeType):match("([%w_]+):") or tostring(object.runtimeType)
          if kind == "ConfigEventBridgeBehaviorData" then
            local bridge = charge.read(MMap[kind])(object)
            if tostring(bridge.bridge):find("^Charging") then
              local stage = { from = bridge.startFrame, to = bridge.startFrame + bridge.frameCount,
                key = tostring(bridge.skillId) .. "#" .. tostring(bridge.skillIndex) }
              if first == nil or stage.from < first.from then first = stage end
              if last == nil or stage.from > last.from then last = stage end
            end
          elseif kind == "ConfigLoopBehaviorData" then
            local from = charge.read(MMap[kind])(object).startFrame
            if loop == nil or from < loop then loop = from end
          elseif kind:find("InjectToTarget", 1, true) then
            local from = charge.read(MMap[kind])(object).startFrame
            if firstHit == nil or from < firstHit then firstHit = from end
          end
        end)
      end)
    end)
    local key = tostring(skill) .. "#" .. tostring(index)
    local stage = last ~= nil and last.key ~= first.key and last.key ~= key and (firstHit == nil or firstHit >= last.to) and last or false
    if stage and loop == nil then
      stage.stop = stage.to
    elseif stage and loop >= stage.from and loop < stage.to then
      stage.stop = loop
    else
      stage = false
    end
    found[index] = stage
    index = index + 1
  end)
  return found
end

-- The last charge stage of the skill's step, or false. A skill that cannot be read has none.
local function chargeStage(skill, index)
  local ok, stages = pcall(chargeStages, skill)
  if not ok then
    report("charge stages of skill " .. tostring(skill), stages)
    return false
  end
  return stages[index] or false
end

-- The hero's name in the client's language and the skills its table row lists.
local function chargeHero(id)
  local row = CS.Azur.Gameplay.Table.TDHeroTable.GetData(id, false)
  local hero = { id = id, name = tostring(id), skills = {}, next = 1 }
  local name = get(get(row, "name"), "value")
  if type(name) ~= "string" or name == "" or name:find("[\r\n=]") then name = get(row, "englishName") end
  if type(name) == "string" and name ~= "" and not name:find("[\r\n=]") then hero.name = name end
  local seen = {}
  local function add(skill)
    skill = number(skill)
    if skill ~= nil and skill > 0 and not seen[skill] then
      seen[skill] = true
      hero.skills[#hero.skills + 1] = skill
    end
  end
  add(get(row, "attackSkill"))
  each(get(row, "skillList"), function(_, pair) add(pair.Value) end)
  each(get(row, "aerialSkillList"), function(_, pair) add(pair.Value) end)
  each(get(row, "backupSkillList"), function(_, skill) add(skill) end)
  return hero
end

local function chargeScan(tick, now, s)
  if charge.list ~= nil then return end
  local scan = charge.scan
  if scan == nil then
    scan = { ids = {}, at = 1, lines = {}, supported = {}, skills = 0, started = tick }
    each(CS.Azur.Gameplay.Table.TDHeroTable.GetAllHeroList(), function(_, id) scan.ids[#scan.ids + 1] = number(id) end)
    table.sort(scan.ids)
    charge.scan = scan
  end
  local deadline = os.clock() + CHARGE_SCAN_SECONDS
  repeat
    local hero = scan.hero
    if hero == nil then
      local id = scan.ids[scan.at]
      if id == nil then
        charge.supported, charge.list, charge.scan = scan.supported, table.concat(scan.lines, "\n"), nil
        note("%s quick charge: %d of %d heroes have a charge step (%s), %d skills read over %d ticks", stamp(tick, now, s),
          #scan.lines, #scan.ids, charge.list:gsub("\n", ", "), scan.skills, tick - scan.started)
        return
      end
      scan.at = scan.at + 1
      local ok, read = pcall(chargeHero, id)
      if ok then scan.hero = read else report("charge scan of hero " .. tostring(id), read) end
    else
      local skill = hero.skills[hero.next]
      hero.next = hero.next + 1
      if skill == nil then
        scan.hero = nil
      else
        scan.skills = scan.skills + 1
        local ok, stages = pcall(chargeStages, skill)
        if not ok then
          report("charge stages of skill " .. tostring(skill), stages)
        else
          for _, stage in pairs(stages) do
            if stage then
              scan.supported[hero.id] = true
              scan.lines[#scan.lines + 1] = tostring(hero.id) .. "=" .. hero.name
              scan.hero = nil  -- one is enough; the hero's other skills are read when it uses them
              break
            end
          end
        end
      end
    end
  until os.clock() >= deadline
end

local function chargeAttack(handle, data, s, tick, now)
  if not opt.quickCharge or type(tick) ~= "number" then
    charge.run = nil
    return
  end
  -- A hero table that cannot be listed on this client leaves quick charge without heroes; the module's other
  -- features go on. An empty list also ends the host's asking for it.
  local scanned, err = pcall(chargeScan, tick, now, s)
  if not scanned then
    report("quick charge hero scan", err)
    charge.supported, charge.list, charge.scan = {}, "", nil
  end
  if charge.supported == nil or not charge.supported[s.hero] or opt.chargeOff[s.hero] then
    charge.run = nil
    return
  end
  local key = type(s.cur) == "number" and s.cur > 0 and (tostring(s.cur) .. "#" .. tostring(s.curSub)) or nil
  if key == nil then
    charge.run = nil
    return
  end
  local run = charge.run
  -- The same step entered again starts over from its first frames; a loop only goes back to its own first frame,
  -- which is where the run forward stopped.
  if run == nil or run.key ~= key or (type(s.frame) == "number" and run.frame ~= nil and s.frame < run.frame
      and (run.stop == nil or s.frame < run.stop)) then
    run = { key = key }
    charge.run = run
  end
  run.frame = type(s.frame) == "number" and s.frame or run.frame
  if run.done then return end
  run.done = true
  local stage = chargeStage(s.cur, s.curSub)
  if not stage then return end
  run.stop = stage.stop
  local player = get(invoke(get(data, "skillProperty"), "GetSkill", s.cur, false), "skillPlayer")
  local from, frame, updates, handed = nil, nil, 0, false
  local z = s.hero == chiyo0.HERO and s.cur == chiyo0.Z and chiyo0.autoZ
  if z and z.sub ~= s.curSub then z = nil end
  if z and z.advanced then return end
  if z then z.advanced = true end
  local reason, dist, limit, stale = "target", nil, nil, 0
  local ok, err = pcall(function()
    frame = player.subSkillPlayer:GetCurrentFrame()
    from = frame
    -- An update of one frame's time can fall short of a whole frame, hence the allowance in the bound.
    dist = stage.stop - frame
    limit = 2 * dist + 4
    if z and player.currentSubSkillIndex ~= z.sub then
      reason = "opener changed"
      return
    end
    while frame < stage.stop and updates < limit do
      player:Update(1 / TICK_RATE)
      updates = updates + 1
      local step = player.subSkillPlayer
      if step == nil or player.currentSubSkillIndex ~= s.curSub then
        handed = true  -- the game went on to its next step or skill by itself
        break
      end
      local nextFrame = step:GetCurrentFrame()
      if z then
        if nextFrame < frame then reason = "rewind"; break end
        stale = nextFrame == frame and stale + 1 or 0
        if stale >= 16 then reason = "stalled"; break end
        -- Estimate cost from actual whole-frame progress, never enlarge dt.
        -- At 1/5 speed the original two updates per frame run out early.
        if updates % 20 == 0 and nextFrame > from and nextFrame < stage.stop then
          local needed = math.ceil(dist * updates / (nextFrame - from)) + 20
          limit = math.min(6 * dist + 20, math.max(limit, needed))
        end
      end
      frame = nextFrame
    end
  end)
  if z then
    local after = get(player, "subSkillPlayer")
    local index = get(player, "currentSubSkillIndex")
    local actual = after and invoke(after, "GetCurrentFrame")
    if not ok then reason = "error"
    elseif handed then reason = "handoff"
    elseif reason == "target" and frame < stage.stop then reason = "budget" end
    note("%s chiyo0 [S0] auto-Z advance #%s@%s -> #%s@%s target=%d updates=%d/%s result=%s bridge=%s",
      stamp(tick, now, s), tostring(z.sub), tostring(from), tostring(index),
      tostring(actual), stage.stop, updates, tostring(limit), reason, tostring(stage.key))
  end
  if not ok or frame == nil or not (handed or frame >= stage.stop) then
    warn("quickCharge", "%s quick charge: %s run forward from frame %s to %s of %d in %d updates: %s", stamp(tick, now, s), key,
      tostring(from), tostring(frame), stage.stop, updates, ok and "stopped short" or tostring(err))
    return
  end
  recovered("quickCharge")
  if updates == 0 then return end  -- already there, as when the module is installed in the middle of the step
  note("%s quick charge: %s run forward from frame %d to %d in %d updates, %s (last charge stage frames %d-%d, to %s)",
    stamp(tick, now, s), key, from, frame, updates,
    handed and "where the game went on by itself" or stage.stop < stage.to and "the first frame of its loop" or "the end of its last charge stage",
    stage.from, stage.to, stage.key)
end

-- The heroes quick charge can act on, as "id=name" lines with the name in the client's language, for the settings
-- window; "pending" until the scan is done, which it only starts once quick charge is switched on.
function M.chargeHeroes()
  if charge.list == nil then return "pending" end
  return "listed", charge.list
end

-- ------------------------------------------------------------------------------------------------
-- Chiyo S0 only. Reserve R for manual input. Prefer E over quick-charged Z.
chiyo0 = {
  HERO = 104001,
  zStops = {[0]=110, [3]=50},
  A1 = 10400101,
  A2 = 10400102,
  A3 = 10400103,
  A4 = 10400104,
  A5 = 10400105,
  Z = 10400110,
  E = 10400112,
  R = 1040010113,
  EVADE_BACK = 10400124,
  EVADE_ATTACK = 10400115,
  PERFECT_COUNTER = 10400148,
  FIRE_BUFF = 104001132,

  -- S0 443 observation.
  -- Timeouts are conservative policy values, not measured skill frames.
  AXIS_443 = {
    enabled = true,

    fullFire = 6,
    firstA4Fire = 1,
    afterRFire = 5,
    secondA4Fire = 0,
    afterEFire = 3,

    maxTicks = 1800,
    maxIdleTicks = 90,
    maxWaitRTicks = 180,
    maxWaitETicks = 180,
  },

  axis443 = nil,

  E_DEBOUNCE_TICKS = 30,
  E_RETRY_TICKS = 4,
  E_QUEUE_GRACE_TICKS = 8,
  E_MAX_ATTEMPTS = 2,

  A4_SAFE_CUT = 26,
  A5_GRACE_FRAMES = 6,

  TRANSITION_GRACE_TICKS = 4,
  MID_TIMEOUT_TICKS = 180,

  DODGE_MAX_ATTEMPTS = 3,
  DODGE_RETRY_TICKS = 2,
  BACK_DODGE_RETRY_TICKS = 3,

  TAIL_MAX_ATTEMPTS = 3,
  TAIL_RETRY_TICKS = 2,

  PROFILES = {
    S0 = {
      name = "S0",
      axis443 = true,
      autoEOnA4 = true,
      autoEMaxFire = 3,
      eTailChainAtk = true,
      midA3CancelE = true,
      midA3CancelZ = true,
      midA3MaxFire = 3,
    },
  },

  timelines = {},
  profileWarned = false,

  eRun = nil,
  ePending = nil,
  eTail = nil,

  lastA3Tick = nil,
  midA3 = nil,
  midDodge = nil,

  lastECastTick = nil,
  lastActionTick = nil,
}

-- Reset transient rotation state. Entity changes also discard timelines.
function chiyo0.reset(clearCache)
  chiyo0.autoZ, chiyo0.lastZTick = nil, nil
  if clearCache then chiyo0.flashTick = nil end
  chiyo0.axis443 = nil
  chiyo0.eRun = nil
  chiyo0.ePending = nil
  chiyo0.eTail = nil
  chiyo0.lastA3Tick = nil
  chiyo0.midA3 = nil
  chiyo0.midDodge = nil
  chiyo0.lastECastTick = nil
  chiyo0.lastActionTick = nil

  if clearCache then
    chiyo0.timelines = {}
    chiyo0.profileWarned = false
  end
end

-- Accept finite Lua numbers, complete decimal strings and the observed
-- Fix64/FP representation "<seconds>: <signed integer hash>".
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

function chiyo0.resolveProfile(data)
  local star = number(get(data, "star"))
  if star ~= 0 then
    if not chiyo0.profileWarned then
      emit("I", "Chiyo rotation paused: only S0 is supported (HeroData.star=%s)", tostring(star))
      chiyo0.profileWarned = true
    end
    return nil
  end
  chiyo0.profileWarned = false
  return chiyo0.PROFILES.S0
end

-- An absent fire buff in a readable collection means zero stacks.
-- An unreadable matching buff invalidates the entire observation.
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

-- Returns skillId, diagnostic cooldown value, reason and current charges.
-- Native readiness is authoritative. Raw coolTime is diagnostic only.
function chiyo0.skillReady(data, slotName)
  local slot = number(get(BigWorld.ESkillSlotType, slotName))
  if slot == nil then
    return nil, nil, "no_slot", nil
  end

  local prop = get(data, "skillProperty")
  if prop == nil then
    return nil, nil, "no_prop", nil
  end

  local sk = invoke(prop, "GetSkillBySlot", slot)
  local id = number(get(sk, "id"))

  if type(id) ~= "number" or id <= 0 then
    return nil, nil, "no_skill", nil
  end

  local cd = get(sk, "coolDown")
  local ct = cd ~= nil
    and chiyo0.fpNumber(get(cd, "coolTime")) or nil
  local chg = cd ~= nil
    and number(get(cd, "currentChargeCount")) or nil

  local rel = get(sk, "CanReleaseState")
  local skReady = invoke(sk, "Ready")
  local cdReady = nil
  local cdInCD = nil

  if cd ~= nil then
    cdReady = invoke(cd, "Ready")
    cdInCD = invoke(cd, "InCD")
  end

  -- EvadeBack requires an actual available charge.
  if slotName == "EvadeBack" then
    if type(chg) ~= "number" or chg ~= chg
      or chg < 0 or chg ~= math.floor(chg) then
      return nil, ct, "charge_unreadable", chg
    end

    if chg == 0 then
      return nil, ct, "no_charge", chg
    end
  end

  -- CanReleaseState reads false while another skill of the hero still runs (live log: the back dodge at
  -- A1/A2 frames 1-2 and E at A4 frame 26, each with Ready() true), and CastNextSkill interrupts that skill
  -- on purpose: it only blocks a skill that does not report itself ready.
  if rel == false and skReady ~= true then
    return nil, ct, string.format("cant_release(skR=%s,cdR=%s,inCD=%s)",
      tostring(skReady), tostring(cdReady), tostring(cdInCD)), chg
  end

  if rel ~= true and rel ~= false then
    return nil, ct, "release_unreadable", chg
  end

  -- Never override an explicit native skill rejection.
  if skReady == false then
    return nil, ct, "skill_not_ready", chg
  end

  if slotName == "EvadeBack" then
    -- A charge may be recovering while another remains usable.
    if skReady == true then
      return id, ct, "ready", chg
    end

    if cdReady == true and cdInCD == false then
      return id, ct, "ready", chg
    end

    if cdReady == false or cdInCD == true then
      return nil, ct, "cooldown", chg
    end

    return nil, ct, "ready_unreadable", chg
  end

  -- Cooldown alone cannot confirm an affordable ultimate.
  if slotName == "UltraSkill" and skReady ~= true then
    return nil, ct, "ultimate_unconfirmed", chg
  end

  -- Skill2 can be ready with currentChargeCount == 0,
  -- even when chargeMaxCount is positive.
  if cdReady == false or cdInCD == true then
    return nil, ct, "cooldown", chg
  end

  if skReady == true or cdReady == true then
    return id, ct, "ready", chg
  end

  return nil, ct, "ready_unreadable", chg
end

-- A nil or non-positive nextId represents an empty skill queue.
function chiyo0.queueEmpty(s)
  return s.nextId == nil
    or (type(s.nextId) == "number" and s.nextId <= 0)
end

-- Only the explicitly allowed A5 continuation may be displaced by auto-E.
function chiyo0.canAutoE(s, tick)
  return cancel.dodge == nil
    and chiyo0.midDodge == nil
    and chiyo0.midA3 == nil
    and chiyo0.lastActionTick ~= tick
    and (chiyo0.queueEmpty(s) or s.nextId == chiyo0.A5)
end

-- Refresh the queue immediately before submitting a rotation request.
-- A failed refresh or a changed active skill rejects the request.
function chiyo0.liveQueueAllowed(data, s, allowA5)
  local ok, live = pcall(snapshot, data)

  if not ok or live == nil then return false end
  if live.entity ~= s.entity or live.hero ~= s.hero then return false end
  if live.cur ~= s.cur or live.curSub ~= s.curSub then return false end

  if type(live.frame) ~= "number" or live.frame < 0 then return false end

  if type(s.frame) == "number" and live.frame < s.frame then
    return false
  end

  return chiyo0.queueEmpty(live)
    or (allowA5 and live.nextId == chiyo0.A5)
end

function chiyo0.liveCancelQueueAllowed(data, s, expected)
  local ok, live = pcall(snapshot, data)

  if not ok or live == nil then return false end
  if live.entity ~= s.entity or live.hero ~= s.hero then return false end
  if live.cur ~= s.cur or live.curSub ~= s.curSub then return false end
  if type(live.frame) ~= "number" or live.frame < 0 then return false end
  if type(s.frame) == "number" and live.frame < s.frame then return false end
  if chiyo0.queueEmpty(live) then return true end
  if type(live.nextId) ~= "number" or live.nextId <= 0 then return false end

  -- Only A2/A3 normal continuations can be displaced.
  if live.nextId ~= chiyo0.A2 and live.nextId ~= chiyo0.A3 then
    return false
  end

  local key = tostring(live.nextId) .. "#" .. tostring(live.nextIndex)
  return key == expected
end

-- A void CastNextSkill result is accepted as a submitted request.
-- An explicit false return or Lua exception is a failed submission.
function chiyo0.castNext(handle, skill, tick)
  chiyo0.lastActionTick = tick

  local ok, result = pcall(function()
    return BigWorld.SkillUtility.CastNextSkill(handle, skill, 0)
  end)

  if not ok then return false, tostring(result) end
  if result == false then return false, "CastNextSkill returned false" end

  return true, nil
end

-- Read the current sub-step's hit end, interrupt and attack bridge frames.
function chiyo0.stepTimeline(data, s, tick, now)
  if type(s.cur) ~= "number" or s.cur <= 0
    or type(s.curSub) ~= "number" then
    return nil
  end

  local key = tostring(s.cur) .. "#" .. tostring(s.curSub)
  local cached = chiyo0.timelines[key]
  if cached ~= nil then return cached end

  local count = 0
  local lastHit, open, window, windowEnd = nil, nil, nil, nil

  local ok, err = pcall(function()
    openPrivate()

    local prop = get(data, "skillProperty")
    local skill = invoke(prop, "GetSkill", s.cur, false)
    local player = get(skill, "skillPlayer")
    local steps = peek(player, "GetSkillPlayer", true)

    if steps == nil then return end

    each(steps, function(_, pair)
      local b = peek(pair, "Value")
      if b == nil then return end

      local kind = stepKind(b)
      local from = peek(b, "startFrame")
      local to = peek(b, "endFrame")

      if type(from) ~= "number" or from ~= from
        or from < 0 or from == math.huge then
        return
      end

      if type(kind) ~= "string" or kind == "" then return end

      local validEnd = type(to) == "number"
        and to == to and to >= from and to < math.huge

      if kind:find("InjectToTarget", 1, true)
        or kind:find("CreateBullet", 1, true)
        or kind:find("IndependentSkill", 1, true) then

        count = count + 1

        local finish = validEnd and to or from
        if lastHit == nil or finish > lastHit then
          lastHit = finish
        end

      elseif kind == "EventBridgeBehavior" then
        local bridge = tostring(peek(b, "m_type"))

        if bridge:find("^InterruptSkill") then
          count = count + 1

          if open == nil or from < open then
            open = from
          end

        elseif bridge:find("^ContinuousAttack") then
          count = count + 1

          if window == nil or from < window then
            window = from
            windowEnd = validEnd and to or nil
          elseif from == window and validEnd
            and (windowEnd == nil or to > windowEnd) then
            windowEnd = to
          end
        end
      end
    end)
  end)

  if not ok then
    report("chiyoTimeline", err)
    return nil
  end

  if count == 0 then return nil end

  local cut = nil

  if lastHit ~= nil then
    cut = math.max(lastHit + 1, open or 0)
  elseif window ~= nil then
    cut = window > 3 and math.max(open or 0, window - 3) or window
  elseif open ~= nil then
    cut = open
  end

  if s.cur == chiyo0.A4 and s.curSub == 0 then
    cut = math.max(cut or 0, chiyo0.A4_SAFE_CUT)
  end

  local info = {
    lastHit = lastHit,
    open = open,
    window = window,
    windowEnd = windowEnd,
    cut = cut,
  }

  local cacheable = false

  if s.cur == chiyo0.E then
    cacheable = lastHit ~= nil and window ~= nil
  elseif s.cur == chiyo0.Z then
    cacheable = lastHit ~= nil
  elseif s.cur == chiyo0.A4 then
    cacheable = lastHit ~= nil and open ~= nil
  else
    cacheable = lastHit ~= nil or window ~= nil
  end

  if cacheable then
    chiyo0.timelines[key] = info

    note("%s chiyo0 timeline %s: lastHit=%s open=%s window=%s windowEnd=%s cut=%s",
      stamp(tick, now, s), key, tostring(lastHit), tostring(open),
      tostring(window), tostring(windowEnd), tostring(cut))
  end

  return info
end

-- Confirm only after the requested E becomes the current skill.
-- A queued E receives a bounded startup grace period.
function chiyo0.confirmAutoE(s, tick, now, prof)
  local ep = chiyo0.ePending
  if ep == nil then return end

  if tick < ep.tick then
    chiyo0.ePending = nil
    return
  end

  local age = tick - ep.tick

  if s.cur == ep.skill then
    chiyo0.lastECastTick = tick
    chiyo0.ePending = nil
    chiyo0.midA3 = nil
    chiyo0.lastA3Tick = nil

    if prof.eTailChainAtk then
      chiyo0.eTail = {
        tick = tick,
        attempts = 0,
        done = false,
      }
    end

    recovered("chiyoAutoE")

    note("%s chiyo0 [%s] auto-E (%d) started after %d ticks",
      stamp(tick, now, s), prof.name, ep.skill, age)

    return
  end

  if s.nextId == ep.skill then
    if ep.queuedTick == nil then
      ep.queuedTick = tick

      note("%s chiyo0 [%s] auto-E (%d) queued; waiting for startup",
        stamp(tick, now, s), prof.name, ep.skill)
    end

    if age < chiyo0.E_RETRY_TICKS + chiyo0.E_QUEUE_GRACE_TICKS then
      return
    end

  elseif not chiyo0.queueEmpty(s) and s.nextId ~= chiyo0.A5 then
    note("%s chiyo0 [%s] auto-E superseded by queued skill %s",
      stamp(tick, now, s), prof.name, tostring(s.nextId))

    chiyo0.ePending = nil
    return

  elseif type(s.cur) == "number" and s.cur > 0
    and s.cur ~= chiyo0.A4 and s.cur ~= chiyo0.A5 then
    chiyo0.ePending = nil
    return

  elseif age < chiyo0.E_RETRY_TICKS then
    return
  end

  note("%s chiyo0 [%s] auto-E (%d) did not start after %d ticks (cur=%s next=%s)",
    stamp(tick, now, s), prof.name, ep.skill, age,
    tostring(s.cur), tostring(s.nextId))

  chiyo0.ePending = nil
end

-- Shared E/Z tail submission. Missing temporary prerequisites retain the
-- current opportunity. A player queue or combat exit consumes it.
function chiyo0.tryTail(handle, data, s, tick, now, prof, tail, label, info)
  if tail.done then return end

  if type(s.frame) ~= "number" or s.frame < 0 then return end
  if info == nil or type(info.window) ~= "number" then return end

  local minFrame = info.window
  local maxFrame = info.windowEnd

  if s.frame < minFrame then return end

  if maxFrame ~= nil and s.frame > maxFrame then
    tail.done = true

    note("%s chiyo0 [%s] %s tail window expired at frame %d",
      stamp(tick, now, s), prof.name, label, s.frame)

    return
  end

  if not chiyo0.queueEmpty(s) then
    tail.done = true

    note("%s chiyo0 [%s] %s tail skipped for queued skill %s",
      stamp(tick, now, s), prof.name, label, tostring(s.nextId))

    return
  end

  if cancel.dodge ~= nil or chiyo0.midDodge ~= nil
    or chiyo0.midA3 ~= nil or chiyo0.lastActionTick == tick then
    return
  end

  if tail.retryAfter ~= nil and tick < tail.retryAfter then return end
  if tail.attempts >= chiyo0.TAIL_MAX_ATTEMPTS then return end

  local battleOk, inBattle = pcall(scanNeeded, handle)

  if not battleOk or type(inBattle) ~= "boolean" then
    if not tail.battleWarned then
      tail.battleWarned = true

      warn("chiyoTailBattle", "%s chiyo0 [%s] %s tail combat state unavailable: %s",
        stamp(tick, now, s), prof.name, label, tostring(inBattle))
    end
    return
  end

  if not inBattle then
    tail.done = true

    note("%s chiyo0 [%s] %s tail skipped outside combat",
      stamp(tick, now, s), prof.name, label)

    return
  end

  local atkId = s.attackSkill

  if type(atkId) ~= "number" or atkId <= 0 then
    if not tail.attackWarned then
      tail.attackWarned = true

      warn("chiyoTailAttack", "%s chiyo0 [%s] %s tail Attack slot unavailable",
        stamp(tick, now, s), prof.name, label)
    end
    return
  end

  if not chiyo0.liveQueueAllowed(data, s, false) then return end

  tail.attempts = tail.attempts + 1

  local ok, err = chiyo0.castNext(handle, atkId, tick)
  local warningKey = "chiyo" .. label .. "Tail"

  if ok then
    tail.done = true
    recovered(warningKey)

    note("%s chiyo0 [%s] %s tail requested Attack (%d) at frame %d",
      stamp(tick, now, s), prof.name, label, atkId, s.frame)
  else
    tail.retryAfter = tick + chiyo0.TAIL_RETRY_TICKS

    warn(warningKey, "%s chiyo0 [%s] %s tail Attack (%d) failed, attempt %d/%d: %s",
      stamp(tick, now, s), prof.name, label, atkId,
      tail.attempts, chiyo0.TAIL_MAX_ATTEMPTS, tostring(err))

    if tail.attempts >= chiyo0.TAIL_MAX_ATTEMPTS then
      tail.done = true

      note("%s chiyo0 [%s] %s tail retry limit reached",
        stamp(tick, now, s), prof.name, label)
    end
  end
end

function chiyo0.updateETail(handle, data, s, tick, now, prof)
  local et = chiyo0.eTail
  if et == nil then return end

  if not prof.eTailChainAtk or tick < et.tick then
    chiyo0.eTail = nil
    return
  end

  if s.cur ~= chiyo0.E then
    if prof.axis443 and not et.gapSince then
      note("%s chiyo0 [S0] E tail interrupted lastFrame=%s cur=%s",
        stamp(tick, now, s), tostring(et.frame), tostring(s.cur))
    end
    if s.cur == 0 or (type(s.cur) == "number" and s.cur > 0) then
      chiyo0.eTail = nil
    elseif not chiyo0.queueEmpty(s) and s.nextId ~= chiyo0.E then
      chiyo0.eTail = nil
    else
      et.gapSince = et.gapSince or tick

      if tick - et.gapSince > chiyo0.TRANSITION_GRACE_TICKS then
        chiyo0.eTail = nil
      end
    end
    return
  end

  et.gapSince = nil

  if s.curSub ~= 0 or type(s.frame) ~= "number" then return end

  if et.frame ~= nil and s.frame < et.frame then
    chiyo0.eTail = nil
    return
  end

  et.frame = s.frame

  -- The tail window is E's own ContinuousAttack bridge.
  local info = chiyo0.stepTimeline(data, s, tick, now)
  if info == nil then return end  -- the timeline is not there yet: read again on the next update

  if type(info.window) == "number" and s.frame < info.window then return end

  if type(info.windowEnd) == "number" and s.frame > info.windowEnd then
    if prof.axis443 then
      note("%s chiyo0 [S0] E tail expired attempts=%d", stamp(tick, now, s), et.attempts)
    end
    chiyo0.eTail = nil
    return
  end

  if prof.axis443 and not et.waitLogged then
    local why
    if not info.window then why = "missing attack bridge"
    elseif cancel.dodge or chiyo0.midDodge or chiyo0.midA3 then why = "dodge busy"
    elseif chiyo0.lastActionTick == tick then why = "same tick" end
    if why then
      et.waitLogged = true
      note("%s chiyo0 [S0] E tail waiting: %s", stamp(tick, now, s), why)
    end
  end
  chiyo0.tryTail(handle, data, s, tick, now, prof, et, "E", info)

  if et.done then
    chiyo0.eTail = nil
  end
end

-- Track a requested mid-A3 back dodge until EvadeAttack starts or expires.
function chiyo0.updateMidDodge(handle, data, s, tick, now, prof)
  local md = chiyo0.midDodge
  if md == nil then return end

  -- Timeout applies even while the back dodge remains current.
  if tick < md.tick or tick - md.tick > PENDING_TICKS then
    warn("chiyoMidDodge", "%s chiyo0 [%s] mid-A3 dodge timed out after %d ticks (cur=%s, attempts=%d)",
      stamp(tick, now, s), prof.name, tick - md.tick,
      tostring(s.cur), md.attempts)

    chiyo0.midDodge = nil
    return
  end

  if cancel.dodge ~= nil then
    chiyo0.midDodge = nil
    return
  end

  if s.cur == md.skill then
    md.started = md.started or tick

    if md.asked then return end

    if not chiyo0.queueEmpty(s) then
      note("%s chiyo0 [%s] mid-A3 dodge yielded to queued skill %s",
        stamp(tick, now, s), prof.name, tostring(s.nextId))

      chiyo0.midDodge = nil
      return
    end

    if tick - md.started < CANCEL_ATTACK_TICKS then return end
    if md.retryAfter ~= nil and tick < md.retryAfter then return end
    if chiyo0.lastActionTick == tick then return end

    if md.attempts >= chiyo0.DODGE_MAX_ATTEMPTS then
      chiyo0.midDodge = nil
      return
    end

    if not chiyo0.liveQueueAllowed(data, s, false) then return end

    md.attempts = md.attempts + 1

    local ok, atk, err = pcall(cancelCast, handle, data, "EvadeAttack", s, tick)

    if ok and type(atk) == "number" and atk > 0 then
      md.asked = true
      md.attackSkill = atk

      recovered("chiyoMidDodge")

      note("%s chiyo0 [%s] mid-A3 EvadeAttack (%d) requested, attempt %d",
        stamp(tick, now, s), prof.name, atk, md.attempts)
    else
      md.retryAfter = tick + chiyo0.DODGE_RETRY_TICKS

      warn("chiyoMidDodge", "%s chiyo0 [%s] mid-A3 EvadeAttack failed, attempt %d/%d: %s",
        stamp(tick, now, s), prof.name, md.attempts,
        chiyo0.DODGE_MAX_ATTEMPTS, tostring(ok and err or atk))

      if md.attempts >= chiyo0.DODGE_MAX_ATTEMPTS then
        chiyo0.midDodge = nil
      end
    end

    return
  end

  if md.started ~= nil and type(s.cur) == "number" and s.cur > 0 then
    note("%s chiyo0 [%s] mid-A3 dodge transitioned to %d#%s after %d ticks",
      stamp(tick, now, s), prof.name, s.cur, tostring(s.curSub),
      tick - md.tick)

    chiyo0.midDodge = nil
    return
  end

  if md.started == nil and type(s.cur) == "number" and s.cur > 0
    and s.cur ~= md.source then
    chiyo0.midDodge = nil
    return
  end

  if md.started == nil and not chiyo0.queueEmpty(s)
    and s.nextId ~= md.skill then
    chiyo0.midDodge = nil
  end
end

-- Track only uninterrupted A3 -> SkillStart -> E/Z transitions.
-- A positive intervening skill immediately invalidates the A3 source.
function chiyo0.observeA3(data, s, before, tick, now, prof)
  if s.cur == chiyo0.A3 then
    chiyo0.lastA3Tick = tick
    return
  end

  local last = chiyo0.lastA3Tick
  if last == nil then return end

  if tick < last or tick - last > chiyo0.TRANSITION_GRACE_TICKS then
    chiyo0.lastA3Tick = nil
    return
  end

  if s.cur == -1 then
    if not chiyo0.queueEmpty(s)
      and s.nextId ~= chiyo0.E
      and s.nextId ~= chiyo0.Z
      and s.nextId ~= chiyo0.A3 then
      chiyo0.lastA3Tick = nil
    end
    return
  end

  if type(s.cur) ~= "number" or s.cur <= 0 then
    chiyo0.lastA3Tick = nil
    return
  end

  local allowed = (s.cur == chiyo0.E and prof.midA3CancelE)
    or (s.cur == chiyo0.Z and prof.midA3CancelZ)

  -- Consume the A3 source exactly once, including disallowed targets.
  chiyo0.lastA3Tick = nil

  if not allowed then return end
  if before ~= nil and before.cur == s.cur then return end

  if before ~= nil and before.cur == -1
    and not chiyo0.queueEmpty(before)
    and before.nextId ~= s.cur then
    return
  end

  if chiyo0.eTail ~= nil or chiyo0.ePending ~= nil
    or chiyo0.midDodge ~= nil or cancel.dodge ~= nil then
    return
  end

  local fireBefore = chiyo0.fireStacks(data)

  if fireBefore == nil then
    warn("chiyoMidFire", "%s chiyo0 [%s] mid-A3 skipped: fireBefore unreadable",
      stamp(tick, now, s), prof.name)
    return
  end

  if fireBefore > prof.midA3MaxFire then
    note("%s chiyo0 [%s] mid-A3 skipped on %d#%s: fireBefore=%d",
      stamp(tick, now, s), prof.name, s.cur,
      tostring(s.curSub), fireBefore)
    return
  end

  chiyo0.midA3 = {
    skill = s.cur,
    fireBefore = fireBefore,
    tick = tick,
    attempts = 0,
  }

  note("%s chiyo0 [%s] entered %d#%s from A3 (fireBefore=%d)",
    stamp(tick, now, s), prof.name, s.cur,
    tostring(s.curSub), fireBefore)
end

-- Wait for the actual fire increase and a validated release/hit frame.
function chiyo0.updateMidA3(handle, data, s, tick, now, prof)
  local mid = chiyo0.midA3
  if mid == nil then return end

  local allowed = (mid.skill == chiyo0.E and prof.midA3CancelE)
    or (mid.skill == chiyo0.Z and prof.midA3CancelZ)

  if not allowed or tick < mid.tick
    or tick - mid.tick > chiyo0.MID_TIMEOUT_TICKS then
    chiyo0.midA3 = nil
    return
  end

  if type(s.cur) == "number" and s.cur > 0 and s.cur ~= mid.skill then
    chiyo0.midA3 = nil
    return
  end

  if type(s.cur) ~= "number" or s.cur <= 0 then
    if not chiyo0.queueEmpty(s) and s.nextId ~= mid.skill then
      chiyo0.midA3 = nil
      return
    end

    mid.gapSince = mid.gapSince or tick

    if tick - mid.gapSince > chiyo0.TRANSITION_GRACE_TICKS then
      chiyo0.midA3 = nil
    end

    return
  end

  mid.gapSince = nil

  if not chiyo0.queueEmpty(s) then
    note("%s chiyo0 [%s] mid-A3 yielded to queued skill %s",
      stamp(tick, now, s), prof.name, tostring(s.nextId))

    chiyo0.midA3 = nil
    return
  end

  if chiyo0.midDodge ~= nil or cancel.dodge ~= nil
    or chiyo0.lastActionTick == tick then
    return
  end

  if mid.retryAfter ~= nil and tick < mid.retryAfter then return end
  if type(s.frame) ~= "number" or s.frame < 0 then return end

  local fireNow = chiyo0.fireStacks(data)
  if fireNow == nil or fireNow <= mid.fireBefore then return end

  local info = chiyo0.stepTimeline(data, s, tick, now)

  if info == nil or type(info.lastHit) ~= "number" then
    if not mid.timelineWarned then
      mid.timelineWarned = true

      warn("chiyoMidTimeline", "%s chiyo0 [%s] mid-A3 waiting for valid hit timeline on %d#%s",
        stamp(tick, now, s), prof.name, mid.skill, tostring(s.curSub))
    end
    return
  end

  local minFrame = math.max(info.lastHit + 1, info.open or 0)

  if mid.skill == chiyo0.E then
    if s.curSub ~= 0 then return end
  elseif mid.skill == chiyo0.Z and prof.axis443 then
    -- Only the full-charge openers (zStops) are known refills; other release variants remain player-controlled.
    if chiyo0.zStops[s.curSub] == nil then return end
    -- S0 full-charge refill must actually be observed.
    if fireNow - mid.fireBefore < 3 then return end
  end

  if s.frame < minFrame then return end

  local evId, _, evWhy, evChg = chiyo0.skillReady(data, "EvadeBack")

  if evId ~= chiyo0.EVADE_BACK then
    if not mid.evadeWarned then
      mid.evadeWarned = true

      note("%s chiyo0 [%s] mid-A3 EvadeBack unavailable: %s (id=%s, charges=%s)",
        stamp(tick, now, s), prof.name, tostring(evWhy),
        tostring(evId), tostring(evChg))
    end

    if evWhy == "no_charge" then
      chiyo0.midA3 = nil
    end

    return
  end

  if not chiyo0.liveQueueAllowed(data, s, false) then return end

  if mid.attempts >= chiyo0.DODGE_MAX_ATTEMPTS then
    chiyo0.midA3 = nil
    return
  end

  mid.attempts = mid.attempts + 1

  local ok, dskill, err = pcall(cancelCast, handle, data, "EvadeBack", s, tick)

  if ok and type(dskill) == "number" and dskill > 0 then
    chiyo0.midDodge = {
      skill = dskill,
      source = mid.skill,
      tick = tick,
      attempts = 0,
      asked = false,
    }

    chiyo0.midA3 = nil

    recovered("chiyoMidDodge")

    note("%s chiyo0 [%s] mid-A3 refill cancel on %d#%s at frame %d (min=%d, fire %d->%d, charges=%s), EvadeBack %d",
      stamp(tick, now, s), prof.name, mid.skill, tostring(s.curSub),
      s.frame, minFrame, mid.fireBefore, fireNow, tostring(evChg), dskill)
  else
    mid.retryAfter = tick + chiyo0.BACK_DODGE_RETRY_TICKS

    warn("chiyoMidDodge", "%s chiyo0 [%s] mid-A3 EvadeBack failed, attempt %d/%d: %s",
      stamp(tick, now, s), prof.name, mid.attempts,
      chiyo0.DODGE_MAX_ATTEMPTS, tostring(ok and err or dskill))

    if mid.attempts >= chiyo0.DODGE_MAX_ATTEMPTS then
      chiyo0.midA3 = nil
    end
  end
end

-- ---------------------------------------------------------------------------
-- S0 443 observation.
--
-- Expected fire checkpoints:
--   6 -> first A4:1 -> manual R:5
--     -> second A4:0 -> E:3 -> final A3:0
--
-- This observer never casts R, Z, E, Attack or Evade.
-- The established action functions remain responsible for execution.
-- ---------------------------------------------------------------------------

function chiyo0.axis443Normal(id)
  return id == chiyo0.A1
    or id == chiyo0.A2
    or id == chiyo0.A3
    or id == chiyo0.A4
    or id == chiyo0.A5
end

function chiyo0.axis443Dodge(id)
  return id == chiyo0.EVADE_BACK
    or id == chiyo0.EVADE_ATTACK
end

function chiyo0.axis443Set(a, phase, s, tick, now, fire)
  if a == nil or a.phase == phase then return end

  local old = a.phase
  a.phase = phase
  a.phaseTick = tick

  note("%s chiyo0 [S0/443] %s -> %s fire=%s cur=%s#%s",
    stamp(tick, now, s), tostring(old), tostring(phase),
    tostring(fire), tostring(s.cur), tostring(s.curSub))
end

function chiyo0.axis443Drop(s, tick, now, reason)
  local a = chiyo0.axis443
  if a ~= nil then
    note("%s chiyo0 [S0/443] stop phase=%s reason=%s",
      stamp(tick, now, s), tostring(a.phase), tostring(reason))
  end
  chiyo0.axis443 = nil
end

function chiyo0.axis443Observe(data, s, tick, now, prof)
  local acfg = chiyo0.AXIS_443
  if not acfg.enabled or not prof.axis443 then
    chiyo0.axis443 = nil
    return
  end

  local id = s.cur
  local a = chiyo0.axis443

  if a ~= nil then
    if a.entity ~= s.entity
      or tick < a.tick
      or tick < a.lastTick
      or tick - a.tick > acfg.maxTicks then
      chiyo0.axis443Drop(s, tick, now, "expired_or_entity")
      a = nil
    end
  end

  -- Arm from an observed full-fire normal opener.
  -- A3 is accepted for a naturally routed direct entry.
  if a == nil then
    if id ~= chiyo0.A1 and id ~= chiyo0.A2 and id ~= chiyo0.A3 then
      return
    end
    local fire = chiyo0.fireStacks(data)
    if fire ~= acfg.fullFire then return end

    a = {
      entity = s.entity,
      tick = tick,
      lastTick = tick,
      phaseTick = tick,
      phase = "FIRST",
      lastFire = fire,
      observedSpent = 0,
      seenA3 = id == chiyo0.A3,
      seenSecondA3 = false,
      seenFinalA3 = false,
    }
    chiyo0.axis443 = a
    note("%s chiyo0 [S0/443] armed fire=%d", stamp(tick, now, s), fire)
    return
  end

  a.lastTick = tick

  -- Permit short native skill transitions.
  if type(id) ~= "number" or id <= 0 then
    a.idleSince = a.idleSince or tick
    if tick - a.idleSince > acfg.maxIdleTicks then
      chiyo0.axis443Drop(s, tick, now, "idle")
    end
    return
  end

  a.idleSince = nil

  local fire = chiyo0.fireStacks(data)
  -- Unreadable fire cannot advance the resource state.
  if fire == nil then return end

  if a.lastFire ~= nil and fire < a.lastFire
    and (id == chiyo0.A3 or id == chiyo0.A4 or id == chiyo0.A5) then
    a.observedSpent = a.observedSpent + a.lastFire - fire
  end
  a.lastFire = fire

  local isNormal = chiyo0.axis443Normal(id)
  local isDodge = chiyo0.axis443Dodge(id)

  -- Manual Z or a counter changes the resource route.
  -- Keep the established mid-A3 observer independent.
  if id == chiyo0.Z or id == chiyo0.PERFECT_COUNTER then
    chiyo0.axis443Drop(s, tick, now, "manual_refill_or_counter")
    return
  end

  if a.phase == "FIRST" then
    if id == chiyo0.A3 then a.seenA3 = true end
    if id == chiyo0.A4 and s.curSub == 0
      and a.seenA3 and fire == acfg.firstA4Fire then
      chiyo0.axis443Set(a, "WAIT_R", s, tick, now, fire)
      return
    end
    if id == chiyo0.R and a.seenA3
      and (fire == acfg.firstA4Fire or fire == acfg.afterRFire) then
      chiyo0.axis443Set(a, "R_ACTIVE", s, tick, now, fire)
      if fire == acfg.afterRFire then
        chiyo0.axis443Set(a, "SECOND", s, tick, now, fire)
      end
      return
    end
    if id == chiyo0.A5 then
      if a.seenA3 and fire == acfg.firstA4Fire then
        chiyo0.axis443Set(a, "WAIT_R", s, tick, now, fire)
      else
        chiyo0.axis443Drop(s, tick, now, "first_A5_consumed")
      end
      return
    end
    if not isNormal and not isDodge then
      chiyo0.axis443Drop(s, tick, now, "unexpected_first_skill")
    end
    return
  end

  if a.phase == "WAIT_R" then
    if id == chiyo0.R then
      chiyo0.axis443Set(a, "R_ACTIVE", s, tick, now, fire)
      if fire == acfg.afterRFire then
        chiyo0.axis443Set(a, "SECOND", s, tick, now, fire)
      end
      return
    end
    if tick - a.phaseTick > acfg.maxWaitRTicks then
      chiyo0.axis443Drop(s, tick, now, "manual_R_timeout")
      return
    end
    if id == chiyo0.A4 or id == chiyo0.A5 or isDodge then
      return
    end
    chiyo0.axis443Drop(s, tick, now, "manual_R_skipped")
    return
  end

  if a.phase == "R_ACTIVE" then
    if fire == acfg.afterRFire then
      chiyo0.axis443Set(a, "SECOND", s, tick, now, fire)
      return
    end
    if id ~= chiyo0.R then
      chiyo0.axis443Drop(s, tick, now, "R_fire_unconfirmed")
    end
    return
  end

  if a.phase == "SECOND" then
    if id == chiyo0.R then return end
    if id == chiyo0.A3 then a.seenSecondA3 = true end
    if (id == chiyo0.A4 or id == chiyo0.A5) and s.curSub == 0
      and a.seenSecondA3 and fire == acfg.secondA4Fire then
      chiyo0.axis443Set(a, "WAIT_E", s, tick, now, fire)
      return
    end
    if id == chiyo0.E then
      if a.seenSecondA3 and (fire == acfg.secondA4Fire or fire == acfg.afterEFire) then
        chiyo0.axis443Set(a, "E_ACTIVE", s, tick, now, fire)
        if fire == acfg.afterEFire then
          chiyo0.axis443Set(a, "FINISH", s, tick, now, fire)
        end
      else
        chiyo0.axis443Drop(s, tick, now, "early_manual_E")
      end
      return
    end
    if not isNormal and not isDodge then
      chiyo0.axis443Drop(s, tick, now, "unexpected_second_skill")
    end
    return
  end

  if a.phase == "WAIT_E" then
    if id == chiyo0.E then
      chiyo0.axis443Set(a, "E_ACTIVE", s, tick, now, fire)
      if fire == acfg.afterEFire then
        chiyo0.axis443Set(a, "FINISH", s, tick, now, fire)
      end
      return
    end
    if tick - a.phaseTick > acfg.maxWaitETicks then
      chiyo0.axis443Drop(s, tick, now, "E_timeout")
      return
    end
    if id == chiyo0.A4 or id == chiyo0.A5 then return end
    chiyo0.axis443Drop(s, tick, now, "E_window_left")
    return
  end

  if a.phase == "E_ACTIVE" then
    if fire == acfg.afterEFire then
      chiyo0.axis443Set(a, "FINISH", s, tick, now, fire)
      return
    end
    if id ~= chiyo0.E then
      chiyo0.axis443Drop(s, tick, now, "E_fire_unconfirmed")
    end
    return
  end

  if a.phase == "FINISH" then
    if id == chiyo0.E then return end
    if id == chiyo0.A3 then a.seenFinalA3 = true end
    if a.seenFinalA3 and fire == 0 then
      chiyo0.axis443Set(a, "DONE", s, tick, now, fire)
      note("%s chiyo0 [S0/443] checkpoints complete; observed normal fire spent=%d/13",
        stamp(tick, now, s), a.observedSpent)
      return
    end
    if not isNormal and not isDodge then
      chiyo0.axis443Drop(s, tick, now, "finish_interrupted")
    end
    return
  end

  if a.phase == "DONE" then
    -- Do not start another automatic E from the exhausted final chain.
    if id ~= chiyo0.A3 and id ~= chiyo0.A4 and id ~= chiyo0.A5 then
      chiyo0.axis443Drop(s, tick, now, "completed")
    end
  end
end

-- Additional eligibility only.
-- The existing queue, cooldown, timeline and debounce checks still run.
function chiyo0.axis443AllowsE(prof, s, fire)
  if not prof.axis443 or not chiyo0.AXIS_443.enabled then
    return true
  end

  local a = chiyo0.axis443
  if a == nil then
    -- Preserve ordinary S0 when no full-fire opener was observed.
    return true
  end
  if a.entity ~= s.entity then return false end
  if a.phase ~= "WAIT_E" then return false end
  if s.cur ~= chiyo0.A4 and s.cur ~= chiyo0.A5 then return false end

  return fire == chiyo0.AXIS_443.secondA4Fire
end

-- Determine whether E may interrupt this normal attack.
-- A4's measured second damage frame is 25, so frame 26 is unconditional. A4 hits through IndependentSkill
-- sub-skills started at frames 5-7, whose damage frames are not in A4's own timeline (lastHit reads 7).
function chiyo0.autoEWindow(data, s, tick, now, prof)
  if type(s.frame) ~= "number" or s.frame < 0 or s.curSub ~= 0 then
    return false
  end

  if prof.autoEOnA4 and s.cur == chiyo0.A4 then
    if s.frame < chiyo0.A4_SAFE_CUT then return false end

    local info = chiyo0.stepTimeline(data, s, tick, now)
    local minFrame = chiyo0.A4_SAFE_CUT

    if info ~= nil then
      if type(info.open) == "number" then
        minFrame = math.max(minFrame, info.open)
      end

      if type(info.lastHit) == "number" then
        minFrame = math.max(minFrame, info.lastHit + 1)
      end
    end

    return s.frame >= minFrame
  end

  if prof.autoEOnA4 and s.cur == chiyo0.A5 then
    return s.frame >= 0 and s.frame <= chiyo0.A5_GRACE_FRAMES
  end

  return false
end

-- S0 only. A request is not proof of startup, charge or fire gain.
function chiyo0.zEnabled(prof)
  return prof == chiyo0.PROFILES.S0 and opt.chiyoSkill == true
    and opt.quickCharge == true and not opt.chargeOff[chiyo0.HERO]
    and charge.supported and charge.supported[chiyo0.HERO]
end

function chiyo0.zFallback(why)
  return why == "cooldown" or why == "skill_not_ready"
    or (type(why) == "string" and why:find("^cant_release") ~= nil)
end

function chiyo0.requestZ(handle, data, s, tick, now, prof, run, fire)
  if not chiyo0.zEnabled(prof) or run.zTried or chiyo0.autoZ
    or chiyo0.ePending or run.attempts > 0 or fire > 3
    or not chiyo0.canAutoE(s, tick) then return end
  if chiyo0.lastZTick and tick >= chiyo0.lastZTick
    and tick - chiyo0.lastZTick < PENDING_TICKS then return end

  -- Routing is native. Both potential openers must support non-loop quick charge.
  for sub, stop in pairs(chiyo0.zStops) do
    local stage = chargeStage(chiyo0.Z, sub)
    if not stage or stage.stop ~= stop or stage.to ~= stop then return end
  end
  if chiyo0.skillReady(data, "Skill1") ~= chiyo0.Z then return end
  local e, _, why = chiyo0.skillReady(data, "Skill2")
  if e or not chiyo0.zFallback(why) or chiyo0.fireStacks(data) ~= fire
    or not chiyo0.canAutoE(s, tick)
    or not chiyo0.liveQueueAllowed(data, s, true) then return end

  run.zTried, chiyo0.lastZTick = true, tick
  local ok, err = chiyo0.castNext(handle, chiyo0.Z, tick)
  note("%s chiyo0 [S0] auto-Z %s from %s#0 frame=%d fire=%d E=%s",
    stamp(tick, now, s), ok and "requested" or tostring(err), tostring(s.cur),
    s.frame, fire, why)
  if ok then
    chiyo0.autoZ = {tick=tick, fire=fire, entity=s.entity, attempts=0}
  end
end

function chiyo0.updateZ(handle, data, s, tick, now, prof)
  local z = chiyo0.autoZ
  if not z then return end
  local fire = chiyo0.fireStacks(data)
  local function finish(reason)
    chiyo0.autoZ = nil
    note("%s chiyo0 [S0] auto-Z %s opener=%s cur=%s#%s frame=%s fire=%d->%s delta=%s",
      stamp(tick, now, s), reason, tostring(z.sub), tostring(s.cur),
      tostring(s.curSub), tostring(s.frame), z.fire, tostring(fire),
      tostring(fire and fire - z.fire))
  end
  if not chiyo0.zEnabled(prof) or z.entity ~= s.entity or tick < z.tick then
    return finish("disabled/reset")
  end
  if tick - z.tick > (z.sub and chiyo0.MID_TIMEOUT_TICKS or PENDING_TICKS) then
    return finish(z.sub and "tail timeout" or "startup timeout")
  end
  if s.cur ~= chiyo0.Z then
    if z.sub and s.cur == -1 then
      if not z.gap then
        z.gap = tick
        note("%s chiyo0 [S0] auto-Z transition from #%d next=%s#%s",
          stamp(tick, now, s), z.sub, tostring(s.nextId), tostring(s.nextIndex))
      end
      if not chiyo0.queueEmpty(s) and s.nextId ~= chiyo0.Z then z.yielded = true end
      if tick - z.gap <= chiyo0.TRANSITION_GRACE_TICKS then return end
      return finish("transition timeout")
    end
    if z.sub and s.cur == chiyo0.R then return finish("interrupted by manual R") end
    if z.sub and s.cur == chiyo0.A1 and fire and fire - z.fire == 3 then
      return finish("refill success, native Attack resumed")
    end
    if z.sub then return finish("left Z before tail") end
    if not chiyo0.queueEmpty(s) and s.nextId ~= chiyo0.Z and s.nextId ~= chiyo0.A5 then
      return finish("yield queued skill")
    end
    if type(s.cur) == "number" and s.cur > 0 and s.cur ~= chiyo0.A4 and s.cur ~= chiyo0.A5 then
      return finish("superseded")
    end
    return
  end

  z.gap = nil
  if chiyo0.zStops[s.curSub] == nil or (z.sub and z.sub ~= s.curSub) then
    return finish(fire and fire - z.fire < 3 and "early release, refill <3" or "unexpected substep")
  end
  if not z.sub then
    chiyo0.eRun = nil
    z.sub = s.curSub
    note("%s chiyo0 [S0] auto-Z started 10400110#%d after %d ticks",
      stamp(tick, now, s), z.sub, tick - z.tick)
  end
  -- Keep observing early release after yielding, never reclaim the tail.
  if not chiyo0.queueEmpty(s) then z.yielded = true end
  if z.yielded then
    -- Keep observing the destination without submitting another input.
    return
  end
  if type(s.frame) ~= "number" then return end
  if z.frame and s.frame < z.frame then return finish("restarted") end
  z.frame = s.frame
  if not fire or fire - z.fire ~= 3 then return end
  local info = chiyo0.stepTimeline(data, s, tick, now)
  if not info or type(info.lastHit) ~= "number" then return end
  local cut = math.max(info.lastHit + 1, info.open or 0, info.window or 0)
  if s.frame < cut then return end
  chiyo0.tryTail(handle, data, s, tick, now, prof, z, "Z",
    {window=cut, windowEnd=info.windowEnd})
  if z.done then finish("tail closed") end
end

function chiyo0.updateAutoE(handle, data, s, tick, now, prof)
  local inA4 = prof.autoEOnA4
    and s.cur == chiyo0.A4 and s.curSub == 0

  local inEarlyA5 = prof.autoEOnA4
    and s.cur == chiyo0.A5 and s.curSub == 0
    and type(s.frame) == "number"
    and s.frame >= 0 and s.frame <= chiyo0.A5_GRACE_FRAMES

  if not inA4 and not inEarlyA5 then
    if s.cur == 0 or (type(s.cur) == "number" and s.cur > 0) then
      chiyo0.eRun = nil
    end
    return
  end

  local run = chiyo0.eRun

  local restart = run == nil

  if run ~= nil then
    if run.skill == s.cur then
      if type(s.frame) == "number" and run.frame ~= nil
        and s.frame < run.frame then
        restart = true
      end
    elseif not (run.skill == chiyo0.A4 and inEarlyA5) then
      restart = true
    end
  end

  if restart then
    run = {
      skill = s.cur,
      attempts = 0,
      frame = s.frame,
    }

    chiyo0.eRun = run
  else
    -- Preserve the same attempt budget across A4 -> early A5.
    run.skill = s.cur
    run.frame = type(s.frame) == "number" and s.frame or run.frame
  end

  if chiyo0.ePending ~= nil
    or run.attempts >= chiyo0.E_MAX_ATTEMPTS then
    return
  end

  if run.lastTryTick ~= nil then
    if tick < run.lastTryTick then
      chiyo0.eRun = nil
      return
    end

    if tick - run.lastTryTick < chiyo0.E_RETRY_TICKS then return end
  end

  if chiyo0.lastECastTick ~= nil then
    if tick < chiyo0.lastECastTick then
      chiyo0.lastECastTick = nil
    elseif tick - chiyo0.lastECastTick < chiyo0.E_DEBOUNCE_TICKS then
      return
    end
  end

  if not chiyo0.canAutoE(s, tick) then return end
  if not chiyo0.autoEWindow(data, s, tick, now, prof) then return end

  local fire = chiyo0.fireStacks(data)

  if fire == nil then
    if run.skippedReason ~= "fire_unreadable" then
      run.skippedReason = "fire_unreadable"

      warn("chiyoAutoE", "%s chiyo0 [%s] skip auto-E on %s#%s: fire stacks unreadable",
        stamp(tick, now, s), prof.name, tostring(s.cur), tostring(s.curSub))
    end
    return
  end

  -- Probe only at the safe cut after player queue arbitration.
  if prof.axis443 and chiyo0.axis443 then
    local phase = chiyo0.axis443.phase
    if phase == "WAIT_R" or phase == "FIRST" then
      if fire == chiyo0.AXIS_443.firstA4Fire
        and chiyo0.skillReady(data, "UltraSkill") == chiyo0.R then
        return
      end
      chiyo0.axis443Drop(s, tick, now, "daily_no_R_or_route_changed")
    elseif phase ~= "WAIT_E" or fire ~= 0 then
      chiyo0.axis443Drop(s, tick, now, "daily_A4")
    end
  end
  if not chiyo0.axis443AllowsE(prof, s, fire) then
    if run.skippedReason ~= "axis443_reserved" then
      run.skippedReason = "axis443_reserved"

      note("%s chiyo0 [%s/443] auto-E reserved phase=%s fire=%s",
        stamp(tick, now, s), prof.name,
        tostring(chiyo0.axis443 and chiyo0.axis443.phase),
        tostring(fire))
    end
    return
  end

  if fire > prof.autoEMaxFire then
    if run.skippedReason ~= "fire_high" then
      run.skippedReason = "fire_high"

      note("%s chiyo0 [%s] skip auto-E on %s#%s frame=%s: fire=%d (>%d)",
        stamp(tick, now, s), prof.name, tostring(s.cur),
        tostring(s.curSub), tostring(s.frame), fire, prof.autoEMaxFire)
    end
    return
  end

  local eSkill, eCool, eWhy = chiyo0.skillReady(data, "Skill2")

  if eSkill ~= chiyo0.E then
    if not eSkill and chiyo0.zFallback(eWhy) then
      chiyo0.requestZ(handle, data, s, tick, now, prof, run, fire)
    end
    local reason = eSkill == nil and tostring(eWhy) or "unexpected_skill"

    if run.skippedReason ~= reason then
      run.skippedReason = reason

      note("%s chiyo0 [%s] skip auto-E on %s#%s frame=%s: Skill2 %s (id=%s, coolTime=%s, fire=%d)",
        stamp(tick, now, s), prof.name, tostring(s.cur),
        tostring(s.curSub), tostring(s.frame), reason,
        tostring(eSkill), tostring(eCool), fire)
    end
    return
  end

  -- Final arbitration against both automatic dodge paths and player input.
  if not chiyo0.canAutoE(s, tick) then return end

  if prof.axis443 and chiyo0.axis443 ~= nil then
    local liveFire = chiyo0.fireStacks(data)
    if liveFire == nil or not chiyo0.axis443AllowsE(prof, s, liveFire) then
      return
    end
  end

  if not chiyo0.liveQueueAllowed(data, s, true) then return end

  run.attempts = run.attempts + 1
  run.lastTryTick = tick
  run.skippedReason = nil

  local ok, err = chiyo0.castNext(handle, eSkill, tick)

  if ok then
    chiyo0.ePending = {
      skill = eSkill,
      tick = tick,
      queuedTick = nil,
    }

    note("%s chiyo0 [%s] auto-E (%d) requested from %s#%s frame=%s fire=%d cd=%s (try %d/%d)",
      stamp(tick, now, s), prof.name, eSkill, tostring(s.cur),
      tostring(s.curSub), tostring(s.frame), fire, tostring(eCool),
      run.attempts, chiyo0.E_MAX_ATTEMPTS)
  else
    warn("chiyoAutoE", "%s chiyo0 [%s] auto-E (%d) failed from %s#%s (try %d/%d): %s",
      stamp(tick, now, s), prof.name, eSkill, tostring(s.cur),
      tostring(s.curSub), run.attempts, chiyo0.E_MAX_ATTEMPTS,
      tostring(err))
  end
end

function chiyo0.tick(handle, data, s, before, tick, now, inKibo, chiyoProfile)
  if not opt.chiyoSkill or s.hero ~= chiyo0.HERO
    or type(tick) ~= "number" or inKibo then
    chiyo0.reset(false)
    return
  end

  local prof = chiyoProfile

  if prof == nil then
    chiyo0.reset(false)
    return
  end

  -- Confirm an actual E startup before applying its debounce or tail.
  chiyo0.confirmAutoE(s, tick, now, prof)

  -- Observe real S0 fire and manual R transitions.
  -- No skill is submitted by this observer.
  chiyo0.axis443Observe(data, s, tick, now, prof)

  -- Observe every current skill so intervening skills invalidate A3.
  chiyo0.observeA3(data, s, before, tick, now, prof)

  -- Manual standalone E shares the Attack window with auto-E.
  if prof.axis443 and s.cur == chiyo0.E and s.curSub == 0
    and before and before.cur ~= chiyo0.E
    and chiyo0.midA3 == nil and chiyo0.midDodge == nil
    and chiyo0.eTail == nil and chiyo0.queueEmpty(s) then
    chiyo0.eTail = {tick = tick, attempts = 0, done = false}
  end
  if prof.axis443 and not chiyo0.queueEmpty(s) then
    if chiyo0.eTail or (s.cur == chiyo0.E and before and before.cur ~= s.cur) then
      note("%s chiyo0 [S0] E tail yielded frame=%s queued=%s#%s",
        stamp(tick, now, s), tostring(s.frame), tostring(s.nextId), tostring(s.nextIndex))
    end
    chiyo0.eTail = nil
  end

  -- Resolve outstanding dodge work before issuing new rotation requests.
  chiyo0.updateMidDodge(handle, data, s, tick, now, prof)
  chiyo0.updateMidA3(handle, data, s, tick, now, prof)

  -- Tail requests use the game's Attack slot and native combo routing.
  chiyo0.updateETail(handle, data, s, tick, now, prof)

  -- Auto-E is evaluated last and cannot displace another rotation action.
  chiyo0.updateZ(handle, data, s, tick, now, prof)
  if not chiyo0.autoZ then
    chiyo0.updateAutoE(handle, data, s, tick, now, prof)
  end
end

-- fresh: the module was not ticked on the last update, so the remembered state is stale.
-- Returns status and newline-separated log lines.
function M.tick(fresh)
  local enabled, verbose, targets, autoOn, lead = cfg.enabled, cfg.verbose, cfg.targets, cfg.autoOn, cfg.lead
  lines = {}
  trace = verbose
  leadNow = type(lead) == "number" and lead or 0
  if fresh then
    previous, pending = nil, nil
    cancel.run, cancel.dodge = nil, nil
    charge.run = nil
    chiyo0.reset(true)
    uiEvents = {}  -- the hook kept queueing alerts while the module was not ticked
    lastTick = nil
    resetTracking()
  end
  local now = gameTime()
  local tick = type(now) == "number" and math.floor(now * TICK_RATE) or nil
  late = tick ~= nil and lastTick ~= nil and math.min(math.max(tick - lastTick - 1, 0), LATE_CAP) or 0
  lastTick = tick
  local handle, data = controlledHero()
  if data == nil then
    if previous ~= nil then note("controlled hero lost") end
    unhookUI()
    previous, pending = nil, nil
    cancel.run, cancel.dodge = nil, nil
    charge.run = nil
    chiyo0.reset(true)
    resetTracking()
    return "nohero", table.concat(lines, "\n")
  end
  resolveAttackSlot()
  local s = snapshot(data)
  local before = previous

  if before ~= nil and before.entity ~= s.entity then
    before, pending = nil, nil
    cancel.run, cancel.dodge = nil, nil
    charge.run = nil
    chiyo0.reset(true)
    resetTracking()
  end

  local chiyoProfile
  -- Gate before any dispatch, including dodge cancel and quick charge.
  if opt.chiyoSkill and s.hero == chiyo0.HERO then
    chiyoProfile = chiyo0.resolveProfile(data)
    if not chiyoProfile then
      cancel.run, cancel.dodge, charge.run, pending = nil, nil, nil, nil
      chiyo0.reset(false)
      unhookUI()
      resetTracking()
      previous = s
      return "ok", table.concat(lines, "\n")
    end
  else
    chiyo0.profileWarned = false
  end

  if blockSlot ~= nil and s.curSlot == blockSlot
    and s.hero ~= nil and s.cur ~= nil and s.cur > 0 then
    blockOf[s.hero] = s.cur
  end

  learnWindow(s)

  local warnings = nil
  local inKibo = (verbose or autoOn or opt.chiyoSkill) and inKiboBattle(s, tick, now) or false
  local follow = (verbose or autoOn) and not inKibo

  if follow then
    hookUI(s, tick, now)
    warnings = drainUI(s, tick, now)
  else
    unhookUI()
  end

  if verbose then logChanges(before, s, tick, now) end

  -- A click queues the next skill (nextSkillId/Index) and the game starts it on the next frame,
  -- or starts a fresh normal attack directly. Inside the short ContinuousAttack window a click
  -- queues the next normal attack; a later click queues the follow-up instead.
  local queued = before ~= nil and s.nextId ~= nil and s.nextId > 0 and
    (s.nextId ~= before.nextId or s.nextIndex ~= before.nextIndex)
  local known = normal[s.hero]
  if known == nil then
    known = {}
    -- An unreadable hero ID is nil, and a nil table key raises an error.
    if s.hero ~= nil then normal[s.hero] = known end
  end
  if s.attackSkill ~= nil and s.attackSkill > 0 then known[s.attackSkill] = true end
  -- A buffered click can consume the window in the frame it opens, so cont=true is not always seen.
  if s.contGroup ~= nil and s.contGroup > 0 then known[s.contGroup] = true end

  if pending ~= nil then
    if s.cur == pending.id and s.curSub == pending.index then
      detail("%s follow-up started: skill %s index %s after %s ticks", stamp(tick, now, s),
        tostring(s.cur), tostring(s.curSub), tostring(tick - pending.tick))
      recovered("followUp")
      pending = nil
    elseif type(tick) ~= "number" or tick - pending.tick > PENDING_TICKS then
      warn("followUp", "%s follow-up did not start within %d ticks: skill %s index %s state %s", stamp(tick, now, s),
        PENDING_TICKS, tostring(s.cur), tostring(s.curSub), tostring(s.state))
      pending = nil
    end
  end

  -- chosen = { entry = { id, index }, ["id#index"] = true, ... } for the current hero.
  local chosen = targets and s.hero ~= nil and targets[s.hero] or nil
  local into = nil  -- the normal attack the click asked for: queued, or started directly
  if before ~= nil then
    if queued and known[s.nextId] then
      into = { s.nextId, s.nextIndex, "queued" }
    elseif s.cur ~= nil and s.cur ~= before.cur and known[s.cur] then
      into = { s.cur, s.curSub, "started" }
    end
  end
  local replacement = nil
  -- A click that already leads into the follow-up skill is the game's own follow-up, e.g. the
  -- hits it grants after the hero's skill; those are never replaced.
  if enabled and chosen ~= nil and chosen.entry ~= nil and into ~= nil and into[1] ~= chosen.entry[1] and
     pending == nil and before.cur ~= nil and before.cur > 0 then
    local nextHit = before.curSub ~= nil and (tostring(before.cur) .. "#" .. tostring(before.curSub + 1)) or nil
    if before.cur == before.attackSkill and into[3] == "queued" then
      replacement = chosen.entry
    elseif chosen[tostring(before.cur) .. "#" .. tostring(before.curSub)] and nextHit ~= nil and chosen[nextHit] then
      replacement = { before.cur, before.curSub + 1 }
    end
  end
  if replacement ~= nil and not (into[1] == replacement[1] and into[2] == replacement[2]) then
    local ok, err = pcall(function() BigWorld.SkillUtility.CastNextSkill(handle, replacement[1], replacement[2]) end)
    if not ok then report("CastNextSkill", err) end
    detail("%s replace %s normal attack %s index %s after skill %s index %s -> follow-up %s index %s: %s",
      stamp(tick, now, s), into[3], tostring(into[1]), tostring(into[2]), tostring(before.cur),
      tostring(before.curSub), tostring(replacement[1]), tostring(replacement[2]),
      ok and "requested" or ("failed " .. tostring(err)))
    if ok and type(tick) == "number" then pending = { id = replacement[1], index = replacement[2], tick = tick } end
  end

  if chiyoProfile then
    -- A3 or a manual skill supersedes a pending opener dodge.
    if cancel.dodge and type(s.cur) == "number" and s.cur > 0
      and s.cur ~= chiyo0.A1 and s.cur ~= chiyo0.A2
      and not chiyo0.axis443Dodge(s.cur) then
      cancel.dodge = nil
    end
    if s.cur == chiyo0.A1 or s.cur == chiyo0.A2 then
      chiyo0.midDodge, chiyo0.midA3 = nil, nil
    end
    if chiyo0.midDodge or chiyo0.midA3 or inKibo then
      cancel.run, cancel.dodge = nil, nil
    else
      cancelAttack(handle, data, s, tick, now)
    end
  else
    cancelAttack(handle, data, s, tick, now)
  end
  chiyo0.tick(handle, data, s, before, tick, now, inKibo, chiyoProfile)
  chargeAttack(handle, data, s, tick, now)

  evade.wanted, evade.witch = nil, nil
  if follow and type(tick) == "number" then
    tracked = true
    -- A block or dodge would cut the hero's own skill short: during one the hero takes the hit, unless
    -- opt.interrupt allows it.
    local busy = not opt.interrupt and s.cur ~= nil and s.cur > 0 and s.curSlot ~= nil and skillSlots[s.curSlot] ~= nil
    if busy and before ~= nil and before.curSlot ~= s.curSlot then
      note("%s hero skill %s (%s): auto parry paused", stamp(tick, now, s), tostring(s.cur), skillSlots[s.curSlot])
    end
    local acting = autoOn and not busy
    blocking = acting and (s.blockSkill or blockOf[s.hero] or 0) > 0
    autoBlock(handle, s, before, tick, now, warnings or {}, type(lead) == "number" and lead or 4, acting)
    if not autoOn then autoTry = nil end
    if peek(data, "InWitchTime") == true then
      local left = peek(data, "witchTimeLeftTime")
      if type(left) == "number" and left > 0 then
        if witchUntil == nil then
          note("%s perfect evade: dodge requests held for %d ticks of witch time", stamp(tick, now, s), math.ceil(left * TICK_RATE))
        end
        witchUntil = tick + left * TICK_RATE
      end
    elseif witchUntil ~= nil and tick >= witchUntil then
      detail("%s witch time over, witchTimeLeftTime %s", stamp(tick, now, s), tostring(peek(data, "witchTimeLeftTime")))
      witchUntil, holdNoted = nil, false
    end
    if get(data, "IsInWitchTimeArea") == true then
      if witch == nil then
        local from = get(get(get(invoke(data, "GetWitchTimeAreaFrom"), "entity"), "data"), "entityId")
        witch = { tick = tick, from = from }
        detail("%s in the witch time area of %s", stamp(tick, now, s), tostring(from))
      end
      -- The game's own warning outranks every estimate: it takes the dodge request. A dodge whose
      -- perfect-evade window still covers the area's start gets the witch time itself.
      if evade.tick == nil or witch.tick - evade.tick > perfectWindow() then
        if not opt.area then
          -- switched off
        elseif witch.from == nil and bulletWarnings > 0 then
          -- A followed projectile's own warning area: it can hold the hero long before the hit (live log: 105
          -- ticks), so the projectile's collider decides in trackBullets.
          if not witch.left then
            witch.left = true
            detail("%s witch time area of a followed projectile (%s): left to its collider", stamp(tick, now, s), tostring(bulletWarningIds))
          end
        elseif blockAnswers(witch.from) then
          if not witch.blocked then
            witch.blocked = true
            detail("%s witch time area of %s: its hit is left to the block", stamp(tick, now, s), tostring(witch.from))
          end
        else
          evade.wanted = string.format("witch time area of %s for %d ticks", tostring(witch.from), tick - witch.tick)
          evade.witch = true
        end
      elseif not witch.dodged then
        witch.dodged = true
      end
    elseif witch ~= nil then
      detail("%s out of the witch time area of %s after %d ticks%s", stamp(tick, now, s), tostring(witch.from), tick - witch.tick,
        witch.dodged and ", dodged inside it" or "")
      if witch.held and not witch.dodged then heldArea = { from = witch.tick, out = tick, who = witch.from } end
      witch = nil
    end
    if heldArea ~= nil then
      if tick - heldArea.out > AREA_HIT_TICKS or (evade.tick ~= nil and evade.tick >= heldArea.from) then
        heldArea = nil
      elseif witchUntil == nil then
        wantEvade(string.format("hit due after the witch time area of %s, whose dodge a witch time held", tostring(heldArea.who)), "area")
      end
    end
    if evade.tick ~= nil and evade.began == nil and evadeSlot ~= nil and s.curSlot == evadeSlot then evade.began = tick end
    if acting then castEvade(handle, s, tick, now) else evade.wanted, evade.witch = nil, nil end
    -- Every hit, alerted or not, so hits from enemies without an alert show up too.
    local hurt = before ~= nil and type(s.hp) == "number" and type(before.hp) == "number" and s.hp < before.hp
    if hurt then note("%s hit taken: hp %s->%s", stamp(tick, now, s), tostring(before.hp), tostring(s.hp)) end
    if verbose then reportDodge(data, s, before, tick, now, hurt) end
  elseif tracked then
    tracked = false
    dropHeld(handle, s, tick, now)
    resetTracking()
  end

  previous = s
  return "ok", table.concat(lines, "\n")
end

-- Called before the plugin stops or reloads, and before a reinstall replaces this module: undoes
-- what the module left in the game.
function M.release()
  lines = {}
  if held ~= nil then
    local handle, data = controlledHero()
    if data ~= nil then
      local now = gameTime()
      dropHeld(handle, snapshot(data), type(now) == "number" and math.floor(now * TICK_RATE) or nil, now)
    end
    held = nil
  end
  unhookUI()
  -- Nothing ticks this module again: drop the game objects it follows and its global, so the VM can collect them.
  chiyo0.reset(true)
  resetTracking()
  hostile, previous, pending = {}, nil, nil
  if rawget(_G, "CabbirdEasyRotation") == M then rawset(_G, "CabbirdEasyRotation", nil) end
  return "released", table.concat(lines, "\n")
end

local old = rawget(_G, "CabbirdEasyRotation")
if old ~= nil and old ~= M and type(old.release) == "function" then pcall(old.release) end
rawset(_G, "CabbirdEasyRotation", M)
return "installed"
