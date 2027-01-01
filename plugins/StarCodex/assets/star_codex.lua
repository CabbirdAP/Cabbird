-- 星临图志: scan star codex entries with remaining star-bond rewards, level the
-- previous evolution form in the warehouse with exp fruits, then evolve it.
local M = {}

local FRUITS = {
    { id = 402000, exp = 100 },
    { id = 402001, exp = 500 },
    { id = 402002, exp = 2000 },
    { id = 402003, exp = 5000 },
}
local COIN_DENOM = { 1, 5, 20, 50 }

local state = {
    entries = {},
    logs = {},
    scanned = false,
    running = false,
    phase = "idle",
    queue = {},
    qindex = 1,
    current = nil,
    bag = { 0, 0, 0, 0 },
    nextAt = 0,
    phaseStart = 0,
    evoSent = false,
    pageClosedAt = nil,
    counters = { ok = 0, fail = 0 },
    settings = { skipLocked = true, autoCloseEvo = true },
    totalCatalog = 0,
    remainingCount = 0,
    runnableCount = 0,
    missingPrev = 0,
    busyPrev = 0,
    dirty = true,
}

local plan_cache = {}

local function pget(fn)
    local ok, v = pcall(fn)
    if ok then return v end
    return nil
end

local function add_log(text)
    local line = tostring(text)
    table.insert(state.logs, line)
    if #state.logs > 60 then table.remove(state.logs, 1) end
end

local function json_escape(s)
    s = tostring(s)
    s = string.gsub(s, "\\", "\\\\")
    s = string.gsub(s, '"', '\\"')
    s = string.gsub(s, "\b", "\\b")
    s = string.gsub(s, "\f", "\\f")
    s = string.gsub(s, "\n", "\\n")
    s = string.gsub(s, "\r", "\\r")
    s = string.gsub(s, "\t", "\\t")
    s = string.gsub(s, "[%z\1-\31]", function(c)
        return string.format("\\u%04x", string.byte(c))
    end)
    return s
end

