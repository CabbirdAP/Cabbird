-- release_do.lua -- gives the pets of the player away.
--
-- The game asks for the release with a way of its own, which is written in
-- C#, and the way of the game takes the ids of the pets as they are and
-- gives them to the server with the encoder of the game.
--
-- The ids of the pets are given to the script as they are written, and the
-- script looks for the pets of the warehouse itself, for the id of a pet is
-- sixty-four bits and it must not go through a float.
--
-- The server refuses too many pets at once, so the pets are given away in
-- small groups, one group after the other, and every answer of the server
-- is written down.
--
-- The game gives the materials of a release back, but only up to a limit of
-- every day, and the game says so when the limit is reached.  The pets are
-- given away either way.

local KEY = "__home_inv_release"
local SEND = "__home_inv_release_send"

-- The size of one group.  The server has a limit of its own, and the limit
-- is not told, so the group is small enough to be under it.
local GROUP = 10

-- The state of the request.  Every request has a state of its own, for
-- the state of the one before it is of no use, and the number of the pets
-- that were sent before it would keep the new ones from being sent.
local function fresh()
  -- 状态里只有数字和文字，没有游戏里的东西：状态是留在游戏的已加载的
  -- 包里的，插件走了它还在，而游戏里的东西已经没有了。
  local s = {
    done = false, code = 0, count = 0, asked = 0, sent = 0,
    answers = {}, failures = {}, done_texts = {}, group = GROUP, waiting = false
  }
  package.loaded[KEY] = s
  return s
end

local function state()
  local s = package.loaded[KEY]
  if type(s) ~= "table" then return fresh() end
  return s
end

local function say(text)
  local parts = {}
  for _, part in ipairs(text) do parts[#parts + 1] = tostring(part) end
  pcall(function() print("[kibo-release] " .. table.concat(parts, " ")) end)
end

-- The way of the game that gives a pet away.  It is found once and kept,
-- for the check of the answer needs it too.
local function manager()
  local okWorld, world = pcall(function()
    return CS.Lens.Gameplay.Modules.Azur.AzurWorld
  end)
  if not okWorld or world == nil then return nil end
  local okMgr, found = pcall(function() return world.petMgr end)
  if not okMgr or found == nil then return nil end
  return found
end

-- Sends one group of the pets and waits for the answer of the server.
package.loaded[SEND] = function()
  local s = state()
  if type(s.ids) ~= "table" or s.sent >= #s.ids then return end
  local mgr = manager()
  if mgr == nil then
    s.stage = "no-manager"
    s.done = true
    return
  end
  -- The table of the pets begins at one, for the length of a table of the
  -- game is counted from one, and a table that begins at zero has no length
  -- at all.
  local group = {}
  for index = s.sent + 1, math.min(s.sent + s.group, #s.ids) do
    group[#group + 1] = s.ids[index]
  end
  -- The state of this request, for the answer of the server may come
  -- late.  A late answer belongs to the request that asked for it, and
  -- not to the one that is running now.
  local mine = s
  local ok, err = pcall(function()
    mgr:ReqRemovePet(group, function(errorCode, rspData)
      local t = package.loaded[KEY]
      if type(t) ~= "table" then return end
      if t ~= mine then return end
      local code = tonumber(errorCode) or 0
      t.answers[#t.answers + 1] = code
      if code == 10557 then
        -- The server takes fewer pets at a time than was asked.  Not one of
        -- them is given away, so the number that was sent is not moved on,
        -- and the group is made smaller and the same pets are asked for
        -- again.
        -- The group that was asked for is the one that is halved, for
        -- the limit of the group may be bigger than the group that was
        -- really sent.
        local smaller = math.floor(#group / 2)
        if smaller < 1 then smaller = 1 end
        if smaller < #group then
          t.group = smaller
        else
          -- The group is one pet already and the server still will not
          -- have it, so this pet is left alone.
          t.sent = t.sent + #group
          t.failures = t.failures or {}
          t.failures[#t.failures + 1] = code
        end
        t.waiting = false
        t.lastAnswer = os.time()
        say({ "release_do: the group is too big", tostring(code), "sent", tostring(t.sent),
              "of", tostring(t.asked) })
        return
      end
      if code ~= 0 then
        t.failures = t.failures or {}
        t.failures[#t.failures + 1] = code
      else
        t.count = t.count + #group
        -- The ids of the pets that are gone, as they are written, for the
        -- ones that are gone must be taken off the list.
        t.done_texts = t.done_texts or {}
        for _, id in ipairs(group) do
          t.done_texts[#t.done_texts + 1] = tostring(id)
        end
      end
      t.sent = t.sent + #group
      t.waiting = false
      t.lastAnswer = os.time()
      -- Every pet of the list is gone when the last group has been
      -- answered.
      if type(t.ids) == "table" and t.sent >= #t.ids then
        t.done = true
        t.stage = "finished"
      end
      say({ "release_do: the answer", tostring(code), "sent", tostring(t.sent),
            "of", tostring(t.asked) })
    end)
  end)
  if not ok then
    s.stage = "call-error"
    s.call_error = tostring(err)
    s.done = true
    return
  end
  s.waiting = true
  s.lastAnswer = os.time()
  s.stage = "sent"
end

local s = fresh()
s.stage = "begin"

-- The pets that are asked for, found in the warehouse of the player.
local wanted = {}
for part in string.gmatch("SCRIPT_IDS", "[^,]+") do
  local text = part:match("^%s*(.-)%s*$")
  if text and #text > 0 then wanted[text] = true end
end
if next(wanted) == nil then
  s.stage = "no-ids"
  return 'no-ids'
end

local okAll, petList = pcall(function() return L_PetStore:getPetList() end)
if not okAll or type(petList) ~= "table" then
  s.stage = "no-list"
  return 'no-list'
end

local ids = {}
for _, p in pairs(petList) do
  if type(p) == "table" then
    local text = tostring(p.guid or "")
    if wanted[text] then
      -- The id of the pet as the game gives it.  It is whole in the Lua of
      -- the game, and the way of the game takes it as a whole number.
      ids[#ids + 1] = p.guid
      wanted[text] = nil
    end
  end
end
if #ids == 0 then
  s.stage = "not-found"
  return 'not-found'
end

s.ids = ids
s.asked = #ids
s.deadline = os.time() + 12 + math.floor(#ids / GROUP) * 5
s.stage = "prepared"
say({ "release_do: prepared", tostring(#ids) })

if manager() == nil then
  s.stage = "no-manager"
  return 'no-manager'
end

package.loaded[SEND]()

return 'asked:' .. tostring(#ids)
