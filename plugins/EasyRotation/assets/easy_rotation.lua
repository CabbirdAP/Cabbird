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
-- A hit the block does not parry (red ring, unparryable projectile, ground marker about to land) asks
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
-- The user's options, set by the host through M.configure.
local opt = {
  dodgeLead = 2,     -- ticks before the expected damage a dodge is cast, once per threat
  bulletReach = 1.0, -- metres from the hero within which a projectile's course counts as a hit, and to which its arrival is timed
  markerFill = 0.95, -- a marker's fill (scanPercent) from which its hit is taken as imminent
  area = true, bullets = true, rings = true, markers = true, -- which threats ask for a dodge
  interrupt = false, -- a block or dodge may cut the hero's Skill1, Skill2 or UltraSkill short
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
-- A bullet's block or dodge is retried this long after it became due, while a parry window still
-- open from an earlier attack or the gap between dodges holds it back.
local THREAT_RETRY_TICKS = 30
local BULLET_PAST_TICKS = 3  -- a dodge for a bullet on a measured course is dropped this long after it was due to arrive
local STUCK_TICKS = 90     -- an auto cast whose block step is still running this long after it is reported
local ALERT_GRACE = 10      -- ticks an alert is kept after its End
local PARRY_WINDOW_TICKS = 30 -- the block skill's parry window, from the live log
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

-- Actions: info, verbose mode only.
local function note(format, ...)
  if trace then emit("I", format, ...) end
end

-- Actions repeated every block step or attack: trace, verbose mode only.
local function detail(format, ...)
  if trace then emit("T", format, ...) end
end

-- Failures: always a warning the first time per kind; repeats are info in verbose mode.
local function warn(kind, format, ...)
  if reported[kind] then
    note(format, ...)
    return
  end
  reported[kind] = true
  emit("W", format, ...)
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
    if trace then log("%s ui event %s args=%s source=%s at f=%s", stamp(tick, now, s), e.kind, tostring(e.args),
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

-- An attack alert (AttackAlertNotice Start/End) marks the start and end of an enemy skill. The skill's
-- timeline (SkillPlayer.GetSkillPlayer) holds its steps with their start frames on the skill's own
-- clock; an InjectToTarget step is where a hit lands. On the skills seen, the parry ring
-- (SkillEarlyWaringBehavior) starts 42 frames and a PreCheckBehavior about 20 frames before it.
-- Returns the skill's hits { from, to, ring } sorted by start, read once per skill; nil while the
-- timeline is not built yet.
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
  for _, name in ipairs({ "BulletEntity", "BulletLogicSystem", "BulletLogic", "BulletTriggerEarlyWarning", "SkillEarlyWaringBehavior" }) do
    local kind = get(BigWorld, name)
    local ok, err = pcall(function() xlua.private_accessible(kind) end)
    if not ok then report("xlua.private_accessible " .. name, err) end
  end
end

local function hitFrames(enemy, cur, s, tick, now)
  if hitsOf[cur] ~= nil then return hitsOf[cur] end
  local steps = peek(get(invoke(get(enemy, "skillProperty"), "GetSkill", cur, false), "skillPlayer"), "GetSkillPlayer", true)
  if steps == nil then return nil end
  openPrivate()
  local hits, byStart, count, listed, rings = {}, {}, 0, {}, {}
  each(steps, function(_, pair)
    count = count + 1
    local b = peek(pair, "Value")
    local kind = stepKind(b)
    if kind == "SkillEarlyWaringBehavior" or kind == "PreCheckBehavior" or (type(kind) == "string" and kind:find("^InjectToTarget")) then
      listed[#listed + 1] = describeStep(b)
    end
    local from, to = peek(b, "startFrame"), peek(b, "endFrame")
    if kind == "SkillEarlyWaringBehavior" and type(from) == "number" and type(to) == "number" then
      local color = ringColor(b)
      if color ~= nil then rings[#rings + 1] = { from = from, to = to, color = color } end
    end
    if type(kind) == "string" and kind:find("^InjectToTarget") and type(from) == "number" then
      to = type(to) == "number" and to > from and to or from
      local hit = byStart[from]
      if hit == nil then
        hit = { from = from, to = to }
        byStart[from] = hit
        hits[#hits + 1] = hit
      elseif to > hit.to then
        hit.to = to
      end
    end
  end)
  if count == 0 then return nil end
  table.sort(hits, function(x, y) return x.from < y.from end)
  -- A hit takes the colour of the latest ring running when it starts (rings end at or just after the hit).
  for _, h in ipairs(hits) do
    local best = nil
    for _, r in ipairs(rings) do
      if h.from >= r.from and h.from <= r.to + RING_HIT_SLACK and (best == nil or r.from > best.from) then best = r end
    end
    h.ring = best and best.color or nil
  end
  hitsOf[cur] = hits
  local shown = {}
  for i, h in ipairs(hits) do
    shown[i] = h.from .. "-" .. h.to .. (h.ring and (" " .. h.ring) or "")
  end
  detail("%s enemy skill %s: hits at its frames {%s}; %s", stamp(tick, now, s), tostring(cur), table.concat(shown, ","),
    table.concat(listed, ", "))
  return hits
end

-- what: describes the attack for the log; enemy, skill: what the outcome is matched against.
-- source: the opt switch of the threat that asks (area, bullets, rings, markers).
local function wantEvade(what, source)
  if opt[source] and evade.wanted == nil then evade.wanted = what end
end

-- The enemy's next hit that is not over yet is the block's: not a red ring, and either still to come or
-- inside the parry window of the block already cast for it. Such a hit is not dodged as well.
local function blockAnswers(id)
  local a = alerts[id]
  if not blocking or a == nil or a.hits == nil or type(a.at) ~= "number" then return false end
  for _, hit in ipairs(a.hits) do
    if a.at <= math.max(hit.to, hit.from) then
      if hit.ring == "red" then return false end
      return a.at < hit.from or (a.cast ~= nil and hit.from <= a.cast + PARRY_WINDOW_TICKS)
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

-- Frames after a dodge during which the game still turns an entered witch-time area into a perfect evade.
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
  local gap = witchArea and perfectWindow() + 1 or EVADE_GAP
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
  evade.tick = tick
  note("%s auto dodge: %s, dodge %s cast", stamp(tick, now, s), what, tostring(skill))
end

local function castBlock(handle, s, tick, now, what, enemy, skill)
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
  note("%s auto parry: %s, block %s index %s cast", stamp(tick, now, s), what, tostring(block), tostring(sub))
  autoTry = { tick = tick, hp = s.hp, opened = false, enemy = enemy, skill = skill, block = block, sub = sub }
  protectUntil = tick + leadNow + PROTECT_SLACK
  held = { block = block, sub = sub, tick = tick }
end

local function castRelease(handle, s, tick, now, why)
  local release = held.sub + 1
  local ok, err = pcall(function() BigWorld.SkillUtility.CastNextSkill(handle, held.block, release) end)
  if not ok then warn("release", "%s auto parry release failed: %s", stamp(tick, now, s), tostring(err)) end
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

-- Follows every alerted enemy skill on its own clock. cast: the block skill is cast `lead` ticks before
-- each yellow or unmarked hit and a dodge opt.dodgeLead ticks before each red one; otherwise alerts, hits and
-- outcomes are only logged.
local function trackAlerts(handle, s, tick, now, lead, cast, hurt)
  for id, a in pairs(alerts) do
    local enemy = entityData(a.handle)
    local sync = get(enemy, "skillSyncInfo")
    local cur, at = get(sync, "curSkillId"), get(sync, "curFrame")
    local over = enemy == nil or (a.ended ~= nil and tick - a.ended > ALERT_GRACE)
    if cur ~= a.skill or over then
      -- A skill that stops within PARRY_STOP_TICKS of a hit was cut short there: parried (or interrupted).
      for _, h in ipairs(a.hits or {}) do
        if type(a.at) == "number" and a.at >= h.from - 2 and a.at <= h.to + PARRY_STOP_TICKS then
          note("%s enemy %s skill %s stopped at its frame %d, hit at %d-%d: parried", stamp(tick, now, s), tostring(id),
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
        a.skill, a.hits, a.next, a.cast, a.at, a.asked = cur, nil, 1, nil, nil, nil
      end
    end
    if alerts[id] == a and cur == a.skill then
      a.at = at
      if a.hits == nil and type(cur) == "number" and cur > 0 then a.hits, a.next = hitFrames(enemy, cur, s, tick, now), 1 end
      if hurt then
        note("%s hit taken during enemy %s skill %s at its frame %s", stamp(tick, now, s), tostring(id), tostring(cur), tostring(at))
      end
      if cast and a.hits ~= nil and type(at) == "number" then
        while a.hits[a.next] ~= nil do
          local hit = a.hits[a.next]
          local hitAt = hit.from
          -- A red hit is due opt.dodgeLead ticks before its damage, whatever the block lead is.
          if at < hitAt - (hit.ring == "red" and opt.dodgeLead or lead) - late then break end
          if hit.ring == "red" then
            -- A hit the game does not parry is dodged; the request stands until a dodge is cast or the hit is over.
            if at <= math.max(hit.to, hitAt) then
              a.asked = a.asked or tick
              if evade.tick == nil or evade.tick < a.asked then
                wantEvade(string.format("enemy %s skill %s hits at its frames %d-%d (red ring), now %s", tostring(id),
                  tostring(a.skill), hit.from, hit.to, tostring(at)), "rings")
                break
              end
            end
            a.asked = nil
          -- A hit inside the window of the last cast is already covered; one already past is not blocked.
          elseif at < hitAt and (a.cast == nil or hit.to > a.cast + PARRY_WINDOW_TICKS - 2) then
            -- A window still open from another attack holds the cast back; it is retried on the next update.
            if castBlock(handle, s, tick, now, string.format("enemy %s skill %s hits at its frames %d-%d, now %s (lead %d)",
              tostring(id), tostring(a.skill), hit.from, hit.to, tostring(at), lead),
              id, a.skill) == false then
              break
            end
            a.cast = at
          end
          a.next = a.next + 1
        end
      end
    end
  end
end

local function worldPosition(handle)
  local p = get(get(get(handle, "entity"), "transform"), "worldPosition")
  if p == nil then return nil end
  local x, y, z = number(p.x), number(p.y), number(p.z)
  if x == nil or y == nil or z == nil then return nil end
  return { x, y, z }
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
  note("%s scan time over %d updates (up to %d entities): entity list %s, alerts %s, bullets %s, markers %s", stamp(tick, now, s),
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

-- Projectiles have no attack alert of their own skill. Every bullet of an enemy that sent an attack
-- alert is followed while it is within BULLET_RANGE; its closing speed comes from its distance on
-- consecutive updates. A parryable one (canBeRebound) due within `lead` ticks is blocked; any other one
-- due within opt.dodgeLead ticks is dodged.
local function trackBullets(handle, s, tick, now, lead, cast, world)
  local hero = worldPosition(handle)
  if hero == nil or type(tick) ~= "number" then return end
  local seen = {}
  local function follow(bullet, data, id, owner)
    local p = worldPosition(bullet)
    if p == nil then return end
    local d = apart(p, hero)
    if d > BULLET_RANGE then return end
    seen[id] = true
    local b = bullets[id]
    if b == nil then
      b = { owner = owner, parryable = get(data, "canBeRebound") == true, near = d }
      bullets[id] = b
      detail("%s bullet %s of enemy %s at %.1f m, parryable %s", stamp(tick, now, s), tostring(id), tostring(b.owner), d,
        tostring(b.parryable))
      -- A parryable bullet that appears next to the hero (a strike placed on the target) gives no approach
      -- to measure; a block costs nothing, so it is blocked at once.
      if d <= BULLET_NEAR and b.parryable then b.threat, b.reason = tick, string.format("appeared at %.1f m", d) end
    elseif tick > b.tick then
      -- Its course since the last read: ticks until it is closest to the hero, and how close that is.
      -- One that passes farther than opt.bulletReach is not answered.
      local dt = tick - b.tick
      local v = { (p[1] - b.p[1]) / dt, (p[2] - b.p[2]) / dt, (p[3] - b.p[3]) / dt }
      local r = { p[1] - hero[1], p[2] - hero[2], p[3] - hero[3] }
      local vv = v[1] * v[1] + v[2] * v[2] + v[3] * v[3]
      if vv > 1e-6 then
        b.course = true
        local closest = -(r[1] * v[1] + r[2] * v[2] + r[3] * v[3]) / vv
        if closest > 0 then
          local miss = apart({ p[1] + v[1] * closest, p[2] + v[2] * closest, p[3] + v[3] * closest }, hero)
          local reach = opt.bulletReach
          if miss <= reach then
            -- ticks until it comes within reach of the hero
            local eta = math.max(closest - math.sqrt(reach * reach - miss * miss) / math.sqrt(vv), 0)
            local due = b.parryable and lead or opt.dodgeLead
            if eta <= due + late and b.threat == nil then
              b.threat, b.arrive, b.reason = tick, tick + eta, string.format("at %.1f m, %.2f m/tick, passing %.1f m from the hero in %.1f ticks", d,
                math.sqrt(vv), miss, eta)
            end
          end
        end
      end
    end
    -- Only a bullet whose course is not known yet (just appeared, or not moving) is taken as arriving
    -- when this close; a moving one is judged by its course above.
    if d <= opt.bulletReach + BULLET_CLOSE_EXTRA and b.threat == nil and not b.course then
      b.threat, b.reason = tick, string.format("came within %.1f m with no course measured", d)
    end
    if b.threat == tick then
      note("%s bullet %s of enemy %s %s (parryable %s)", stamp(tick, now, s), tostring(id), tostring(b.owner), b.reason,
        tostring(b.parryable))
    end
    if b.threat ~= nil and not b.answered and tick - b.threat <= THREAT_RETRY_TICKS then
      local what = string.format("bullet %s of enemy %s %s", tostring(id), tostring(b.owner), b.reason)
      if b.parryable then
        if not cast or castBlock(handle, s, tick, now, what, b.owner, "bullet " .. tostring(id)) ~= false then b.answered = true end
      elseif evade.tick ~= nil and evade.tick >= b.threat then
        b.answered = true
      elseif b.arrive ~= nil and tick > b.arrive + BULLET_PAST_TICKS then
        b.answered = true  -- it has arrived: a dodge now would come too late
      else
        wantEvade(what, "bullets")
      end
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
-- once a stationary projectile's marker fill reaches opt.markerFill; a marker without either is taken as
-- imminent when the hero enters it. One dodge per marker.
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
            note("%s projectile %s of %s: %d ground marker(s) after %d read(s)", stamp(tick, now, s), tostring(e.id), tostring(owner),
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
                  local untilFrame, hitFrom = to + POST_MARKER_TICKS, to
                  for _, hit in ipairs(hitFrames(e.data, cur, s, tick, now) or {}) do
                    if hit.from >= to - HIT_LINK_BEFORE and hit.from <= to + HIT_LINK_AFTER then
                      untilFrame, hitFrom = hit.to + HIT_AFTER_TICKS, hit.from
                      break
                    end
                  end
                  after = { enemy = e.id, skill = cur, to = to, untilFrame = untilFrame, hitFrom = hitFrom }
                  markerAfter[key] = after
                end
                after.shape = shape
                -- The dodge is timed to the hit step that follows the marker (or the marker's end).
                consider(key, shape, after.hitFrom - at, nil, blockAnswers(e.id))
              end
            elseif markerAfter[key] ~= nil and at > to and at <= markerAfter[key].untilFrame then
              local after = markerAfter[key]
              afterSeen[key] = true
              if after.shape ~= nil and covers(after.shape, hero) and not blockAnswers(e.id) then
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

local function autoBlock(handle, s, before, tick, now, queue, lead, cast)
  if type(tick) ~= "number" then return end
  local alertStart = number(get(BigWorld.EAttackAlertType, "Start"))
  for _, e in ipairs(queue) do
    if e.attack and type(e.tick) == "number" and e.source ~= nil then
      local alert = number(e.alert)
      local sync = get(entityData(e.handle), "skillSyncInfo")
      local skill = get(sync, "curSkillId")
      note("%s attack alert %s from enemy %s: skill %s", stamp(tick, now, s), tostring(e.alert), tostring(e.source), tostring(skill))
      local projectile = get(get(e.handle, "entity"), "className") == "BulletEntity"
      if projectile then
        -- Projectiles are followed through their owner's alert (trackBullets) and their markers.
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
    note("%s parry window opened: skill %s index %s", stamp(tick, now, s), tostring(s.cur), tostring(s.curSub))
  end
  if cast then releaseBlock(handle, s, tick, now) else dropHeld(handle, s, tick, now) end
  local t0 = trace and seconds() or nil
  local world = listEntities()
  local t1 = t0 and seconds()
  trackAlerts(handle, s, tick, now, lead, cast, hurt)
  local t2 = t0 and seconds()
  if world ~= nil then trackBullets(handle, s, tick, now, lead, cast, world) end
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

-- Verbose only: what the game itself says about a dodge's invulnerability, so the timing and number of auto
-- dodges can be checked against it. DodgeBehavior is the step of the dodge skill's timeline that carries
-- dodgeHitRecoverTime; ControlProperty.dodgeRecoverTime is what the hero holds while it runs.
local dodgeStepsOf = {}     -- ["skill#index"] = its DodgeBehavior steps { from, to } (game config, read once)
local dodgeWatch = nil      -- { recover, moving }: dodgeRecoverTime on the last update, and whether it was changing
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
    note("%s dodge %s index %s started, last auto dodge cast %s ticks ago: DodgeBehavior at its frames %s", stamp(tick, now, s),
      tostring(s.cur), tostring(s.curSub), tostring(since), window)
  end
  -- The value's type and meaning are not known yet: the first and last update of every run of changes are logged.
  local recover = text(peek(peek(data, "controlProperty"), "dodgeRecoverTime"))
  if dodgeWatch == nil then dodgeWatch = { recover = recover, moving = false } end
  local moving = recover ~= dodgeWatch.recover
  if moving ~= dodgeWatch.moving then
    note("%s dodgeRecoverTime %s: %s -> %s", stamp(tick, now, s), moving and "changing" or "settled", tostring(dodgeWatch.recover),
      tostring(recover))
  end
  dodgeWatch.recover, dodgeWatch.moving = recover, moving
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
    note("%s dodge %s was the hero's skill for %s ticks, then skill %s (slot %s), dodgeRecoverTime %s", stamp(tick, now, s),
      tostring(dodgeWatch.run.skill), tostring(type(tick) == "number" and tick - dodgeWatch.run.tick or nil), tostring(s.cur),
      tostring(s.curSlot), tostring(recover))
    dodgeWatch.run = nil
  end
  -- BaseData.InWitchTime: the witch time a perfect evade grants.
  local inWitch = peek(data, "InWitchTime") == true
  if inWitch ~= (dodgeWatch.witch ~= nil) then
    if inWitch then
      dodgeWatch.witch = tick
      note("%s witch time on, %s ticks after the last auto dodge cast, witchTimeLeftTime %s", stamp(tick, now, s), tostring(since),
        tostring(peek(data, "witchTimeLeftTime")))
    else
      note("%s witch time off after %s ticks", stamp(tick, now, s),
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
    note("%s hit taken %s ticks after the last auto dodge cast: %s DodgeBehavior %s, dodgeRecoverTime %s, witch time %s",
      stamp(tick, now, s), tostring(since), where, window, tostring(recover), tostring(inWitch))
  end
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
-- options: the user's dodge options, by the names of `opt`.
function M.configure(enabled, verbose, targets, autoOn, lead, options)
  cfg.enabled, cfg.verbose, cfg.targets, cfg.autoOn, cfg.lead = enabled, verbose, targets, autoOn, lead
  if type(options) == "table" then
    for name, default in pairs(opt) do
      if type(options[name]) == type(default) then opt[name] = options[name] end
    end
  end
  return "configured"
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
    resetTracking()
    return "nohero", table.concat(lines, "\n")
  end
  resolveAttackSlot()
  local s = snapshot(data)
  local before = previous
  if before ~= nil and before.entity ~= s.entity then
    before, pending = nil, nil
    resetTracking()
  end
  if blockSlot ~= nil and s.curSlot == blockSlot and s.hero ~= nil and s.cur ~= nil and s.cur > 0 then
    blockOf[s.hero] = s.cur
  end
  learnWindow(s)
  local warnings = nil
  if verbose or autoOn then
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

  evade.wanted, evade.witch = nil, nil
  if (autoOn or verbose) and type(tick) == "number" then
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
      note("%s witch time over, witchTimeLeftTime %s", stamp(tick, now, s), tostring(peek(data, "witchTimeLeftTime")))
      witchUntil, holdNoted = nil, false
    end
    if get(data, "IsInWitchTimeArea") == true then
      if witch == nil then
        local from = get(get(get(invoke(data, "GetWitchTimeAreaFrom"), "entity"), "data"), "entityId")
        witch = { tick = tick, from = from }
        note("%s in the witch time area of %s", stamp(tick, now, s), tostring(from))
      end
      -- The game's own warning outranks every estimate: it takes the dodge request. A dodge whose
      -- perfect-evade window still covers the area's start gets the witch time itself.
      if evade.tick == nil or witch.tick - evade.tick > perfectWindow() then
        if not opt.area then
          -- switched off
        elseif blockAnswers(witch.from) then
          if not witch.blocked then
            witch.blocked = true
            note("%s witch time area of %s: its hit is left to the block", stamp(tick, now, s), tostring(witch.from))
          end
        else
          evade.wanted = string.format("witch time area of %s for %d ticks", tostring(witch.from), tick - witch.tick)
          evade.witch = true
        end
      elseif not witch.dodged then
        witch.dodged = true
      end
    elseif witch ~= nil then
      note("%s out of the witch time area of %s after %d ticks%s", stamp(tick, now, s), tostring(witch.from), tick - witch.tick,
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
  return "released", table.concat(lines, "\n")
end

local old = rawget(_G, "CabbirdEasyRotation")
if old ~= nil and old ~= M and type(old.release) == "function" then pcall(old.release) end
rawset(_G, "CabbirdEasyRotation", M)
return "installed"