local function json_encode(v)
    local t = type(v)
    if v == nil then return "null" end
    if t == "boolean" then return v and "true" or "false" end
    if t == "number" then
        if v ~= v or v == math.huge or v == -math.huge then return "0" end
        if math.type and math.type(v) == "integer" then return tostring(v) end
        return string.format("%.6g", v)
    end
    if t == "string" then return '"' .. json_escape(v) .. '"' end
    if t == "table" then
        local is_arr = true
        local max_i = 0
        local count = 0
        for k in next, v do
            count = count + 1
            if type(k) ~= "number" or k <= 0 or math.floor(k) ~= k then
                is_arr = false
                break
            end
            if k > max_i then max_i = k end
        end
        if is_arr and max_i == count then
            local parts = {}
            for i = 1, count do parts[i] = json_encode(v[i]) end
            return "[" .. table.concat(parts, ",") .. "]"
        end
        local parts = {}
        for k, iv in next, v do
            parts[#parts + 1] = '"' .. json_escape(k) .. '":' .. json_encode(iv)
        end
        return "{" .. table.concat(parts, ",") .. "}"
    end
    return '"' .. json_escape(tostring(v)) .. '"'
end

local function pet_name(pet_tpl, pid)
    local row = pget(function() return pet_tpl:getTplById(pid) end)
    if not row then return "奇波#" .. tostring(pid), nil end
    local nm = pget(function() return pet_tpl:getName(row) end)
    if type(nm) ~= "string" or nm == "" then nm = "奇波#" .. tostring(pid) end
    return nm, row
end

local function codex_num(row)
    if not row then return "?" end
    local n = tostring(row.iconographyNum or "?")
    local suffix = row.iconographyNumSuffix
    if suffix ~= nil then n = n .. tostring(suffix) end
    return n
end

local function formation_set()
    local set = {}
    local fm = rawget(_G, "L_FormationManager") or _G["L_FormationManager"]
    if not fm then return set end
    local fType = tonumber(pget(function() return fm:getCurFormationType() end)) or 1
    local fIdx = tonumber(pget(function() return fm:getUsingTeamIndex(fType) end)) or 1
    for slot = 1, 3 do
        local g = pget(function() return fm:getFormationPosPetGuid(fType, fIdx, slot) end)
        if g and g ~= 0 then set[tostring(g)] = true end
    end
    return set
end

local function is_busy(p, formation)
    if formation[tostring(p.guid)] then return true end
    if (tonumber(p.work_status) or 0) ~= 0 then return true end
    if (tonumber(p.work_build) or 0) ~= 0 then return true end
    if type(p.isWorking) == "function" and pget(function() return p:isWorking() end) == true then return true end
    return false
end

local function exp_sum(lt, lv)
    local ok, v = pcall(function() return lt:getExpSumToCurLevel(lv) end)
    if ok and type(v) == "number" then return v end
    return 0
end

-- Pick a fruit combination covering at least need_exp with the least possible
-- overshoot and, for the same total, the fewest fruits. All fruit values are
-- multiples of 100, so work in 100-exp units (coins: 50, 20, 5, 1). Any plan
-- can be rounded to within 50 units of the requirement, so only a 51-value
-- window above the requirement is checked, and each total is solved directly.
local function plan_for_total(total_units, avail)
    local best = nil
    local best_count = nil
    -- A coin's residue class repeats every few steps; checking the top window
    -- of 50-coins and 20-coins is enough to find the fewest-fruit exact cover.
    local max50 = math.min(avail[4], math.floor(total_units / 50))
    for a50 = max50, math.max(0, max50 - 8), -1 do
        local rest1 = total_units - 50 * a50
        local max20 = math.min(avail[3], math.floor(rest1 / 20))
        for a20 = max20, math.max(0, max20 - 4), -1 do
            local rest2 = rest1 - 20 * a20
            local a5 = math.min(avail[2], math.floor(rest2 / 5))
            local a1 = rest2 - 5 * a5
            if a1 <= avail[1] then
                local count = a50 + a20 + a5 + a1
                if best == nil or count < best_count then
                    best = { a1, a5, a20, a50 }
                    best_count = count
                end
            end
        end
    end
    return best
end

local function plan_fruits(need_exp)
    if need_exp <= 0 then return { items = {}, total = 0 } end
    local cached = plan_cache[need_exp]
    if cached ~= nil then
        if cached == false then return nil end
        return cached
    end
    local need_units = math.ceil(need_exp / 100)
    local avail = {}
    for i = 1, 4 do avail[i] = math.max(0, math.floor(tonumber(state.bag[i]) or 0)) end
    local best = nil
    for extra = 0, 50 do
        best = plan_for_total(need_units + extra, avail)
        if best then break end
    end
    if not best then
        plan_cache[need_exp] = false
        return nil
    end
    local items = {}
    local total_units = 0
    for i = 1, 4 do
        if best[i] > 0 then
            items[#items + 1] = { item_id = FRUITS[i].id, item_num = best[i] }
            total_units = total_units + best[i] * COIN_DENOM[i]
        end
    end
    local plan = { items = items, total = total_units * 100 }
    plan_cache[need_exp] = plan
    return plan
end

local function find_pet(guid)
    local ps = rawget(_G, "L_PetStore") or _G["L_PetStore"]
    if not ps then return nil end
    local list = pget(function() return ps:getPetList() end)
    if type(list) ~= "table" then return nil end
    local key = tostring(guid)
    for _, p in pairs(list) do
        if p and tostring(p.guid) == key then return p end
    end
    return nil
end

function M.set_bag(c100, c500, c2000, c5000)
    local next_bag = {
        math.max(0, math.floor(tonumber(c100) or 0)),
        math.max(0, math.floor(tonumber(c500) or 0)),
        math.max(0, math.floor(tonumber(c2000) or 0)),
        math.max(0, math.floor(tonumber(c5000) or 0)),
    }
    local changed = false
    for i = 1, 4 do
        if state.bag[i] ~= next_bag[i] then changed = true end
        state.bag[i] = next_bag[i]
    end
    if changed then
        plan_cache = {}
        state.dirty = true
    end
    return "ok"
end

function M.set_settings(skip_locked, auto_close_evo)
    local changed = false
    if skip_locked ~= nil then
        local v = skip_locked == true or skip_locked == 1
        if state.settings.skipLocked ~= v then state.settings.skipLocked = v; changed = true end
    end
    if auto_close_evo ~= nil then
        local v = auto_close_evo == true or auto_close_evo == 1
        if state.settings.autoCloseEvo ~= v then state.settings.autoCloseEvo = v; changed = true end
    end
    if changed then state.dirty = true end
    return "ok"
end

function M.scan()
    local cs = _G["L_CatalogStore"]
    local gt = _G["L_GameTpl"]
    local ps = _G["L_PetStore"]
    if not cs or not cs.data or type(cs.data.petCatalog) ~= "table" then
        add_log("图鉴数据不可用，请先进入游戏并打开星临图志")
        state.scanned = false
        return M.snapshot_json()
    end
    if not gt then
        add_log("配置表不可用，请先进入游戏")
        state.scanned = false
        return M.snapshot_json()
    end
    local pt = pget(function() return gt:getPetTpl() end)
    local rt = pget(function() return gt:getPetRankTpl() end)
    local lt = pget(function() return gt:getPetLevelTpl() end)
    if not pt or not rt or not lt then
        add_log("宠物配置表不可用")
        state.scanned = false
        return M.snapshot_json()
    end
    -- Build target pid -> previous form / required level from pet_rank rows.
    local prev = {}
    for id = 500000, 501500 do
        local row = pget(function() return rt:getTplById(id) end)
        if row then
            local nxt = tonumber(row.nextPetId) or 0
            local need = tonumber(row.levelNeed) or 0
            if nxt > 0 then prev[nxt] = { id, need } end
        end
    end
    local pets = pget(function() return ps:getPetList() end)
    if type(pets) ~= "table" then pets = {} end
    local formation = formation_set()
    local entries = {}
    local total, remaining, runnable, missing_prev, busy_prev = 0, 0, 0, 0, 0
    for pid, e in pairs(cs.data.petCatalog) do
        total = total + 1
        local nm, row = pet_name(pt, pid)
        local max = row and (tonumber(row.iconographyreporttimes) or 0) or 0
        local claimed = tonumber(e.reportRewardTimes) or 0
        local rem = max - claimed
        if rem > 0 then
            remaining = remaining + 1
            local pv = prev[tonumber(pid)]
            local item = {
                pid = tonumber(pid), num = codex_num(row), name = nm,
                remaining = rem, max = max, claimed = claimed,
                hasPrev = pv ~= nil,
                prevId = pv and pv[1] or 0,
                levelNeed = pv and pv[2] or 0,
                prevName = pv and pet_name(pt, pv[1]) or "",
                petGuid = "", petLv = 0, petExp = 0, needExp = 0,
                petCount = 0, candidateCount = 0, petLocked = false, lockedCount = 0,
                status = "基础形态", canRun = false,
            }
            if pv then
                local prev_id, need_lv = pv[1], pv[2]
                local total_pets, idle_pets, locked_pets = 0, 0, 0
                local best = nil
                for _, p in pairs(pets) do
                    if tonumber(p.petId or p.id) == prev_id then
                        total_pets = total_pets + 1
                        local locked = p.is_lock == true
                        if locked then locked_pets = locked_pets + 1 end
                        if not is_busy(p, formation) then
                            idle_pets = idle_pets + 1
                            if not (state.settings.skipLocked and locked) then
                                local lv = tonumber(p.lv) or 1
                                local score = (lv >= need_lv and 1000000000 or (lv * 1000)) + (locked and 0 or 100) + lv
                                if not best or score > best.score then
                                    best = { p = p, lv = lv, exp = tonumber(p.exp) or 0, locked = locked, score = score }
                                end
                            end
                        end
                    end
                end
                item.petCount = total_pets
                item.lockedCount = locked_pets
                item.candidateCount = 0
                if best then
                    item.candidateCount = 1
                    item.petLocked = best.locked
                    item.petGuid = tostring(best.p.guid)
                    item.petLv = best.lv
                    item.petExp = best.exp
                    local cur_total = exp_sum(lt, best.lv) + best.exp
                    local target_total = exp_sum(lt, need_lv)
                    local need_exp = target_total - cur_total
                    if need_exp < 0 then need_exp = 0 end
                    item.needExp = need_exp
                    if need_exp > 0 and not plan_fruits(need_exp) then
                        item.status = "经验果实不足"
                    else
                        item.status = "可执行"
                        item.canRun = true
                        runnable = runnable + 1
                    end
                else
                    if state.settings.skipLocked and locked_pets > 0 and idle_pets == locked_pets then
                        item.status = "上一形态已锁定"
                    elseif total_pets > 0 then
                        item.status = "上一形态打工/编队中"
                        busy_prev = busy_prev + 1
                    else
                        item.status = "仓库无上一形态"
                        missing_prev = missing_prev + 1
                    end
                end
            end
            entries[#entries + 1] = item
        end
    end
    table.sort(entries, function(a, b)
        local na = tonumber(tostring(a.num):match("%d+")) or 999999
        local nb = tonumber(tostring(b.num):match("%d+")) or 999999
        if na ~= nb then return na < nb end
        return tostring(a.num) < tostring(b.num)
    end)
    state.entries = entries
    state.totalCatalog = total
    state.remainingCount = remaining
    state.runnableCount = runnable
    state.missingPrev = missing_prev
    state.busyPrev = busy_prev
    state.scanned = true
    add_log(string.format("检索完成：图鉴 %d 条，仍有奖励 %d 条，可执行 %d 条（无上一形态 %d，打工/编队 %d，跳过锁定=%s）",
        total, remaining, runnable, missing_prev, busy_prev, state.settings.skipLocked and "开" or "关"))
    return M.snapshot_json()
end

function M.open_catalog()
    local ui = _G["L_UI"]
    if not ui then
        add_log("游戏界面尚未就绪")
        return "no_ui"
    end
    local ok, err = pcall(function() ui:open("pagePetCatalogue") end)
    if not ok then
        add_log("打开星临图志失败：" .. tostring(err))
        return "error"
    end
    return "ok"
end

local function finish_current(success, reason)
    local cur = state.current
    if cur then
        local e = cur.entry
        e.canRun = false  -- one attempt per codex entry per scan; click 检索图鉴 to reconsider
        if success then
            e.status = "完成（需重新检索）"
            state.counters.ok = state.counters.ok + 1
            if reason and reason ~= "" then add_log(reason) end
        else
            e.status = "失败：" .. tostring(reason or "未知")
            state.counters.fail = state.counters.fail + 1
            add_log(string.format("NO.%s %s 失败：%s", e.num, e.name, tostring(reason or "未知")))
        end
    end
    state.current = nil
    state.qindex = state.qindex + 1
    state.phase = "idle"
    state.nextAt = 0
end

local function is_page_open(name)
    local uim = pget(function() return CS and CS.Azur and CS.Azur.Gameplay and CS.Azur.Gameplay.UI and CS.Azur.Gameplay.UI.UIManager end)
    if uim then
        local a = pget(function() return uim.IsPageOpeningOrOpened(name) end)
        local b = pget(function() return uim.IsPageShowed(name) end)
        if a == true or b == true then return true end
    end
    local lui = _G["L_UI"]
    if lui and type(lui.checkPageOpen) == "function" then
        if pget(function() return lui:checkPageOpen(name) end) == true then return true end
    end
    return false
end

local function close_page(name)
    local uim = pget(function() return CS and CS.Azur and CS.Azur.Gameplay and CS.Azur.Gameplay.UI and CS.Azur.Gameplay.UI.UIManager end)
    if uim and is_page_open(name) then
        local ok = pcall(function() uim.Close(name, nil, nil, true) end)
        if ok then return true end
    end
    local lui = _G["L_UI"]
    if lui and type(lui.close) == "function" and is_page_open(name) then
        local ok = pcall(function() lui:close(name) end)
        if ok then return true end
    end
    return false
end

local function begin_next(now)
    while state.qindex <= #state.queue do
        local e = state.queue[state.qindex]
        local pet = find_pet(e.petGuid)
        if not pet then
            finish_current(false, "仓库中找不到这只奇波")
            return
        end
        local pid = tonumber(pet.petId or pet.id)
        if pid == e.pid then
            finish_current(true, string.format("NO.%s %s 已经是目标形态", e.num, e.name))
            return
        end
        if pid ~= e.prevId then
            finish_current(false, "奇波形态已变化")
            return
        end
        if state.settings.skipLocked and pet.is_lock == true then
            finish_current(false, "已锁定（设置跳过）")
            return
        end
        local lv = tonumber(pet.lv) or 1
        local exp = tonumber(pet.exp) or 0
        local lt = pget(function() return _G["L_GameTpl"]:getPetLevelTpl() end)
        local target_total = lt and exp_sum(lt, e.levelNeed) or 0
        local cur_total = lt and (exp_sum(lt, lv) + exp) or 0
        local need_exp = target_total - cur_total
        if need_exp < 0 then need_exp = 0 end
        state.current = { entry = e, guid = e.petGuid, guidValue = pet.guid, targetPid = e.pid, prevId = e.prevId, levelNeed = e.levelNeed, start = now }
        e.petLv = lv
        e.petExp = exp
        e.needExp = need_exp
        if lv >= e.levelNeed or need_exp <= 0 then
            state.phase = "evolving"
            state.phaseStart = now
            state.evoSent = false
            state.pageClosedAt = nil
            state.waitNoted = false
            e.status = "进化中"
            return
        end
        local plan = plan_fruits(need_exp)
        if not plan then
            finish_current(false, "经验果实不足")
            return
        end
        local ok, err = pcall(function()
            _G["L_PetStore"]:req_changeLvUpPet(pet.guid, plan.items)
        end)
        if not ok then
            finish_current(false, "喂食请求失败：" .. tostring(err))
            return
        end
        state.phase = "feeding"
        state.phaseStart = now
        e.status = "喂食中"
        local parts = {}
        for _, it in ipairs(plan.items) do parts[#parts + 1] = tostring(it.item_id) .. "×" .. tostring(it.item_num) end
        add_log(string.format("NO.%s %s：Lv.%d → Lv.%d，喂食 %s（+%d 经验，需 %d）",
            e.num, e.name, lv, e.levelNeed, table.concat(parts, " + "), plan.total, need_exp))
        return
    end
    state.running = false
    state.phase = "idle"
    state.current = nil
    -- refresh remaining counts / warehouse snapshot after the run
    if state.counters.ok > 0 or state.counters.fail > 0 then
        add_log(string.format("执行结束：成功 %d 条，失败 %d 条", state.counters.ok, state.counters.fail))
    end
end

local function tick_feed(now)
    local cur = state.current
    if not cur then finish_current(false, "状态丢失"); return end
    local e = cur.entry
    local pet = find_pet(cur.guid)
    if pet and tonumber(pet.petId or pet.id) == cur.targetPid then
        finish_current(true, string.format("NO.%s %s 已进化完成", e.num, e.name))
        return
    end
    if pet and tonumber(pet.petId or pet.id) == cur.prevId then
        local lv = tonumber(pet.lv) or 1
        local exp = tonumber(pet.exp) or 0
        local lt = pget(function() return _G["L_GameTpl"]:getPetLevelTpl() end)
        if lt then
            local total = exp_sum(lt, lv) + exp
            local target = exp_sum(lt, cur.levelNeed)
            e.petLv = lv
            e.petExp = exp
            if lv >= cur.levelNeed or total >= target then
                state.phase = "evolving"
                state.phaseStart = now
                state.evoSent = false
                state.pageClosedAt = nil
                e.status = "进化中"
                e.needExp = 0
                return
            end
        end
    end
    if now - state.phaseStart > 10 then
        finish_current(false, "等待喂食结果超时")
    end
end

local function tick_evolve(now)
    local cur = state.current
    if not cur then finish_current(false, "状态丢失"); return end
    local e = cur.entry
    local pet = find_pet(cur.guid)
    local pid = pet and tonumber(pet.petId or pet.id) or -1
    local auto_close = state.settings.autoCloseEvo
    local page_open = is_page_open("pagePetEvo")
    if pid == cur.targetPid then
        if auto_close then
            close_page("pagePetEvo")
            finish_current(true, string.format("NO.%s %s 已进化为 %s", e.num, e.name, e.name))
            return
        end
        -- Keep the evolution result page for the player; finish once they close it.
        if not page_open then
            finish_current(true, string.format("NO.%s %s 已进化为 %s", e.num, e.name, e.name))
            return
        end
    end
    if pid ~= cur.prevId and pid ~= -1 and pid ~= cur.targetPid then
        if auto_close then close_page("pagePetEvo") end
        finish_current(false, "进化后形态不是目标图鉴")
        return
    end
    if not state.evoSent then
        local guid_value = cur.guidValue
        if guid_value == nil and pet then guid_value = pet.guid end
        local ok, err = pcall(function() _G["L_PetStore"]:playEvolutionTimeline(guid_value) end)
        if not ok then
            finish_current(false, "进化请求失败：" .. tostring(err))
            return
        end
        state.evoSent = true
        state.phaseStart = now
        add_log(string.format("NO.%s %s：请求进化 %s → %s", e.num, e.name, e.prevName, e.name))
        return
    end
    if auto_close then
        if page_open and (not state.pageClosedAt or now - state.pageClosedAt > 0.8) then
            if close_page("pagePetEvo") then state.pageClosedAt = now end
        end
        if now - state.phaseStart > 12 then
            close_page("pagePetEvo")
            finish_current(false, "等待进化结果超时")
        end
    else
        if page_open and not state.waitNoted then
            state.waitNoted = true
            add_log(string.format("NO.%s %s：已保留进化结算页，请手动点继续", e.num, e.name))
        end
        if now - state.phaseStart > 180 then
            finish_current(false, "等待手动关闭进化页超时")
        end
    end
end

function M.start(limit)
    if state.running then return M.snapshot_json() end
    if not state.scanned then M.scan() end
    local q = {}
    for _, e in ipairs(state.entries) do
        if e.canRun then q[#q + 1] = e end
    end
    if #q == 0 then
        add_log("没有可执行的条目：请先点击「检索图鉴」（已处理过的条目需重新检索，且需图鉴仍有奖励、仓库有未锁定可用的上一形态）")
        return M.snapshot_json()
    end
    limit = tonumber(limit) or 0
    if limit > 0 and #q > limit then
        for i = #q, limit + 1, -1 do q[i] = nil end
    end
    state.queue = q
    state.qindex = 1
    state.current = nil
    state.running = true
    state.phase = "idle"
    state.counters = { ok = 0, fail = 0 }
    state.nextAt = 0
    add_log(string.format("开始执行：共 %d 条", #q))
    return M.snapshot_json()
end

function M.stop()
    if state.running then add_log("已手动停止") end
    if state.current and state.phase == "evolving" and state.settings.autoCloseEvo then close_page("pagePetEvo") end
    state.running = false
    state.phase = "idle"
    state.current = nil
    return M.snapshot_json()
end

function M.tick(now)
    now = tonumber(now) or 0
    local changed = state.dirty
    if state.running and now >= state.nextAt then
        state.nextAt = now + 0.25
        changed = true
        if state.phase == "idle" then
            begin_next(now)
        elseif state.phase == "feeding" then
            tick_feed(now)
        elseif state.phase == "evolving" then
            tick_evolve(now)
        end
        -- keep the currently processed entry's live level in the snapshot
        if state.current then
            local pet = find_pet(state.current.guid)
            if pet then
                state.current.entry.petLv = tonumber(pet.lv) or state.current.entry.petLv
                state.current.entry.petExp = tonumber(pet.exp) or state.current.entry.petExp
            end
        end
    end
    if not changed then return "null" end
    return M.snapshot_json()
end

function M.snapshot_json()
    local entries = {}
    for _, e in ipairs(state.entries) do
        entries[#entries + 1] = {
            pid = e.pid, num = e.num, name = e.name,
            remaining = e.remaining, max = e.max,
            hasPrev = e.hasPrev, prevId = e.prevId, prevName = e.prevName, levelNeed = e.levelNeed,
            petGuid = e.petGuid, petLv = e.petLv, petExp = e.petExp, needExp = e.needExp,
            petCount = e.petCount, candidateCount = e.candidateCount, petLocked = e.petLocked,
            status = e.status, canRun = e.canRun,
        }
    end
    state.dirty = false
    return json_encode({
        scanned = state.scanned,
        running = state.running,
        phase = state.phase,
        bag = state.bag,
        entries = entries,
        logs = state.logs,
        counters = state.counters,
        totalCatalog = state.totalCatalog,
        remainingCount = state.remainingCount,
        runnableCount = state.runnableCount,
        missingPrev = state.missingPrev,
        busyPrev = state.busyPrev,
    })
end

rawset(_G, "StarCodex", M)
return "ok"
