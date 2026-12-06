-- release_check.lua -- the answer of the server to the release of the pets.
--
-- The answer is left in the loaded packages by the script of the release,
-- for every script the game runs has a world of its own, and the loaded
-- packages are the one thing that is shared between them.
--
-- The pets are given away in small groups, and the next group is sent when
-- the answer of the server to the one before it has come.

local KEY = "__home_inv_release"
local SEND = "__home_inv_release_send"

local function check()
local s = package.loaded[KEY]
if type(s) ~= "table" then return 'idle|0|0|0|none' end

local function send()
  local fn = package.loaded[SEND]
  if type(fn) == "function" then pcall(fn) end
end

-- The answer of the group that was sent has come, so the next group goes.
--
-- The answer is looked for by its number and not by the waiting, for the
-- waiting ends when the answer comes.
if not s.done and type(s.answers) == "table" and #s.answers > (s.answered or 0) then
  s.answered = #s.answers
  if type(s.ids) == "table" and s.sent < #s.ids then
    s.waiting = true
    send()
  else
    s.done = true
    s.stage = "finished"
  end
end

-- The server did not answer at all, and the pets that were sent are left
-- alone, for they may have been given away.
if not s.done and s.waiting and os.time() > (s.lastAnswer or 0) + 8 then
  s.done = true
  s.stage = "no-answer"
  s.code = -1
end

-- The request has a time of its own, and the time is over when it is up.
--
-- The budget of the request is twelve seconds and five for every group of
-- ten pets.  The plugin waits a little longer than that, for the script is
-- the one that says when the request is over.
if not s.done and s.deadline and os.time() > s.deadline then
  s.done = true
  s.stage = "no-answer"
  s.code = -1
end

-- The last answer that was a refusal is the one that is told, for the
-- server gives one answer for the whole group.
--
-- The answer of a server that did not answer at all is -1, and it is not
-- the same as an answer of 0.  The 0 that is worked out here is the
-- refusal of nothing, and it must not hide the -1 of a timeout.
local code = 0
if type(s.failures) == "table" then
  for _, value in ipairs(s.failures) do
    if tonumber(value) and tonumber(value) ~= 0 then code = tonumber(value) end
  end
end
if s.code == -1 then code = -1 end
s.code = code

-- The parts of the state that are of use, joined by a bar.
local parts = {}
for k, v in pairs(s) do
  if type(k) == "string" and k ~= "ids" and k ~= "texts" and k ~= "originals" and
      k ~= "manager" and k ~= "answers" and k ~= "failures" then
    parts[#parts + 1] = tostring(k) .. "=" .. tostring(v)
  end
end
table.sort(parts)
local failures = {}
if type(s.failures) == "table" then
  for _, value in ipairs(s.failures) do failures[#failures + 1] = tostring(value) end
end
parts[#parts + 1] = "answers=" .. table.concat(failures, ",")

-- The ids of the pets that are gone, as the last part, for they are of a
-- kind of their own and they are many.
local gone = {}
if type(s.done_texts) == "table" then
  for _, value in ipairs(s.done_texts) do gone[#gone + 1] = tostring(value) end
end

return tostring(s.done == true) .. '|' .. tostring(code) .. '|' ..
       tostring(s.count or 0) .. '|' .. tostring(s.asked or 0) .. '|' ..
       table.concat(parts, ",") .. '|' .. table.concat(gone, ",")
end

local ok, result = pcall(check)
if not ok then return 'error|0|0|0|' .. tostring(result) end
return result
