-- KiboSkillAuto 核心 Lua 模块 (安装到 _G.KiboSkillAuto)
-- 全部游戏接口基于实机探针确认
-- 支持通过 Cabbird 插件热重载或放置 state/plugins/mayuzumi.kibo-skill-auto/override.lua 覆盖

local M = {}

local ACTIVE_SKILL_COND_ID = 13081
local COMMAND_PET_ULTRA_SLOT = 5
local DEFAULT_TARGET_COUNT = 50
local MAX_LOGS = 80
local MAX_PREVIEW_BATCHES = 60

local ABYSS_TARGET_MODE_INT = 1      -- AbyssModeNewer
local ABYSS_TARGET_LEVEL_ID = 10001  -- 塑流圜影Ⅰ
local ABYSS_TARGET_DUNGEON_ID = 34760
local ABYSS_TRIGGER_CFG_ID = 4012

--------------------------------------------------------------------------------
-- 内部工具函数
--------------------------------------------------------------------------------
local function pget(fn)
    local ok, v = pcall(fn)
    if ok then return v end
    return nil
end

local function gget(name)
    local ok, v = pcall(function() return _G[name] end)
    if ok then return v end
    return nil
end

local function modget(name)
    if type(package) ~= "table" or type(package.loaded) ~= "table" then return nil end
    return package.loaded[name]
end

local function trim(s)
    if type(s) ~= "string" then return "" end
    return (string.gsub(s, "^%s*(.-)%s*$", "%1"))
end

local function safe_str(x)
    if x == nil then return "" end
    local s = tostring(x)
    s = string.gsub(s, "[\t\r\n]", " ")
    return s
end

local function lower_str(x)
    local ok, s = pcall(function() return string.lower(tostring(x)) end)
    return ok and s or ""
end

local function resolve_lang(val)
    if val == nil then return nil end
    if type(val) == "string" then
        if val == "" then return nil end
        local lcfg = gget("L_Config")
        if lcfg then
            local r = pget(function() return lcfg:provider(val) end)
            if type(r) == "string" and r ~= "" then return r end
        end
        return val
    end
    if type(val) == "table" then
        local lcfg = gget("L_Config")
        if lcfg then
            local r = pget(function() return lcfg:provider(val) end)
            if type(r) == "string" and r ~= "" then return r end
        end
    end
    return nil
end

-- 轻量 JSON 编码器（正确转义控制字符，保持 UTF-8 原样输出）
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
        if math.type and math.type(v) == "integer" then
            return tostring(v)
        end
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
        else
            local parts = {}
            for k, iv in next, v do
                parts[#parts + 1] = '"' .. json_escape(k) .. '":' .. json_encode(iv)
            end
            return "{" .. table.concat(parts, ",") .. "}"
        end
    end
    return '"' .. json_escape(tostring(v)) .. '"'
end

--------------------------------------------------------------------------------
-- 状态存储
--------------------------------------------------------------------------------
local state = {
    cfg = {
        farmMode = 0, -- 0=日常委托(银光闪闪Lv1), 1=日渡尘影(塑流圜影Ⅰ)
        dungeonKeyword = "银光闪闪",
        dungeonIdOverride = 0,
        enterMode = 0, -- 0=auto, 1=MultiCampaign, 2=CampaignCreate, 3=EnterEntrust
        excludeWorking = true,
        allowDuplicateSpecies = true,
        swapDelay = 0.35,
        enterWait = 0.80,
        castDelay = 0.15,
        exitWait = 1.00,
        stallLimit = 3,
    },
    running = false,
    phase = "IDLE",
    phaseDetail = "空闲",
    phaseTimer = 0.0,
    totalClock = 0.0,
    pollTimer = 0.0,
    inDungeon = false,
    inAbyss = false,
    abyssUnlocked = false,
    loadingDone = true,
    ctrlValid = false,

    -- 扫描与排班结果
    catalogMap = {},     -- petId -> entry
    catalogList = {},    -- sorted array
    workflow = {},       -- array of { slots={{petId,name,guid,guidStr,cur,target}...}, runs=N }
    summary = {
        catalogTotal = 0,
        doneCount = 0,
        todoCount = 0,
        missingCount = 0,
        totalBatches = 0,
        totalRuns = 0,
        totalPets = 0,
        idlePets = 0,
        workingPets = 0,
    },

    -- 副本检索结果
    dungeons = {},       -- array of { id, dungeonId, level, name, subName, source, kind, mode }
    resolvedDungeonId = 0,
    resolvedEntrustId = 0,
    resolvedDungeonName = "",
    resolvedDungeonKind = "",
    resolvedEnterMode = 1,
    dungeonDiag = "尚未搜索副本",

    -- 运行时循环状态
    runsCompleted = 0,
    castsConfirmed = 0,
    stallCount = 0,
    lastError = "",
    slotBase = 0,        -- 实机已确认 switchMyPlayerMainControl 为 0-based，仍保留自动校准兜底
    slotBaseCalibrated = false,

    activeBatch = nil,
    activeSlotIdx = 1,
    swapSubStep = "check", -- check -> wait_batch
    swapRetries = 0,
    swapWaitCb = false,
    swapCbDone = false,
    swapCbErr = nil,

    enterAttemptModeIdx = 1,
    enterModeList = {},
    enterRequestSent = false,
    enterLastErr = nil,
    enterSendOk = true,
    workingEnterMode = 0,

    castSubStep = "switch", -- switch -> wait_hero -> fire -> confirm -> after
    castRetries = 0,
    castBaseCool = -1.797667e9,
    castTargetSkillId = 0,
    castHeroGuid = 0,
    castConfirmedInRun = 0,
    castPreSwitchCtrl = nil,
    castPreSwitchEntityId = nil,
    castLastSwitchTime = -10.0,
    castSwitchAttempts = 0,
    castLastFireTime = -10.0,

    exitRequestSent = false,
    exitFallbackSent = false,
    exitPrimaryMethod = "",
    preRunCounts = {},   -- petId -> count

    -- 日渡尘影（深渊 - 塑流圜影Ⅰ）运行时状态
    abyssHeroGuids = {},
    abyssDashCount = 0,
    abyssLastDashTime = -10.0,
    abyssFallbackEnterSent = false,
    abyssFallbackClickSent = false,
    abyssRetryEnterSent = false,
    abyssActivateLogged = false,
    abyssTriggerGoneTime = nil,
    abyssPendingCheck = false,
    abyssRetrySent = false,
    abyssRetrySawReset = false,
    abyssRetryPrePos = nil,
    abyssLastPopupCloseTime = -10.0,
    abyssBuffClosedFor = nil,

    -- 单步模式（只执行一步，完成后回到 IDLE）
    singleStep = nil,    -- nil | "swap" | "enter" | "activate" | "cast" | "retry" | "exit"

    logs = {},
}

local function add_log(msg)
    local ts = pget(function() return CS.System.DateTime.Now:ToString("HH:mm:ss") end) or "--:--:--"
    local line = string.format("[%s] %s", ts, safe_str(msg))
    state.logs[#state.logs + 1] = line
    while #state.logs > MAX_LOGS do
        table.remove(state.logs, 1)
    end
end

local function set_phase(phase, detail)
    state.phase = phase
    state.phaseDetail = detail or phase
    state.phaseTimer = 0.0
    if phase == "ENTER" then
        state.enterRequestSent = false
        state.enterLastErr = nil
        state.enterSendOk = true
    elseif phase == "EXIT" or phase == "ABYSS_QUIT" then
        state.exitRequestSent = false
        state.exitFallbackSent = false
        state.exitPrimaryMethod = ""
    elseif phase == "ABYSS_ENTER" then
        state.enterRequestSent = false
        state.enterLastErr = nil
        state.enterSendOk = true
        state.abyssBuffClosedFor = nil
    elseif phase == "ABYSS_WAIT_READY" then
        state.abyssBuffClosedFor = nil
    elseif phase == "ABYSS_ACTIVATE" then
        state.abyssDashCount = 0
        state.abyssLastDashTime = -10.0
        state.abyssFallbackEnterSent = false
        state.abyssFallbackClickSent = false
        state.abyssRetryEnterSent = false
        state.abyssActivateLogged = false
        state.abyssTriggerGoneTime = nil
    elseif phase == "ABYSS_RETRY" then
        state.abyssRetrySent = false
    elseif phase == "ABYSS_WAIT_RETRY" then
        state.abyssRetrySawReset = false
        state.abyssBuffClosedFor = nil
    end
end

local function get_target_dungeon_id()
    if state.cfg.dungeonIdOverride and state.cfg.dungeonIdOverride > 0 then
        return math.floor(state.cfg.dungeonIdOverride)
    end
    return state.resolvedDungeonId or 0
end

--------------------------------------------------------------------------------
-- 游戏配置表只读提取器（基于 v4 验证的 _LineObj / keyToMethodsMap）
--------------------------------------------------------------------------------
local function extract_tpl_internals(tpl)
    if not tpl then return nil end
    local ok_mt, mt = pcall(getmetatable, tpl)
    if not ok_mt or type(mt) ~= "table" then return nil end
    local idx = rawget(mt, "__index")
    if type(idx) ~= "function" or not (debug and debug.getupvalue) then return nil end
    for i = 1, 10 do
        local ok, name, val = pcall(debug.getupvalue, idx, i)
        if not ok or name == nil then break end
        if name == "data" and type(val) == "table" then
            return val
        end
    end
    return nil
end

local function extract_col_names(cfg_obj)
    local cols = {}
    if type(cfg_obj) ~= "table" then return cols end
    local km = pget(function() return cfg_obj.keyToMethodsMap end)
    if type(km) == "table" then
        for k in next, km do cols[#cols + 1] = tostring(k) end
        table.sort(cols)
        return cols
    end
    local im = pget(function() return cfg_obj.indexMap end)
    if type(im) == "table" then
        for k in next, im do cols[#cols + 1] = tostring(k) end
        table.sort(cols)
        return cols
    end
    return cols
end

local function to_keys_list(cfg_obj, inst_data)
    local keys = {}
    if cfg_obj then
        local ks = pget(function() return cfg_obj:getKeys() end)
        if ks then
            if type(ks) == "table" then
                for _, v in next, ks do keys[#keys + 1] = v end
            else
                local len = pget(function() return ks.Count end) or pget(function() return ks.Length end) or 0
                for i = 0, len - 1 do
                    local v = pget(function() return ks[i] end)
                    if v ~= nil then keys[#keys + 1] = v end
                end
            end
        end
    end
    if #keys == 0 and type(inst_data) == "table" then
        pcall(function()
            for k in pairs(inst_data) do
                keys[#keys + 1] = k
                if #keys >= 20000 then break end
            end
        end)
    end
    return keys
end

local function read_line_obj(row, cols)
    local res = {}
    if row == nil then return res end
    for _, col in ipairs(cols) do
        local v = pget(function() return row[col] end)
        if v ~= nil then res[col] = v end
    end
    if next(res) == nil then
        pcall(function()
            for k, v in pairs(row) do res[tostring(k)] = v end
        end)
    end
    return res
end

local function get_tpl_row_map(getter_name, shell_name)
    local gtpl = gget("L_GameTpl")
    local tpl = (gtpl and type(gtpl[getter_name]) == "function") and pget(function() return gtpl[getter_name](gtpl) end) or nil
    if not tpl then return nil, {}, nil, {} end
    local internals = extract_tpl_internals(tpl)
    local cfg = internals and (internals.luaConfig or internals.config) or (shell_name and modget(shell_name)) or nil
    if type(cfg) == "string" and shell_name then cfg = modget(shell_name) or cfg end
    local inst_data = internals and internals.instance and internals.instance.data or nil
    local cols = extract_col_names(cfg)
    local keys = to_keys_list(cfg, inst_data)
    return tpl, cols, inst_data, keys
end

--------------------------------------------------------------------------------
-- 日渡尘影（深渊）轻量 C# 缓存访问器（严禁 GetTypes）
--------------------------------------------------------------------------------
local abyss_cache = {
    bfInst = nil,
    fi_abyssStore = nil,
    fi_allInteracts = nil,
    fi_curProxy = nil,
    modeNewer = nil,
}

local function ensure_bf_inst()
    if not abyss_cache.bfInst then
        abyss_cache.bfInst = pget(function()
            return CS.System.Enum.ToObject(typeof(CS.System.Reflection.BindingFlags), 52)
        end)
    end
    return abyss_cache.bfInst
end

local function get_abyss_mode_newer()
    if not abyss_cache.modeNewer then
        abyss_cache.modeNewer = pget(function() return CS.Protocal.Cs.AbyssModeType.AbyssModeNewer end)
    end
    return abyss_cache.modeNewer
end

local function get_abyss_mgr()
    return pget(function() return CS.Lens.Gameplay.Modules.Azur.AzurWorld.abyssMgr end)
end

local function get_abbys_store()
    local mgr = get_abyss_mgr()
    if not mgr then return nil end
    local bf = ensure_bf_inst()
    if not bf then return nil end
    if not abyss_cache.fi_abyssStore then
        abyss_cache.fi_abyssStore = pget(function() return mgr:GetType():GetField("m_abyssStore", bf) end)
    end
    if not abyss_cache.fi_abyssStore then return nil end
    return pget(function() return abyss_cache.fi_abyssStore:GetValue(mgr) end)
end

local function check_abyss_unlocked()
    local store = get_abbys_store()
    local mode = get_abyss_mode_newer()
    if not store or not mode then return false end
    local mUnl = pget(function() return store:CheckModeIsUnlock(mode) end)
    local lUnl = pget(function() return store:HasLevelUnlocked(ABYSS_TARGET_LEVEL_ID) end)
    return (mUnl == true) and (lUnl == true)
end

local function get_abyss_proxy_ready()
    local pc = pget(function() return CS.Lens.Gameplay.Modules.Azur.AzurWorld.proxyCenter end)
    local bf = ensure_bf_inst()
    if not pc or not bf then return true end
    if not abyss_cache.fi_curProxy then
        abyss_cache.fi_curProxy = pget(function() return pc:GetType():GetField("curProxy", bf) end)
    end
    if not abyss_cache.fi_curProxy then return true end
    local proxy = pget(function() return abyss_cache.fi_curProxy:GetValue(pc) end)
    if not proxy then return true end
    local started = pget(function() return proxy.started end)
    local prepared = pget(function() return proxy:ProxyPrepared() end)
    return (started == true) and (prepared == true)
end

local function get_player_pos_xyz()
    local pm = gget("L_PlayerManager")
    if not pm then return nil end
    local v = pget(function() return pm:getMainControlEntityPos() end)
    if v == nil then return nil end
    local x = tonumber((pget(function() return v.x end)))
    local y = tonumber((pget(function() return v.y end)))
    local z = tonumber((pget(function() return v.z end)))
    if x == nil or y == nil or z == nil then return nil end
    return { x = x, y = y, z = z }
end

local function obj_dist_xyz(a, b)
    if not a or not b then return nil end
    local dx = a.x - b.x
    local dy = a.y - b.y
    local dz = a.z - b.z
    return math.sqrt(dx * dx + dy * dy + dz * dz)
end

local function find_abyss_combat_trigger()
    local wim = pget(function() return CS.Lens.Gameplay.Modules.Azur.AzurWorld.InteractMgr end)
    local bf = ensure_bf_inst()
    if not wim or not bf then return nil end
    if not abyss_cache.fi_allInteracts then
        abyss_cache.fi_allInteracts = pget(function() return wim:GetType():GetField("m_AllWorldInteracts", bf) end)
    end
    if not abyss_cache.fi_allInteracts then return nil end
    local dict = pget(function() return abyss_cache.fi_allInteracts:GetValue(wim) end)
    if not dict then return nil end
    local cnt = tonumber((pget(function() return dict.Count end))) or 0
    if cnt <= 0 then return nil end
    local en = pget(function() return dict:GetEnumerator() end)
    if not en then return nil end
    local ppos = get_player_pos_xyz()
    local checked = 0
    while checked < 20 do
        checked = checked + 1
        local moved = pget(function() return en:MoveNext() end)
        if not moved then break end
        local cur = pget(function() return en.Current end)
        local obj = cur and pget(function() return cur.Value end) or nil
        if obj then
            local cid = tonumber((pget(function() return obj:GetConfigId() end)))
            local act = pget(function() return obj:GetAction() end)
            local actName = ""
            if act then
                local fn = pget(function() return act:GetType().FullName end)
                if fn then actName = tostring(fn) end
            end
            if cid == ABYSS_TRIGGER_CFG_ID
               or string.find(actName, "SetWorldObjComplete", 1, true)
               or string.find(actName, "AbbysAction", 1, true) then
                local sid = tonumber((pget(function() return obj:GetSID() end))) or 0
                local canT = pget(function() return obj.CanTrigger end) == true
                local wp = pget(function() return obj:GetWorldPosition() end)
                local dist = nil
                if wp and ppos then
                    local wx = tonumber((pget(function() return wp.x end)))
                    local wy = tonumber((pget(function() return wp.y end)))
                    local wz = tonumber((pget(function() return wp.z end)))
                    if wx and wy and wz then
                        dist = obj_dist_xyz(ppos, { x = wx, y = wy, z = wz })
                    end
                end
                return obj, sid, dist, canT, actName
            end
        end
    end
    return nil
end

--------------------------------------------------------------------------------
-- 场景与战斗状态检测
--------------------------------------------------------------------------------
local function query_scene_status()
    local aw = pget(function() return CS.Lens.Gameplay.Modules.Azur.AzurWorld end)
    local dmgr = aw and pget(function() return aw.DungeonMgr end) or nil
    local in_dungeon = false
    if dmgr then
        in_dungeon = pget(function() return dmgr:CheckIsDungeonScene() end) == true
    end
    local amgr = get_abyss_mgr()
    local in_abyss = false
    if amgr then
        in_abyss = pget(function() return amgr.isInAbyss end) == true
    end
    local loading_done = true
    local wsm = gget("C_WorldSceneManager")
    if wsm and pget(function() return wsm.IsLoadingComplete end) ~= nil then
        local r = pget(function() return wsm.IsLoadingComplete() end)
        if r ~= nil then loading_done = (r == true) end
    end
    local bw = pget(function() return CS.Lens.Gameplay.Modules.BigWorld end)
    local ctrl = bw and pget(function() return bw.EntityManager.ControllingHeroEntity end) or nil
    local ctrl_valid = (ctrl ~= nil) and (pget(function() return ctrl:IsValid() end) == true)
    state.inDungeon = in_dungeon
    state.inAbyss = in_abyss
    state.loadingDone = loading_done
    state.ctrlValid = ctrl_valid
    return in_dungeon, loading_done, ctrl_valid, ctrl, dmgr, in_abyss
end

--------------------------------------------------------------------------------
-- 读取奇波图鉴主动技能任务 + 奇波小屋库存 + 排班工作流
--------------------------------------------------------------------------------
local function read_task_chain_target(task_tpl, start_tid)
    local cur_tid = start_tid
    local target = DEFAULT_TARGET_COUNT
    local last_tid = start_tid
    local seen = {}
    for _ = 1, 20 do
        if not cur_tid or cur_tid == 0 or seen[cur_tid] then break end
        seen[cur_tid] = true
        last_tid = cur_tid
        local row = pget(function() return task_tpl:getTplById(cur_tid) end)
        if not row then break end
        local cond = pget(function() return row.taskcondition end)
        if cond then
            local c3 = pget(function() return cond[3] end)
            if type(c3) == "number" and c3 > 0 then
                target = c3
            end
        end
        local nxt = pget(function() return row.nextTaskId end)
        if not nxt or nxt == 0 then break end
        cur_tid = nxt
    end
    return target, last_tid
end

local function extract_name_from_taskname(txt)
    if type(txt) ~= "string" then return nil end
    local m = string.match(txt, "累计释放(.-)主动战斗技能")
    if m and m ~= "" then return m end
    return nil
end

local function build_workflow_from_list()
    local allow_dup = state.cfg.allowDuplicateSpecies
    local sim = {}
    local pool = {}

    for _, e in ipairs(state.catalogList) do
        if not e.isDone and e.remaining > 0 and #e.idleGuids > 0 then
            sim[e.petId] = e.remaining
            pool[#pool + 1] = e
        end
    end

    local batches = {}
    local total_runs = 0
    local total_batches = 0

    for _ = 1, 300 do
        local active = {}
        for _, e in ipairs(pool) do
            if (sim[e.petId] or 0) > 0 then
                active[#active + 1] = e
            end
        end
        if #active == 0 then break end

        table.sort(active, function(a, b)
            local ra, rb = sim[a.petId], sim[b.petId]
            if ra ~= rb then return ra > rb end
            return a.petId < b.petId
        end)

        local slots = {}
        local copies = {}
        local used_guid = {}

        local function push_slot(entry, guid)
            local gstr = tostring(guid)
            if used_guid[gstr] then return false end
            used_guid[gstr] = true
            slots[#slots + 1] = {
                petId = entry.petId,
                name = entry.name,
                guid = guid,
                guidStr = gstr,
                cur = entry.count,
                target = entry.target,
                simRem = sim[entry.petId],
            }
            copies[entry.petId] = (copies[entry.petId] or 0) + 1
            return true
        end

        if allow_dup then
            local lead = active[1]
            local max_take = math.min(3, #lead.idleGuids, sim[lead.petId])
            local taken = 0
            for i = 1, #lead.idleGuids do
                if taken >= max_take then break end
                if push_slot(lead, lead.idleGuids[i]) then taken = taken + 1 end
            end
            local lead_runs = math.max(1, math.ceil(sim[lead.petId] / math.max(1, taken)))

            -- 其余空槽优先匹配剩余所需轮数最接近 lead_runs 的物种
            local safety = 0
            while #slots < 3 and safety < 10 do
                safety = safety + 1
                local best = nil
                local best_diff = 1e9
                for _, cand in ipairs(active) do
                    local cused = copies[cand.petId] or 0
                    if cused < #cand.idleGuids and sim[cand.petId] > cused then
                        local diff = math.abs(sim[cand.petId] - lead_runs)
                        if diff < best_diff then
                            best_diff = diff
                            best = cand
                        end
                    end
                end
                if not best then break end
                local cused = copies[best.petId] or 0
                local can_add = math.min(3 - #slots, #best.idleGuids - cused, sim[best.petId] - cused)
                local added = 0
                for i = 1, #best.idleGuids do
                    if added >= can_add then break end
                    if push_slot(best, best.idleGuids[i]) then added = added + 1 end
                end
                if added == 0 then break end
            end
        else
            for i = 1, math.min(3, #active) do
                push_slot(active[i], active[i].idleGuids[1])
            end
        end

        if #slots == 0 then break end

        -- 计算本批持续轮数：直到任意物种达成 0（以便尽快切换满编空槽）
        local runs = 1e9
        for pid, cp in next, copies do
            local r = math.ceil((sim[pid] or 0) / math.max(1, cp))
            if r < 1 then r = 1 end
            if r < runs then runs = r end
        end
        if runs == 1e9 then runs = 1 end

        for pid, cp in next, copies do
            sim[pid] = math.max(0, (sim[pid] or 0) - runs * cp)
        end

        total_batches = total_batches + 1
        total_runs = total_runs + runs
        if #batches < MAX_PREVIEW_BATCHES then
            batches[#batches + 1] = {
                index = total_batches,
                slots = slots,
                runs = runs,
            }
        end
    end

    state.workflow = batches
    state.summary.totalBatches = total_batches
    state.summary.totalRuns = total_runs
end

-- 从 entry.tasks 中选取最新/最高进度的 13081 主动技能任务（避免多阶段哈希表遍历命中旧阶段）
local function pick_active_skill_task(entry, task_tpl)
    if type(entry) ~= "table" or type(entry.tasks) ~= "table" or not task_tpl then
        return nil, nil
    end
    local best_t, best_row = nil, nil
    local best_done = false
    local best_cnt = -1
    local best_tid = -1
    for _, t in next, entry.tasks do
        if type(t) == "table" and t.task_id then
            local row = pget(function() return task_tpl:getTplById(t.task_id) end)
            local cond = row and pget(function() return row.taskcondition end) or nil
            local c1 = cond and pget(function() return cond[1] end) or nil
            if c1 == ACTIVE_SKILL_COND_ID then
                local cnt = tonumber(t.count) or 0
                local tid = tonumber(t.task_id) or 0
                local next_tid = pget(function() return row.nextTaskId end) or 0
                local tgt = read_task_chain_target(task_tpl, t.task_id)
                local done = (cnt >= tgt) or (t.complete == true and next_tid == 0)
                local better = false
                if best_t == nil then
                    better = true
                elseif done ~= best_done then
                    better = done
                elseif cnt ~= best_cnt then
                    better = (cnt > best_cnt)
                elseif tid > best_tid then
                    better = true
                end
                if better then
                    best_t, best_row = t, row
                    best_done, best_cnt, best_tid = done, cnt, tid
                end
            end
        end
    end
    return best_t, best_row
end

function M.scan(quiet)
    local cstore = gget("L_CatalogStore")
    local pstore = gget("L_PetStore")
    local gtpl = gget("L_GameTpl")

    if not cstore or not cstore.data or type(cstore.data.petCatalog) ~= "table" then
        state.lastError = "图鉴数据 L_CatalogStore.data.petCatalog 不可用"
        if not quiet then add_log(state.lastError) end
        return false
    end
    if not pstore or type(pstore.getPetList) ~= "function" then
        state.lastError = "奇波数据 L_PetStore:getPetList 不可用"
        if not quiet then add_log(state.lastError) end
        return false
    end
    local task_tpl = gtpl and pget(function() return gtpl:getIconographyTaskTpl() end) or nil
    if not task_tpl then
        state.lastError = "IconographyTaskTpl 不可用"
        if not quiet then add_log(state.lastError) end
        return false
    end
    local pet_tpl = gtpl and pget(function() return gtpl:getPetTpl() end) or nil

    -- 1. 扫描奇波小屋库存
    local by_pid = {} -- petId -> { idle = {}, working = 0, name = "" }
    local total_pets, idle_pets, working_pets = 0, 0, 0
    local pet_list = pget(function() return pstore:getPetList() end)
    if type(pet_list) == "table" then
        for _, p in next, pet_list do
            if type(p) == "table" then
                local pid = pget(function() return p.petId end) or pget(function() return p.id end)
                local gid = pget(function() return p.guid end)
                if pid and gid then
                    total_pets = total_pets + 1
                    local rec = by_pid[pid]
                    if not rec then
                        rec = { idle = {}, working = 0, name = "" }
                        by_pid[pid] = rec
                    end
                    if rec.name == "" then
                        local pn = pget(function() return p.pet_name end)
                        if type(pn) == "string" and pn ~= "" then rec.name = pn end
                    end
                    local ws = pget(function() return p.work_status end)
                    local wb = pget(function() return p.work_build end)
                    local iw = (type(p.isWorking) == "function") and (pget(function() return p:isWorking() end) == true) or false
                    local busy = (ws ~= nil and ws ~= 0) or (wb ~= nil and wb ~= 0) or iw
                    if busy then
                        rec.working = rec.working + 1
                        working_pets = working_pets + 1
                        if not state.cfg.excludeWorking then
                            rec.idle[#rec.idle + 1] = gid
                        end
                    else
                        idle_pets = idle_pets + 1
                        rec.idle[#rec.idle + 1] = gid
                    end
                end
            end
        end
    end
    for _, rec in next, by_pid do
        table.sort(rec.idle, function(a, b) return tostring(a) < tostring(b) end)
    end

    -- 2. 扫描图鉴主动技能任务 (cond[1] == 13081)
    local map = {}
    local list = {}
    local done_cnt, todo_cnt, missing_cnt = 0, 0, 0

    for pid, entry in next, cstore.data.petCatalog do
        if type(entry) == "table" and type(entry.tasks) == "table" then
            local skill_task, skill_row = pick_active_skill_task(entry, task_tpl)
            if skill_task and skill_row then
                local cur_count = tonumber(skill_task.count) or 0
                local target_count = read_task_chain_target(task_tpl, skill_task.task_id)
                local next_tid = pget(function() return skill_row.nextTaskId end) or 0
                local is_done = (cur_count >= target_count) or (skill_task.complete == true and next_tid == 0)
                local remaining = is_done and 0 or math.max(0, target_count - cur_count)

                -- 物种名称解析
                local name = ""
                if pet_tpl then
                    local prow = pget(function() return pet_tpl:getTplById(pid) end)
                    if prow then
                        local nm = pget(function() return pet_tpl:getName(prow) end)
                        if type(nm) == "string" and nm ~= "" then name = nm end
                    end
                end
                local rec = by_pid[pid]
                if name == "" and rec and rec.name ~= "" then name = rec.name end
                if name == "" then
                    local tn = resolve_lang(pget(function() return skill_row.taskname end))
                    local extracted = extract_name_from_taskname(tn)
                    if extracted then name = extracted end
                end
                if name == "" then name = "Pet#" .. tostring(pid) end

                local idle_guids = rec and rec.idle or {}
                local working_n = rec and rec.working or 0

                if is_done then
                    done_cnt = done_cnt + 1
                else
                    if #idle_guids > 0 then
                        todo_cnt = todo_cnt + 1
                    else
                        missing_cnt = missing_cnt + 1
                    end
                end

                local item = {
                    petId = pid,
                    name = name,
                    taskId = skill_task.task_id,
                    count = cur_count,
                    target = target_count,
                    remaining = remaining,
                    isDone = is_done,
                    idleGuids = idle_guids,
                    idleCount = #idle_guids,
                    workingCount = working_n,
                }
                map[pid] = item
                list[#list + 1] = item
            end
        end
    end

    table.sort(list, function(a, b)
        if a.isDone ~= b.isDone then return not a.isDone end
        if (a.idleCount > 0) ~= (b.idleCount > 0) then return a.idleCount > 0 end
        if a.remaining ~= b.remaining then return a.remaining > b.remaining end
        return a.petId < b.petId
    end)

    state.catalogMap = map
    state.catalogList = list
    state.summary = {
        catalogTotal = #list,
        doneCount = done_cnt,
        todoCount = todo_cnt,
        missingCount = missing_cnt,
        totalBatches = 0,
        totalRuns = 0,
        totalPets = total_pets,
        idlePets = idle_pets,
        workingPets = working_pets,
    }
    build_workflow_from_list()
    state.abyssUnlocked = check_abyss_unlocked()
    state.lastError = ""
    if not quiet then
        add_log(string.format("扫描完成：图鉴%d只(满%d / 待刷%d / 缺闲置%d)，小屋%d只(闲置%d / 打工%d)，预计%d批 / %d轮",
            #list, done_cnt, todo_cnt, missing_cnt, total_pets, idle_pets, working_pets,
            state.summary.totalBatches, state.summary.totalRuns))
    end
    return true
end

-- 仅快速刷新指定几只奇波的实时图鉴计数（用于进退本核对）
local function refresh_pet_counts(pids)
    local cstore = gget("L_CatalogStore")
    local gtpl = gget("L_GameTpl")
    local task_tpl = gtpl and pget(function() return gtpl:getIconographyTaskTpl() end) or nil
    if not cstore or not cstore.data or not cstore.data.petCatalog or not task_tpl then return end
    local pc = cstore.data.petCatalog
    for _, pid in ipairs(pids) do
        local entry = pc[pid]
        local item = state.catalogMap[pid]
        if entry and entry.tasks and item then
            local t, row = pick_active_skill_task(entry, task_tpl)
            if t and row then
                item.count = tonumber(t.count) or 0
                item.taskId = t.task_id
                local next_tid = pget(function() return row.nextTaskId end) or 0
                item.isDone = (item.count >= item.target) or (t.complete == true and next_tid == 0)
                item.remaining = item.isDone and 0 or math.max(0, item.target - item.count)
            end
        end
    end
end

--------------------------------------------------------------------------------
-- 副本关键词检索（覆盖日常委托/素材本/经验本/多人本/主线委托）
--------------------------------------------------------------------------------
function M.search_dungeons(keyword, return_report)
    keyword = trim(keyword or state.cfg.dungeonKeyword or "银光闪闪")
    if keyword == "" then keyword = "银光闪闪" end

    local gtpl = gget("L_GameTpl")
    if not gtpl then
        state.dungeonDiag = "L_GameTpl 不可用"
        add_log(state.dungeonDiag)
        return false
    end

    local function build_group_name_map(getter_name, shell_name)
        local gmap = {}
        local tpl, cols, inst_data, keys = get_tpl_row_map(getter_name, shell_name)
        if not tpl then return gmap end
        for _, k in ipairs(keys) do
            local row = pget(function() return tpl:getTplById(k) end) or (inst_data and inst_data[k]) or nil
            if row then
                local rd = read_line_obj(row, cols)
                local nm = resolve_lang(rd.name) or resolve_lang(rd.groupName) or resolve_lang(rd.title) or ""
                if nm ~= "" then gmap[k] = nm end
            end
        end
        return gmap
    end

    local multi_groups = build_group_name_map("getMultiDungeonGroupTpl", "multi_dungeon_group_shell")
    local mat_types = build_group_name_map("getDungeonMaterialTypeTpl", "dungeon_material_type_shell")
    local entrust_groups = build_group_name_map("getDungeonEntrustGroupTpl", "dungeon_entrust_group_shell")

    local sources = {
        { getter = "getMultiDungeonTpl", shell = "multi_dungeon_shell", kind = "multi", mode = 1, gmap = multi_groups },
        { getter = "getDungeonMaterialTpl", shell = "dungeon_material_shell", kind = "material", mode = 1, gmap = mat_types },
        { getter = "getDungeonExpTpl", shell = "dungeon_exp_shell", kind = "exp", mode = 1, gmap = nil },
        { getter = "getDungeonTpl", shell = "dungeon_shell", kind = "dungeon", mode = 2, gmap = nil },
        { getter = "getDungeonEntrustTpl", shell = "dungeon_entrust_shell", kind = "entrust", mode = 3, gmap = entrust_groups },
    }

    local matches = {}
    local diag_lines = {
        "KiboSkillAuto Dungeon Scan Report",
        "Keyword: " .. keyword,
        "Time: " .. tostring(pget(function() return CS.System.DateTime.Now:ToString("yyyy-MM-dd HH:mm:ss") end) or ""),
        "",
    }

    for _, src in ipairs(sources) do
        local tpl, cols, inst_data, keys = get_tpl_row_map(src.getter, src.shell)
        diag_lines[#diag_lines + 1] = string.format("== Source: %s (keys=%d, cols=%s) ==", src.getter, #keys, table.concat(cols, ","))
        if tpl then
            local src_hits = 0
            local sample_names = {}
            for _, k in ipairs(keys) do
                local row = pget(function() return tpl:getTplById(k) end) or (inst_data and inst_data[k]) or nil
                if row then
                    local rd = read_line_obj(row, cols)
                    local name = resolve_lang(rd.name) or resolve_lang(rd.dungeonName) or resolve_lang(rd.title) or ""
                    local sub = resolve_lang(rd.subName) or resolve_lang(rd.subTitle) or ""
                    local gid = rd.groupId or rd.dungeonGroupId or rd.group or rd.type or rd.materialType
                    local gname = (src.gmap and gid and src.gmap[gid]) or ""
                    local combined = name .. " " .. sub .. " " .. gname
                    if #sample_names < 5 and name ~= "" then
                        sample_names[#sample_names + 1] = string.format("%s:%s", tostring(k), name)
                    end

                    local hit = string.find(combined, keyword, 1, true) ~= nil
                    if not hit then
                        for _, v in next, rd do
                            local s = resolve_lang(v)
                            if s and string.find(s, keyword, 1, true) then
                                hit = true
                                if name == "" then name = s end
                                break
                            end
                        end
                    end

                    if hit then
                        src_hits = src_hits + 1
                        local did = tonumber(rd.dungeonId or rd.dungeon_id or rd.campaignId or k) or 0
                        local lv = tonumber(rd.level or rd.recommendLevel or rd.diff or rd.difficulty or rd.sortId or 0) or 0
                        local disp_name = (name ~= "" and name or gname)
                        if sub ~= "" then disp_name = disp_name .. " " .. sub end
                        if gname ~= "" and name ~= "" and not string.find(name, gname, 1, true) then
                            disp_name = gname .. " - " .. disp_name
                        end
                        matches[#matches + 1] = {
                            id = tonumber(k) or 0,
                            dungeonId = did > 0 and did or (tonumber(k) or 0),
                            level = lv,
                            name = safe_str(disp_name),
                            source = src.getter,
                            kind = src.kind,
                            mode = src.mode,
                        }
                        diag_lines[#diag_lines + 1] = string.format("  HIT id=%s dungeonId=%s lv=%s name=%s kind=%s",
                            tostring(k), tostring(did), tostring(lv), safe_str(disp_name), src.kind)
                    end
                end
            end
            diag_lines[#diag_lines + 1] = string.format("  hits=%d samples=[%s]", src_hits, table.concat(sample_names, ", "))
        end
    end

    table.sort(matches, function(a, b)
        local la = (a.level > 0) and a.level or 9999
        local lb = (b.level > 0) and b.level or 9999
        if la ~= lb then return la < lb end
        return a.id < b.id
    end)

    state.dungeons = matches
    if #matches > 0 then
        local best = matches[1]
        state.resolvedDungeonId = best.dungeonId
        state.resolvedEntrustId = best.id
        state.resolvedDungeonName = best.name
        state.resolvedDungeonKind = best.kind
        state.resolvedEnterMode = best.mode
        state.dungeonDiag = string.format("命中 %d 条，已选中: id=%d dungeonId=%d lv=%d [%s] %s",
            #matches, best.id, best.dungeonId, best.level, best.kind, best.name)
        add_log(state.dungeonDiag)
    else
        state.resolvedDungeonId = 0
        state.resolvedEntrustId = 0
        state.resolvedDungeonName = ""
        state.resolvedDungeonKind = ""
        state.dungeonDiag = string.format("未在配置表中搜到「%s」，请查看 dungeon_scan.txt 或手动填 dungeonId", keyword)
        add_log(state.dungeonDiag)
    end

    if return_report then
        add_log("已生成副本检索报告（dungeon_scan.txt）")
        return table.concat(diag_lines, "\n") .. "\n"
    end
    return #matches > 0
end

--------------------------------------------------------------------------------
-- 编队换宠 / 副本进出 / 切人放技能
--------------------------------------------------------------------------------
local function get_formation_ctx()
    local fmgr = gget("L_FormationManager")
    if not fmgr then return nil, nil, nil end
    local fType = pget(function() return fmgr:getCurFormationType() end) or 1
    local fIdx = pget(function() return fmgr:getUsingTeamIndex(fType) end) or 1
    return fmgr, fType, fIdx
end

local function find_pet_slot(fmgr, fType, fIdx, guid)
    local target = tostring(guid)
    for s = 1, 3 do
        local g = pget(function() return fmgr:getFormationPosPetGuid(fType, fIdx, s) end)
        if g and g ~= 0 and tostring(g) == target then
            return s
        end
    end
    return nil
end

local function read_cool_time(sk)
    if not sk then return nil end
    local cd = pget(function() return sk.coolDown end)
    if not cd then return nil end
    local ct = pget(function() return cd.coolTime end)
    if not ct then return nil end
    local f = pget(function() return ct:ToFloat() end)
    if type(f) == "number" then return f end
    return nil
end

local function build_enter_mode_list()
    local m = state.cfg.enterMode or 0
    if m == 1 then return {1} end
    if m == 2 then return {2} end
    if m == 3 then return {3} end
    -- auto mode: 优先已锁定有效模式；日常/素材本直接走 MultiCampaign (1) 避免拒包弹窗
    local list = {}
    local seen = {}
    local function push(cand)
        if not seen[cand] then
            seen[cand] = true
            list[#list + 1] = cand
        end
    end
    if state.workingEnterMode and state.workingEnterMode > 0 then
        push(state.workingEnterMode)
    end
    local order = (state.resolvedDungeonKind == "entrust") and {2, 1, 3} or {1, 2, 3}
    for _, cand in ipairs(order) do
        push(cand)
    end
    return list
end

local function make_enter_cb(tag)
    return function(sData, sError)
        pcall(function()
            if type(sError) == "number" and sError ~= 0 then
                state.enterLastErr = sError
                add_log(string.format("进本回包[%s]: err=%s", tag, tostring(sError)))
            else
                add_log(string.format("进本回包[%s]: ok", tag))
            end
        end)
    end
end

local function send_proto_try_fields(lnet, msg_id, label, field_tables, cb)
    local last_err = nil
    for _, item in ipairs(field_tables) do
        local k, v = next(item)
        local ok, err = pcall(function()
            lnet:sendMessage(msg_id, item, cb)
        end)
        if ok then
            add_log(string.format("已发包[%s]: %s=%s", label, tostring(k), tostring(v)))
            return true, k
        end
        last_err = err
    end
    add_log(string.format("发包失败[%s]: %s", label, tostring(last_err)))
    return false, nil
end

local function send_enter_dungeon(mode, target_id)
    local lnet = gget("L_Net")
    local mgc = gget("MsgGenCode")
    if mode == 1 then
        local ms = gget("L_MultiDungeonStore")
        if ms and type(ms.req_CSProtoMultiCampaignCreate) == "function" then
            local cb = make_enter_cb("MultiCampaign#" .. tostring(target_id))
            local ok, err = pcall(function() ms:req_CSProtoMultiCampaignCreate(target_id, cb) end)
            add_log(string.format("尝试进本[MultiCampaign id=%d]: %s", target_id, ok and "已发包" or tostring(err)))
            return ok
        end
        add_log("L_MultiDungeonStore:req_CSProtoMultiCampaignCreate 不可用")
        return false
    elseif mode == 2 then
        if lnet and mgc and mgc.CSProtoEnterEntrust then
            local eid = (state.cfg.dungeonIdOverride and state.cfg.dungeonIdOverride > 0)
                and target_id
                or ((state.resolvedEntrustId and state.resolvedEntrustId > 0) and state.resolvedEntrustId or target_id)
            local cb = make_enter_cb("EnterEntrust#" .. tostring(eid))
            local ok = send_proto_try_fields(lnet, mgc.CSProtoEnterEntrust,
                "EnterEntrust#" .. tostring(eid),
                { { entrust_id = eid }, { entrustId = eid } }, cb)
            return ok
        end
        add_log("MsgGenCode.CSProtoEnterEntrust 不可用")
        return false
    elseif mode == 3 then
        local aw = pget(function() return CS.Lens.Gameplay.Modules.Azur.AzurWorld end)
        local dmgr = aw and pget(function() return aw.DungeonMgr end) or nil
        if dmgr and pget(function() return dmgr.CreateDungeon end) ~= nil then
            local ok, err = pcall(function() dmgr:CreateDungeon(target_id, 1, nil) end)
            if ok then
                add_log(string.format("尝试进本[CreateDungeon id=%d]: 已调用", target_id))
                return true
            end
            add_log("CreateDungeon 调用失败: " .. tostring(err))
        end
        if lnet and mgc and mgc.CSProtoCampaignCreate then
            local did = target_id
            local cb = make_enter_cb("CampaignCreate#" .. tostring(did))
            local ok = send_proto_try_fields(lnet, mgc.CSProtoCampaignCreate,
                "CampaignCreate#" .. tostring(did),
                { { group_id = did, difficulty = 1 }, { groupId = did, difficulty = 1 } }, cb)
            return ok
        end
        add_log("CreateDungeon 与 CSProtoCampaignCreate 均不可用")
        return false
    end
    return false
end

local function send_exit_dungeon(fallback)
    local aw = pget(function() return CS.Lens.Gameplay.Modules.Azur.AzurWorld end)
    local dmgr = aw and pget(function() return aw.DungeonMgr end) or nil
    local ms = gget("L_MultiDungeonStore")
    local use_multi_quit = (state.workingEnterMode == 1)
        or (state.resolvedEnterMode == 1)
        or (state.resolvedDungeonKind == "material")
        or (state.resolvedDungeonKind == "multi")

    if not fallback then
        if use_multi_quit and ms and type(ms.req_CSProtoMultiCampaignQuit) == "function" then
            local ok = pcall(function() ms:req_CSProtoMultiCampaignQuit(function() end) end)
            if ok then
                state.exitPrimaryMethod = "multi_quit"
                add_log("已请求退本: req_CSProtoMultiCampaignQuit()")
                return true
            end
        end
        if dmgr and pget(function() return dmgr.ReqExitDungeon end) ~= nil then
            local ok, err = pcall(function() dmgr:ReqExitDungeon(nil) end)
            if ok then
                state.exitPrimaryMethod = "req_exit"
                add_log("已请求退本: DungeonMgr:ReqExitDungeon(nil)")
                return true
            end
            add_log("ReqExitDungeon 失败: " .. tostring(err))
        end
        if dmgr and pget(function() return dmgr.ExitDungeon end) ~= nil then
            local ok, err = pcall(function() dmgr:ExitDungeon(false) end)
            if ok then
                state.exitPrimaryMethod = "exit_dungeon"
                add_log("已请求退本: DungeonMgr:ExitDungeon(false)")
                return true
            end
            add_log("ExitDungeon 失败: " .. tostring(err))
        end
        if ms and type(ms.req_CSProtoMultiCampaignQuit) == "function" then
            local ok = pcall(function() ms:req_CSProtoMultiCampaignQuit(function() end) end)
            if ok then
                state.exitPrimaryMethod = "multi_quit"
                add_log("已请求退本: req_CSProtoMultiCampaignQuit()")
                return true
            end
        end
        return false
    end

    -- 兜底退本（跳过主路径已发过的请求）
    local ok_any = false
    if state.exitPrimaryMethod ~= "req_exit" and dmgr and pget(function() return dmgr.ReqExitDungeon end) ~= nil then
        local ok = pcall(function() dmgr:ReqExitDungeon(nil) end)
        if ok then ok_any = true; add_log("兜底退本: DungeonMgr:ReqExitDungeon(nil)") end
    end
    if state.exitPrimaryMethod ~= "exit_dungeon" and dmgr and pget(function() return dmgr.ExitDungeon end) ~= nil then
        local ok = pcall(function() dmgr:ExitDungeon(false) end)
        if ok then ok_any = true; add_log("兜底退本: DungeonMgr:ExitDungeon(false)") end
    end
    if state.exitPrimaryMethod ~= "multi_quit" and ms and type(ms.req_CSProtoMultiCampaignQuit) == "function" then
        local ok = pcall(function() ms:req_CSProtoMultiCampaignQuit(function() end) end)
        if ok then ok_any = true; add_log("兜底退本: req_CSProtoMultiCampaignQuit()") end
    end
    return ok_any
end

local function snapshot_batch_counts()
    state.preRunCounts = {}
    if not state.activeBatch then return end
    local seen = {}
    local pids = {}
    for _, sl in ipairs(state.activeBatch.slots) do
        if not seen[sl.petId] then
            seen[sl.petId] = true
            pids[#pids + 1] = sl.petId
        end
    end
    refresh_pet_counts(pids)
    for _, pid in ipairs(pids) do
        local it = state.catalogMap[pid]
        state.preRunCounts[pid] = it and it.count or 0
    end
end

local function prepare_next_batch()
    M.scan(true)
    if #state.workflow == 0 then
        return false
    end
    state.activeBatch = state.workflow[1]
    state.activeSlotIdx = 1
    state.swapSubStep = "check"
    state.swapRetries = 0
    local parts = {}
    for i, sl in ipairs(state.activeBatch.slots) do
        parts[#parts + 1] = string.format("%d:%s(%d/%d)", i, sl.name, sl.cur, sl.target)
    end
    add_log("切换工作流批次：" .. table.concat(parts, " | ") .. string.format(" [预计%d轮]", state.activeBatch.runs))
    return true
end

local function finish_single_step(msg)
    state.singleStep = nil
    state.running = false
    set_phase("IDLE", msg or "单步完成")
    add_log(msg or "单步完成")
end

--------------------------------------------------------------------------------
-- 状态机单帧驱动
--------------------------------------------------------------------------------
local function step_swap(dt)
    local batch = state.activeBatch
    if not batch or not batch.slots or #batch.slots == 0 then
        if state.singleStep == "swap" then return finish_single_step("无可用排班批次") end
        if not prepare_next_batch() then
            M.stop("全部可刷奇波已完成！")
        end
        return
    end

    local fmgr, fType, fIdx = get_formation_ctx()
    if not fmgr then
        state.lastError = "L_FormationManager 不可用"
        M.stop(state.lastError)
        return
    end

    local can_chg = pget(function() return fmgr:checkCanChangeFormation() end)
    if can_chg == false then
        M.stop("当前状态不可更换编队（可能在飞行/滑翔或受限状态）")
        return
    end

    local pos_data = pget(function() return fmgr:getFormationPosData(fType, fIdx) end)
    if type(pos_data) ~= "table" or #pos_data == 0 then
        M.stop("无法读取当前编队角色槽位 getFormationPosData")
        return
    end

    local slot_count = math.min(#batch.slots, #pos_data)
    local function all_matched()
        for i = 1, slot_count do
            if pos_data[i] and pos_data[i] ~= 0 then
                local cur = pget(function() return fmgr:getFormationPosPetGuid(fType, fIdx, i) end)
                if not cur or cur == 0 or tostring(cur) ~= tostring(batch.slots[i].guid) then
                    return false
                end
            end
        end
        return true
    end

    if state.swapSubStep == "check" then
        if all_matched() then
            if state.singleStep == "swap" then
                return finish_single_step("单步换宠完成（队列奇波已就位）")
            end
            snapshot_batch_counts()
            state.enterAttemptModeIdx = 1
            state.enterModeList = build_enter_mode_list()
            set_phase("ENTER", "准备进入副本")
            return
        end

        local assigned = {}
        for i = 1, slot_count do
            if pos_data[i] and pos_data[i] ~= 0 then
                assigned[tostring(batch.slots[i].guid)] = true
            end
        end

        local wearPets = {}
        for i = 1, #pos_data do
            local h = pos_data[i]
            local pguid = 0
            if i <= slot_count and h and h ~= 0 then
                pguid = batch.slots[i].guid
            else
                local curp = pget(function() return fmgr:getFormationPosPetGuid(fType, fIdx, i) end) or 0
                if curp ~= 0 and assigned[tostring(curp)] then
                    curp = 0
                end
                pguid = curp
            end
            wearPets[i] = { hero_guid = h, pet_guid = pguid }
        end

        state.swapCbDone = false
        local ok, err = pcall(function()
            fmgr:req_quickChangeGroup(fType, fIdx, wearPets, function() state.swapCbDone = true end)
        end)
        if not ok then
            add_log("批量换宠调用失败: " .. tostring(err))
            state.swapRetries = state.swapRetries + 1
            if state.swapRetries >= 3 then
                M.stop("批量换宠调用失败次数过多")
            end
            return
        end
        state.swapSubStep = "wait_batch"
        state.phaseTimer = 0.0
    elseif state.swapSubStep == "wait_batch" then
        if all_matched() and state.phaseTimer >= state.cfg.swapDelay then
            local parts = {}
            for i = 1, slot_count do
                parts[#parts + 1] = string.format("%d:%s", i, batch.slots[i].name)
            end
            add_log("批量换宠完成：" .. table.concat(parts, " | "))
            state.swapRetries = 0
            state.swapSubStep = "check"
            state.phaseTimer = 0.0
            if state.singleStep == "swap" then
                return finish_single_step("单步换宠完成")
            end
            snapshot_batch_counts()
            state.enterAttemptModeIdx = 1
            state.enterModeList = build_enter_mode_list()
            set_phase("ENTER", "准备进入副本")
        elseif state.phaseTimer >= 3.5 then
            state.swapRetries = state.swapRetries + 1
            if state.swapRetries >= 3 then
                local dbg_parts = {}
                for i = 1, slot_count do
                    local cur = pget(function() return fmgr:getFormationPosPetGuid(fType, fIdx, i) end)
                    dbg_parts[#dbg_parts + 1] = string.format("槽%d(期望=%s 实际=%s)",
                        i, tostring(batch.slots[i].guid), tostring(cur))
                end
                add_log("批量换宠超时：" .. table.concat(dbg_parts, ", "))
                M.stop("批量换宠超时，请确认是否处于可换队状态")
            else
                state.swapSubStep = "check"
                state.phaseTimer = 0.0
            end
        end
    end
end

local function step_enter(in_dungeon, loading_done, ctrl_valid)
    local target_id = get_target_dungeon_id()
    if target_id <= 0 then
        M.stop("未指定有效 dungeonId，请先搜索或手动填写")
        return
    end
    if in_dungeon then
        if state.resolvedEnterMode and state.resolvedEnterMode > 0 and state.workingEnterMode ~= state.resolvedEnterMode then
            state.workingEnterMode = state.resolvedEnterMode
            add_log("已锁定有效进本模式: " .. tostring(state.workingEnterMode))
        end
        set_phase("WAIT_IN_DUNGEON", "已进入副本，等待加载就绪")
        return
    end
    if not state.enterRequestSent then
        local mode = state.enterModeList[state.enterAttemptModeIdx] or 1
        state.resolvedEnterMode = mode
        state.enterRequestSent = true
        state.enterLastErr = nil
        state.phaseTimer = 0.0
        state.enterSendOk = send_enter_dungeon(mode, target_id)
        return
    end
    if (not state.enterSendOk and state.phaseTimer >= 0.4)
       or (state.enterLastErr ~= nil and state.phaseTimer >= 0.6)
       or (state.phaseTimer >= 5.0) then
        if state.enterAttemptModeIdx < #state.enterModeList then
            state.enterAttemptModeIdx = state.enterAttemptModeIdx + 1
            local next_mode = state.enterModeList[state.enterAttemptModeIdx]
            add_log(string.format("进本未响应，自动切换尝试模式 %d", next_mode))
            state.enterRequestSent = false
            state.enterLastErr = nil
            state.phaseTimer = 0.0
        else
            if state.singleStep == "enter" then
                return finish_single_step("单步进本超时：请查看 dungeon_scan.txt 或切换进本模式/dungeonId")
            end
            M.stop("进本超时：请先用「单步测试」确认进本模式与 dungeonId")
        end
    end
end

local function step_wait_in_dungeon(in_dungeon, loading_done, ctrl_valid)
    if in_dungeon and loading_done and ctrl_valid then
        if state.phaseTimer >= state.cfg.enterWait then
            if state.singleStep == "enter" then
                return finish_single_step("单步进本成功！")
            end
            state.activeSlotIdx = 1
            state.castSubStep = "switch"
            state.castRetries = 0
            state.castConfirmedInRun = 0
            set_phase("CAST", "释放 3 只奇波主动技能")
        end
    elseif state.phaseTimer >= 25.0 then
        M.stop("等待副本加载超时")
    end
end

local function resolve_abyss_hero_guids()
    local heroes = {}
    local fmgr = gget("L_FormationManager")
    if fmgr then
        local fIdx = pget(function() return fmgr:getUsingTeamIndex(1) end) or 1
        local pos_data = pget(function() return fmgr:getFormationPosData(1, fIdx) end)
        if type(pos_data) == "table" then
            for i = 1, 3 do
                local hg = pos_data[i]
                if hg and hg ~= 0 then
                    heroes[#heroes + 1] = hg
                end
            end
        end
    end
    if #heroes == 0 then
        local store = get_abbys_store()
        local mode = get_abyss_mode_newer()
        if store and mode then
            local snap = pget(function() return store:GetDungeonFormationSnapshot(mode, ABYSS_TARGET_LEVEL_ID) end)
            local ch = (snap and (tonumber((pget(function() return snap.Count end))) or 0) > 0)
                and pget(function() return snap[0] end) or nil
            if not ch then
                local lvData = pget(function() return store.AbbysLevelData end)
                local info = lvData and pget(function() return lvData:GetSingleLevelInfo(mode, ABYSS_TARGET_LEVEL_ID) end) or nil
                ch = info and pget(function() return info:GetChallengeDataByIndex(0) end) or nil
            end
            if ch then
                for i = 0, 2 do
                    local sl = pget(function() return ch:GetTeamSlotData(i) end)
                    local hg = sl and pget(function() return sl.heroGuid end) or nil
                    if hg and hg ~= 0 then
                        heroes[#heroes + 1] = hg
                    end
                end
            end
        end
    end
    state.abyssHeroGuids = heroes
    return heroes
end

local function send_enter_abyss(batch)
    local store = get_abbys_store()
    local mode = get_abyss_mode_newer()
    if not store or not mode then
        add_log("AbbysStore 不可用，无法进入日渡尘影")
        return false
    end
    if not batch or not batch.slots or #batch.slots == 0 then
        add_log("无可用排班批次，无法进入日渡尘影")
        return false
    end
    local heroes = resolve_abyss_hero_guids()
    if #heroes == 0 then
        add_log("未读取到可用角色 GUID，请确认队伍内有角色")
        return false
    end

    local slot_count = math.min(#heroes, #batch.slots)
    local req = nil
    local ok_build, err_build = pcall(function()
        req = CS.Protocal.Cs.CSAbyssChallenge()
        req.mode = mode
        req.abyssLevel = ABYSS_TARGET_LEVEL_ID
        local list = req.challengeLists
        local node = CS.Protocal.Cs.AbyssChallengeNode()
        node.dungeonId = ABYSS_TARGET_DUNGEON_ID
        node.control = heroes[1]
        node.buffId = 0
        for i = 1, slot_count do
            local u = CS.Protocal.Cs.AbyssHeroUnit()
            u.index = i - 1
            local wp = CS.Protocal.Cs.CSWearPet()
            wp.heroGuid = heroes[i]
            wp.petGuid = batch.slots[i].guid
            u.hero = wp
            node.heros:Add(u)
        end
        list:Add(node)
    end)
    if not ok_build or not req then
        add_log("构建日渡尘影请求失败: " .. tostring(err_build))
        return false
    end

    pcall(function() store:SetCurrentLevelInfo(mode, ABYSS_TARGET_LEVEL_ID) end)

    local sent_via = nil
    local ok_req, err_req = pcall(function()
        store:ReqBattleStart(mode, ABYSS_TARGET_LEVEL_ID, req.challengeLists, nil, 0)
    end)
    if ok_req then
        sent_via = "ReqBattleStart"
    else
        add_log("ReqBattleStart 失败，尝试兜底发包: " .. tostring(err_req))
        local ok_net, err_net = pcall(function()
            local pid = CS.Protocal.ProtoID.CSProtoIDType.CSProtoAbyssChallenge
            local ch = CS.Lens.Framework.Managers.NetChannel.Main
            CS.Azur.Gameplay.Core.Net.NetManager.SendMessage(pid, req, nil, false, ch)
        end)
        if ok_net then
            sent_via = "NetManager.SendMessage"
        else
            add_log("进入日渡尘影失败: " .. tostring(err_net))
            return false
        end
    end
    local names = {}
    for i = 1, slot_count do
        names[#names + 1] = string.format("%d:%s", i, batch.slots[i].name)
    end
    add_log(string.format("已请求进入日渡尘影（塑流圜影Ⅰ, %s）：%s", sent_via, table.concat(names, " | ")))
    return true
end

local function send_retry_abyss()
    local store = get_abbys_store()
    if store then
        local ok, err = pcall(function() store:ReqAbyssChallengeRetry(nil) end)
        if ok then
            add_log("已请求深渊一键重新挑战: ReqAbyssChallengeRetry()")
            return true
        end
        add_log("ReqAbyssChallengeRetry 失败，尝试兜底发包: " .. tostring(err))
    end
    local ok2, err2 = pcall(function()
        local pid = CS.Protocal.ProtoID.CSProtoIDType.CSProtoAbyssChallengeRetry
        local msg = CS.Protocal.Cs.CSAbyssChallengeRetry()
        local ch = CS.Lens.Framework.Managers.NetChannel.Main
        CS.Azur.Gameplay.Core.Net.NetManager.SendMessage(pid, msg, nil, false, ch)
    end)
    if ok2 then
        add_log("已兜底发包: CSProtoAbyssChallengeRetry")
        return true
    end
    add_log("兜底重试发包失败: " .. tostring(err2))
    return false
end

local function send_quit_abyss(fallback)
    if not fallback then
        local store = get_abbys_store()
        if store then
            pcall(function() store:PrepareAbyssQuitUIRestoreData(false, false) end)
            local ok, err = pcall(function() store:ReqAbyssChallengeQuit(nil) end)
            if ok then
                add_log("已请求退出深渊: ReqAbyssChallengeQuit()")
                return true
            end
            add_log("ReqAbyssChallengeQuit 调用失败: " .. tostring(err))
        end
    end
    local ok2, err2 = pcall(function()
        local pid = CS.Protocal.ProtoID.CSProtoIDType.CSProtoAbyssChallengeQuit
        local msg = CS.Protocal.Cs.CSAbyssChallengeQuit()
        local ch = CS.Lens.Framework.Managers.NetChannel.Main
        CS.Azur.Gameplay.Core.Net.NetManager.SendMessage(pid, msg, nil, false, ch)
    end)
    if ok2 then
        add_log("已兜底发包退出深渊: CSProtoAbyssChallengeQuit")
        return true
    end
    add_log("兜底退出深渊失败: " .. tostring(err2))
    return false
end

local function evaluate_batch_progress(update_pre_counts)
    local pids = {}
    local seen = {}
    if state.activeBatch and state.activeBatch.slots then
        for _, sl in ipairs(state.activeBatch.slots) do
            if not seen[sl.petId] then
                seen[sl.petId] = true
                pids[#pids + 1] = sl.petId
            end
        end
    end
    refresh_pet_counts(pids)

    local gained = 0
    local any_done = false
    for _, pid in ipairs(pids) do
        local it = state.catalogMap[pid]
        if it then
            local before = state.preRunCounts[pid] or it.count
            if it.count > before then gained = gained + (it.count - before) end
            if it.isDone then any_done = true end
            if update_pre_counts then
                state.preRunCounts[pid] = it.count
            end
        end
    end
    if update_pre_counts and state.activeBatch and state.activeBatch.slots then
        for _, sl in ipairs(state.activeBatch.slots) do
            local it = state.catalogMap[sl.petId]
            if it then sl.cur = it.count end
        end
    end
    return gained, any_done
end

local dismiss_abyss_buff_popup

local function get_live_ctrl_identity(ctrl_handle, fmgr, fType)
    local live_eid = nil
    if ctrl_handle then
        live_eid = pget(function() return ctrl_handle.entity.data.entityId end)
        if live_eid == nil then
            live_eid = pget(function() return ctrl_handle.entityId end)
        end
        if live_eid == nil then
            live_eid = pget(function() return ctrl_handle.entity.data.UUID end)
        end
    end

    local live_guid = nil
    local pmgr = gget("L_PlayerManager")
    if pmgr and type(pmgr.getAllHeroCsEntity) == "function" then
        local all_heroes = pget(function() return pmgr:getAllHeroCsEntity() end)
        if type(all_heroes) == "table" then
            if live_eid ~= nil then
                local eid_str = tostring(live_eid)
                for hg, ent in pairs(all_heroes) do
                    local heid = pget(function() return ent.entity.data.entityId end)
                        or pget(function() return ent.data.entityId end)
                        or pget(function() return ent.entityId end)
                    if heid ~= nil and tostring(heid) == eid_str then
                        live_guid = hg
                        break
                    end
                end
            end
            if live_guid == nil then
                for hg, ent in pairs(all_heroes) do
                    local is_c = pget(function() return ent.isCtrl end)
                    if is_c == true then
                        live_guid = hg
                        if live_eid == nil then
                            live_eid = pget(function() return ent.entity.data.entityId end)
                                or pget(function() return ent.data.entityId end)
                                or pget(function() return ent.entityId end)
                        end
                        break
                    end
                end
            end
        end
    end

    if live_guid == nil and not state.inAbyss and fmgr then
        live_guid = pget(function() return fmgr:getControl(fType) end)
    end
    return live_guid, live_eid
end

local function hero_guid_matches(cur_ctrl, target_guid)
    if cur_ctrl == nil or target_guid == nil or target_guid == 0 then return false end
    local cur_s = tostring(cur_ctrl)
    if cur_s == tostring(target_guid) then return true end
    if state.inAbyss or state.cfg.farmMode == 1 then
        local store = get_abbys_store()
        if store then
            local snap_hg = pget(function() return store:GetDungeonSnapshotHeroGuid(target_guid) end)
            if snap_hg ~= nil and snap_hg ~= 0 and tostring(snap_hg) == cur_s then
                return true
            end
        end
    end
    return false
end

local function step_cast(in_dungeon, loading_done, ctrl_valid, ctrl_handle)
    if not in_dungeon and state.singleStep ~= "cast" then
        M.stop("释放技能时意外离开副本")
        return
    end
    local fmgr, fType, fIdx = get_formation_ctx()
    local pmgr = gget("L_PlayerManager")
    if not fmgr or not pmgr then
        M.stop("L_FormationManager 或 L_PlayerManager 不可用")
        return
    end

    local max_slots = (state.activeBatch and state.activeBatch.slots and #state.activeBatch.slots) or 3
    if state.activeSlotIdx > max_slots then
        if state.singleStep == "cast" then
            return finish_single_step(string.format("单步释放完成（确认 %d 次）", state.castConfirmedInRun))
        end
        if state.cfg.farmMode == 1 then
            set_phase("ABYSS_CHECK", "核对图鉴进度")
        else
            state.exitFallbackSent = false
            set_phase("EXIT", "退出副本")
        end
        return
    end

    local pos_data = pget(function() return fmgr:getAllPosData(fType, fIdx) end)
    local slot_entry = pos_data and pos_data[state.activeSlotIdx] or nil
    local hero_guid = nil
    if state.cfg.farmMode == 1 or state.inAbyss then
        if #state.abyssHeroGuids == 0 then
            resolve_abyss_hero_guids()
        end
        hero_guid = state.abyssHeroGuids[state.activeSlotIdx]
    end
    if not hero_guid then
        hero_guid = slot_entry and slot_entry.hero_guid or nil
    end
    local cur_ctrl, cur_eid = get_live_ctrl_identity(ctrl_handle, fmgr, fType)

    if state.cfg.farmMode == 1 or state.inAbyss then
        dismiss_abyss_buff_popup()
    end

    if state.castSubStep == "switch" then
        state.castHeroGuid = hero_guid or 0
        state.castPreSwitchCtrl = cur_ctrl
        state.castPreSwitchEntityId = cur_eid
        if hero_guid_matches(cur_ctrl, hero_guid) then
            state.castSubStep = "fire"
            state.phaseTimer = 0.0
            return
        end
        -- switchMyPlayerMainControl 恒为 0-based (0, 1, 2)；首次先用 force=false 贴合手操切人
        local idx_arg = state.activeSlotIdx - 1
        local ok = pcall(function() fmgr:switchMyPlayerMainControl(idx_arg, false, false, false) end)
        if not ok then
            add_log("切人调用失败 slot=" .. tostring(idx_arg))
        end
        state.castLastSwitchTime = 0.0
        state.castSwitchAttempts = 1
        state.castSubStep = "wait_hero"
        state.phaseTimer = 0.0
    elseif state.castSubStep == "wait_hero" then
        local matched = false
        if hero_guid_matches(cur_ctrl, hero_guid) then
            matched = true
        elseif cur_eid ~= nil and state.castPreSwitchEntityId ~= nil and tostring(cur_eid) ~= tostring(state.castPreSwitchEntityId) then
            matched = true
        elseif cur_ctrl ~= nil and state.castPreSwitchCtrl ~= nil and tostring(cur_ctrl) ~= tostring(state.castPreSwitchCtrl) then
            matched = true
        elseif state.activeSlotIdx == 1 and state.phaseTimer >= 0.35 then
            -- 槽位 1 若 0.35s 内未发生 entityId 变化，说明已在 1 号位，直接施放避免白等 3.5s
            matched = true
        end
        if matched and ctrl_valid then
            state.castSubStep = "fire"
            state.phaseTimer = 0.0
        elseif state.phaseTimer < 3.5 then
            -- 特写动画期间定期重试切人，交替 force=false / force=true
            if (state.phaseTimer - state.castLastSwitchTime) >= 0.20 then
                local use_force = (state.castSwitchAttempts % 2 == 0)
                local idx_arg = state.activeSlotIdx - 1
                pcall(function() fmgr:switchMyPlayerMainControl(idx_arg, use_force, false, false) end)
                state.castLastSwitchTime = state.phaseTimer
                state.castSwitchAttempts = state.castSwitchAttempts + 1
            end
        else
            add_log(string.format("槽位%d切人等待超时（重试%d次），继续尝试放技能",
                state.activeSlotIdx, state.castSwitchAttempts))
            state.castSubStep = "fire"
            state.phaseTimer = 0.0
        end
    elseif state.castSubStep == "fire" then
        local sk = nil
        if ctrl_handle then
            sk = pget(function() return ctrl_handle.entity.data.skillProperty:GetSkillBySlot(COMMAND_PET_ULTRA_SLOT) end)
        end
        state.castBaseCool = read_cool_time(sk) or -1.797667e9
        state.castTargetSkillId = (sk and pget(function() return sk.id end)) or 0
        local ok, err = pcall(function() pmgr:firePetSkill() end)
        if not ok then
            add_log("firePetSkill 调用失败: " .. tostring(err))
        end
        state.castRetries = 1
        state.castLastFireTime = 0.0
        state.castSubStep = "confirm"
        state.phaseTimer = 0.0
    elseif state.castSubStep == "confirm" then
        local confirmed = false
        if ctrl_handle then
            local sk = pget(function() return ctrl_handle.entity.data.skillProperty:GetSkillBySlot(COMMAND_PET_ULTRA_SLOT) end)
            if sk and state.castBaseCool <= -1e6 then
                local base_refresh = read_cool_time(sk)
                if base_refresh ~= nil and base_refresh > -1e6 then
                    state.castBaseCool = base_refresh
                end
                if state.castTargetSkillId == 0 then
                    state.castTargetSkillId = pget(function() return sk.id end) or 0
                end
            end
            local cur_cool = read_cool_time(sk)
            if cur_cool ~= nil then
                if (state.castBaseCool < -1e6 and cur_cool > -1e6) or
                   (cur_cool >= 0 and math.abs(cur_cool - state.castBaseCool) > 0.01) or
                   (cur_cool > -1e6 and cur_cool > state.castBaseCool + 0.05) then
                    confirmed = true
                end
            end
            if not confirmed then
                local sync = pget(function() return ctrl_handle.entity.data.skillSyncInfo end)
                if sync then
                    local cs = pget(function() return sync.curSkillSlot end)
                    local cid = pget(function() return sync.curSkillId end)
                    if cs == COMMAND_PET_ULTRA_SLOT or (state.castTargetSkillId ~= 0 and cid == state.castTargetSkillId) then
                        confirmed = true
                    end
                end
            end
        end
        if confirmed then
            state.castConfirmedInRun = state.castConfirmedInRun + 1
            state.castsConfirmed = state.castsConfirmed + 1
            state.castSubStep = "after"
            state.phaseTimer = 0.0
        elseif state.phaseTimer < 1.80 then
            -- 切人刚落地可能有短暂按键忽略窗口，每 0.12s 快速连发避免白等 0.70s
            if (state.phaseTimer - state.castLastFireTime) >= 0.12 then
                pcall(function() pmgr:firePetSkill() end)
                state.castLastFireTime = state.phaseTimer
                state.castRetries = state.castRetries + 1
            end
        else
            add_log(string.format("槽位%d奇波技能未检测到CD变化（已重试%d次），继续下一槽位",
                state.activeSlotIdx, state.castRetries))
            state.castSubStep = "after"
            state.phaseTimer = 0.0
        end
    elseif state.castSubStep == "after" then
        if state.phaseTimer >= state.cfg.castDelay then
            state.activeSlotIdx = state.activeSlotIdx + 1
            state.castSubStep = "switch"
            state.castRetries = 0
            state.phaseTimer = 0.0
        end
    end
end

local function step_exit(in_dungeon, loading_done, ctrl_valid)
    if not state.exitRequestSent then
        state.exitRequestSent = true
        if in_dungeon then
            send_exit_dungeon(false)
            state.phaseTimer = 0.0
        else
            set_phase("WAIT_WORLD", "已在大世界")
        end
        return
    end
    if not in_dungeon then
        set_phase("WAIT_WORLD", "等待大世界就绪并核对进度")
        return
    end
    local is_exiting = pget(function() return CS.Lens.Gameplay.Modules.Azur.AzurWorld.DungeonMgr.GetIsReqExitDungeon end) == true
    if not state.exitFallbackSent and loading_done and not is_exiting and state.phaseTimer >= 4.5 then
        state.exitFallbackSent = true
        send_exit_dungeon(true)
    elseif state.phaseTimer >= 20.0 then
        M.stop("退出副本超时")
    end
end

local function step_wait_world(in_dungeon, loading_done, ctrl_valid)
    if not in_dungeon and loading_done and ctrl_valid and state.phaseTimer >= state.cfg.exitWait then
        if state.singleStep == "exit" then
            return finish_single_step("单步退本完成！")
        end
        state.runsCompleted = state.runsCompleted + 1

        -- 核对本轮图鉴进度增长与熔断（复用 evaluate_batch_progress）
        local gained, any_done = evaluate_batch_progress(true)

        if any_done then
            state.stallCount = 0
            add_log(string.format("第%d轮完成：图鉴计数 +%d（本批已有奇波满50，切换下一批）", state.runsCompleted, gained))
            if not prepare_next_batch() then
                M.stop("恭喜！全部可刷奇波的图鉴主动技能任务已完成！")
                return
            end
            set_phase("SWAP", "更换已完成槽位的奇波")
            return
        end

        if gained > 0 then
            state.stallCount = 0
            add_log(string.format("第%d轮完成：图鉴计数 +%d", state.runsCompleted, gained))
        else
            state.stallCount = state.stallCount + 1
            add_log(string.format("第%d轮完成：图鉴未增长（连续停滞 %d/%d）",
                state.runsCompleted, state.stallCount, state.cfg.stallLimit))
            if state.stallCount >= state.cfg.stallLimit then
                M.stop(string.format("触发熔断：连续 %d 轮图鉴进度未增长", state.stallCount))
                return
            end
        end

        -- 更新 activeBatch 显示计数
        if state.activeBatch then
            for _, sl in ipairs(state.activeBatch.slots) do
                local it = state.catalogMap[sl.petId]
                if it then sl.cur = it.count end
            end
        end
        state.enterAttemptModeIdx = 1
        state.enterModeList = build_enter_mode_list()
        set_phase("ENTER", "继续下一轮副本")
    elseif state.phaseTimer >= 25.0 then
        M.stop("等待大世界加载超时")
    end
end

--------------------------------------------------------------------------------
-- 日渡尘影（深渊 - 塑流圜影Ⅰ）状态机
--------------------------------------------------------------------------------
local ABYSS_POPUP_PAGES = { "pageAbbysBuffInfo", "pageAbbysTips" }

local function check_single_abyss_popup(pname)
    local uim = pget(function() return CS.Azur.Gameplay.UI.UIManager end)
    if uim then
        local o1 = pget(function() return uim.IsPageOpeningOrOpened(pname) end)
        if o1 == true then return true end
        local o2 = pget(function() return uim.IsPageShowed(pname) end)
        if o2 == true then return true end
    end
    local lui = gget("L_UI")
    if lui and type(lui.checkPageOpen) == "function" then
        local o3 = pget(function() return lui:checkPageOpen(pname) end)
        if o3 == true then return true end
    end
    return false
end

local function is_abyss_popup_open()
    for _, pname in ipairs(ABYSS_POPUP_PAGES) do
        if check_single_abyss_popup(pname) then
            return true, pname
        end
    end
    return false, nil
end

dismiss_abyss_buff_popup = function()
    local is_open, pname = is_abyss_popup_open()
    if not is_open then return false end
    if (state.totalClock - state.abyssLastPopupCloseTime) < 0.25 then
        return true
    end
    state.abyssLastPopupCloseTime = state.totalClock

    local uim = pget(function() return CS.Azur.Gameplay.UI.UIManager end)
    local closed_try = false
    if uim then
        local ok1 = pcall(function() uim.Close(pname, nil, nil, false) end)
        if ok1 then closed_try = true end
        if not ok1 then
            local ok2 = pcall(function() uim.Close(pname) end)
            if ok2 then closed_try = true end
        end
        local pg = pget(function() return uim.GetPage(pname) end)
        if pg then
            local ok3 = pcall(function() pg:OnEsc() end)
            if ok3 then closed_try = true end
            local ok4 = pcall(function() pg:OnClickClose() end)
            if ok4 then closed_try = true end
        end
    end
    local lui = gget("L_UI")
    if lui and type(lui.close) == "function" then
        local ok5 = pcall(function() lui:close(pname) end)
        if ok5 then closed_try = true end
    end
    if closed_try and state.abyssBuffClosedFor ~= pname then
        state.abyssBuffClosedFor = pname
        add_log("已自动关闭深渊弹窗: " .. tostring(pname))
    end
    return true
end

local function step_abyss_enter(in_abyss, loading_done, ctrl_valid)
    if in_abyss then
        set_phase("ABYSS_WAIT_READY", "已进入日渡尘影，等待加载就绪")
        return
    end
    if not state.enterRequestSent then
        state.enterRequestSent = true
        state.phaseTimer = 0.0
        state.enterSendOk = send_enter_abyss(state.activeBatch)
        if not state.enterSendOk then
            if state.singleStep == "enter" then
                return finish_single_step("单步进入日渡尘影失败")
            end
            M.stop("进入日渡尘影失败，请查看日志")
        end
        return
    end
    if state.phaseTimer >= 20.0 then
        if state.singleStep == "enter" then
            return finish_single_step("单步进入日渡尘影超时")
        end
        M.stop("进入日渡尘影超时")
    end
end

local function step_abyss_wait_ready(in_abyss, loading_done, ctrl_valid)
    local popup_open = dismiss_abyss_buff_popup()
    if in_abyss and loading_done and ctrl_valid and get_abyss_proxy_ready()
       and state.phaseTimer >= state.cfg.enterWait
       and ((not popup_open) or state.phaseTimer >= 3.5) then
        if state.singleStep == "enter" then
            return finish_single_step("单步进深渊完成")
        end
        snapshot_batch_counts()
        set_phase("ABYSS_ACTIVATE", "前往中场激活战斗")
    elseif state.phaseTimer >= 25.0 then
        M.stop("等待日渡尘影加载超时")
    end
end

local function step_abyss_activate(in_abyss, loading_done, ctrl_valid)
    if not in_abyss and state.singleStep ~= "activate" then
        M.stop("激活深渊战斗时意外离开深渊")
        return
    end
    if dismiss_abyss_buff_popup() and state.phaseTimer < 2.0 then
        return
    end
    local trig, sid, dist, canT, actName = find_abyss_combat_trigger()
    if trig == nil then
        if state.abyssTriggerGoneTime == nil then
            state.abyssTriggerGoneTime = state.phaseTimer
            add_log("已进入战斗区域，等待技能就绪")
        end
        if (state.phaseTimer - state.abyssTriggerGoneTime) >= 0.10 then
            if state.singleStep == "activate" then
                return finish_single_step("单步激活战斗完成")
            end
            -- 深渊以 node.control = heroes[1] 出生，开战后直接从槽位 1 起手施放
            state.activeSlotIdx = 1
            state.castSubStep = "fire"
            state.castRetries = 0
            state.castConfirmedInRun = 0
            set_phase("CAST", "释放 3 只奇波主动技能")
        end
        return
    end

    state.abyssTriggerGoneTime = nil
    if not state.abyssActivateLogged then
        state.abyssActivateLogged = true
        add_log(string.format("检测到开战区域 sid=%s dist=%s canTrigger=%s action=%s",
            tostring(sid), dist and string.format("%.2f", dist) or "?", tostring(canT), tostring(actName)))
    end

    -- 直接通过原生 TriggerInteractEvt(Enter) 激活开战区域（实测无后闪避且即时生效）
    if not state.abyssFallbackEnterSent then
        state.abyssFallbackEnterSent = true
        local ok, err = pcall(function()
            local reason = CS.Azur.Gameplay.World.WorldInteract.WorldInteractActionInvoker.InteractReason.Enter
            trig:TriggerInteractEvt(reason)
        end)
        add_log(string.format("触发开战区域(Enter, dist=%s): %s",
            dist and string.format("%.2f", dist) or "?", ok and "ok" or tostring(err)))
        return
    end

    if state.phaseTimer >= 0.80 and not state.abyssFallbackClickSent then
        state.abyssFallbackClickSent = true
        local ok, err = pcall(function()
            local reason = CS.Azur.Gameplay.World.WorldInteract.WorldInteractActionInvoker.InteractReason.BtnClick
            trig:TriggerInteractEvt(reason)
        end)
        add_log(string.format("兜底触发开战区域(BtnClick, dist=%s): %s",
            dist and string.format("%.2f", dist) or "?", ok and "ok" or tostring(err)))
    elseif state.phaseTimer >= 1.80 and not state.abyssRetryEnterSent then
        state.abyssRetryEnterSent = true
        local ok, err = pcall(function()
            local reason = CS.Azur.Gameplay.World.WorldInteract.WorldInteractActionInvoker.InteractReason.Enter
            trig:TriggerInteractEvt(reason)
        end)
        add_log(string.format("重试触发开战区域(Enter, dist=%s): %s",
            dist and string.format("%.2f", dist) or "?", ok and "ok" or tostring(err)))
    elseif state.phaseTimer >= 9.0 then
        if state.singleStep == "activate" then
            return finish_single_step("单步激活战斗超时（未触发开战区域）")
        end
        M.stop("激活深渊战斗超时（未触发开战区域）")
    end
end

local function step_abyss_check(in_abyss)
    if state.phaseTimer < 0.25 then return end
    local gained, any_done = evaluate_batch_progress(false)
    if any_done then
        evaluate_batch_progress(true)
        state.runsCompleted = state.runsCompleted + 1
        state.stallCount = 0
        state.abyssPendingCheck = false
        add_log(string.format("深渊第%d轮完成：图鉴计数 +%d（本批已有奇波满50，退出换下一批）", state.runsCompleted, gained))
        set_phase("ABYSS_QUIT", "本批奇波已完成，退出深渊换下一批")
        return
    end
    if gained > 0 then
        evaluate_batch_progress(true)
        state.runsCompleted = state.runsCompleted + 1
        state.stallCount = 0
        state.abyssPendingCheck = false
        add_log(string.format("深渊第%d轮完成：图鉴计数 +%d", state.runsCompleted, gained))
        set_phase("ABYSS_RETRY", "同批奇波继续：一键重新挑战")
    elseif state.phaseTimer >= 1.20 then
        -- 计数同步可能滞后，延迟到重开就绪后再复核一次（保留 preRunCounts）
        state.abyssPendingCheck = true
        set_phase("ABYSS_RETRY", "等待重开后复核图鉴进度")
    end
end

local function step_abyss_retry(in_abyss, loading_done, ctrl_valid)
    if not in_abyss then
        set_phase("ABYSS_WAIT_WORLD", "已离开深渊")
        return
    end
    if not state.abyssRetrySent then
        state.abyssRetrySent = true
        state.abyssRetryPrePos = get_player_pos_xyz()
        if not send_retry_abyss() then
            if state.singleStep == "retry" then
                return finish_single_step("单步重新挑战失败")
            end
            M.stop("深渊重新挑战发包失败")
            return
        end
        set_phase("ABYSS_WAIT_RETRY", "等待深渊重新挑战加载完成")
    end
end

local function step_abyss_wait_retry(in_abyss, loading_done, ctrl_valid)
    dismiss_abyss_buff_popup()
    local trig = find_abyss_combat_trigger()
    if not state.abyssRetrySawReset then
        if (not loading_done) or (not ctrl_valid) or (not in_abyss) then
            state.abyssRetrySawReset = true
        elseif state.phaseTimer >= 0.45 then
            if trig ~= nil then
                state.abyssRetrySawReset = true
            else
                local curPos = get_player_pos_xyz()
                local moved = obj_dist_xyz(curPos, state.abyssRetryPrePos)
                if moved and moved >= 3.0 then
                    state.abyssRetrySawReset = true
                end
            end
        end
    end

    local min_wait = (trig ~= nil) and math.min(0.40, state.cfg.enterWait) or math.max(0.60, state.cfg.enterWait)
    if state.abyssRetrySawReset and in_abyss and loading_done and ctrl_valid
       and get_abyss_proxy_ready() and state.phaseTimer >= min_wait
       and (trig ~= nil or state.phaseTimer >= 2.2) then
        if state.singleStep == "retry" then
            return finish_single_step("单步重新挑战完成")
        end
        if state.abyssPendingCheck then
            local gained, any_done = evaluate_batch_progress(true)
            state.abyssPendingCheck = false
            state.runsCompleted = state.runsCompleted + 1
            if any_done then
                state.stallCount = 0
                add_log(string.format("深渊第%d轮完成（重开后核对）：图鉴计数 +%d（本批已有奇波满50，退出换下一批）", state.runsCompleted, gained))
                set_phase("ABYSS_QUIT", "本批奇波已完成，退出深渊换下一批")
                return
            elseif gained > 0 then
                state.stallCount = 0
                add_log(string.format("深渊第%d轮完成（重开后核对）：图鉴计数 +%d", state.runsCompleted, gained))
            else
                state.stallCount = state.stallCount + 1
                add_log(string.format("深渊第%d轮未增长（连续停滞 %d/%d）",
                    state.runsCompleted, state.stallCount, state.cfg.stallLimit))
                if state.stallCount >= state.cfg.stallLimit then
                    M.stop(string.format("触发熔断：连续 %d 轮图鉴进度未增长", state.stallCount))
                    return
                end
            end
        else
            snapshot_batch_counts()
            local _, any_done = evaluate_batch_progress(false)
            if any_done then
                state.stallCount = 0
                add_log("检测到本批奇波已满50，退出深渊换下一批")
                set_phase("ABYSS_QUIT", "本批奇波已完成，退出深渊换下一批")
                return
            end
        end
        set_phase("ABYSS_ACTIVATE", "前往中场激活战斗")
    elseif state.phaseTimer >= 25.0 then
        M.stop("等待深渊重新挑战超时")
    end
end

local function step_abyss_quit(in_abyss, loading_done, ctrl_valid)
    if not state.exitRequestSent then
        state.exitRequestSent = true
        if in_abyss then
            send_quit_abyss(false)
            state.phaseTimer = 0.0
        else
            set_phase("ABYSS_WAIT_WORLD", "已在大世界")
        end
        return
    end
    if not in_abyss then
        set_phase("ABYSS_WAIT_WORLD", "等待大世界就绪并切换下一批")
        return
    end
    if not state.exitFallbackSent and loading_done and state.phaseTimer >= 4.5 then
        state.exitFallbackSent = true
        send_quit_abyss(true)
    elseif state.phaseTimer >= 20.0 then
        M.stop("退出深渊超时")
    end
end

local function step_abyss_wait_world(in_abyss, loading_done, ctrl_valid)
    if not in_abyss and loading_done and ctrl_valid and state.phaseTimer >= state.cfg.exitWait then
        if state.singleStep == "exit" then
            return finish_single_step("单步退出深渊完成")
        end
        if not prepare_next_batch() then
            M.stop("恭喜！全部可刷奇波的图鉴主动技能任务已完成！")
            return
        end
        snapshot_batch_counts()
        set_phase("ABYSS_ENTER", "进入日渡尘影（塑流圜影Ⅰ）")
    elseif state.phaseTimer >= 25.0 then
        M.stop("等待大世界加载超时")
    end
end

--------------------------------------------------------------------------------
-- 公开接口
--------------------------------------------------------------------------------
function M.set_config(cfg)
    if type(cfg) ~= "table" then return end
    if type(cfg.farmMode) == "number" then
        local new_mode = (math.floor(cfg.farmMode) == 1) and 1 or 0
        if new_mode ~= state.cfg.farmMode then
            if state.running then
                M.stop("切换刷取方案，已自动停止")
            end
            state.cfg.farmMode = new_mode
            state.singleStep = nil
            state.abyssHeroGuids = {}
            state.abyssPendingCheck = false
            state.workingEnterMode = 0
            state.enterRequestSent = false
            state.exitRequestSent = false
            state.exitFallbackSent = false
            state.swapSubStep = "check"
            state.swapRetries = 0
            state.castRetries = 0
            state.castSubStep = "switch"
            state.lastError = ""
        end
    end
    if type(cfg.dungeonKeyword) == "string" then state.cfg.dungeonKeyword = cfg.dungeonKeyword end
    if type(cfg.dungeonIdOverride) == "number" then state.cfg.dungeonIdOverride = math.floor(cfg.dungeonIdOverride) end
    if type(cfg.enterMode) == "number" then state.cfg.enterMode = math.floor(cfg.enterMode) end
    if type(cfg.excludeWorking) == "boolean" then state.cfg.excludeWorking = cfg.excludeWorking end
    if type(cfg.allowDuplicateSpecies) == "boolean" then state.cfg.allowDuplicateSpecies = cfg.allowDuplicateSpecies end
    if type(cfg.swapDelay) == "number" then state.cfg.swapDelay = math.max(0.05, cfg.swapDelay) end
    if type(cfg.enterWait) == "number" then state.cfg.enterWait = math.max(0.10, cfg.enterWait) end
    if type(cfg.castDelay) == "number" then state.cfg.castDelay = math.max(0.02, cfg.castDelay) end
    if type(cfg.exitWait) == "number" then state.cfg.exitWait = math.max(0.20, cfg.exitWait) end
    if type(cfg.stallLimit) == "number" then state.cfg.stallLimit = math.max(1, math.floor(cfg.stallLimit)) end
    if #state.catalogList > 0 then
        build_workflow_from_list()
    end
end

function M.start()
    if state.running then return "already_running" end
    local ret_code = "started"
    local ok_start, err_start = xpcall(function()
        query_scene_status()
        state.singleStep = nil
        state.swapSubStep = "check"
        state.swapRetries = 0
        state.exitRequestSent = false
        state.exitFallbackSent = false
        state.abyssPendingCheck = false
        state.lastError = ""

        if not M.scan(false) then
            ret_code = "scan_failed"
            return
        end
        if state.cfg.farmMode == 1 then
            if not check_abyss_unlocked() then
                add_log("无法启动：日渡尘影（塑流圜影Ⅰ）尚未解锁，请先推进主线或切换日常委托方案")
                ret_code = "abyss_locked"
                return
            end
            state.abyssUnlocked = true
            if not prepare_next_batch() then
                add_log("没有可自动刷的奇波（均已满 50 或无闲置奇波）")
                ret_code = "no_work"
                return
            end
            state.running = true
            state.stallCount = 0
            if state.inAbyss then
                set_phase("ABYSS_QUIT", "已在深渊内，先退出再按新批次进入")
                add_log("启动日渡尘影自动挂机：检测到当前已在深渊内，先退出重置编队")
            else
                snapshot_batch_counts()
                set_phase("ABYSS_ENTER", "进入日渡尘影（塑流圜影Ⅰ）")
                add_log("启动日渡尘影自动挂机：目标关卡 塑流圜影Ⅰ (levelId=10001, dungeonId=34760)")
            end
            ret_code = "started"
            return
        end

        state.abyssHeroGuids = {}
        if state.inAbyss then
            state.lastError = "当前仍在深渊内，请先退出深渊再启动日常委托挂机"
            add_log(state.lastError)
            ret_code = "in_abyss"
            return
        end
        if get_target_dungeon_id() <= 0 then
            M.search_dungeons(state.cfg.dungeonKeyword, false)
        end
        if get_target_dungeon_id() <= 0 then
            add_log("无法启动：未找到目标副本 ID，请搜索或手动填写 dungeonId")
            ret_code = "no_dungeon"
            return
        end
        if not prepare_next_batch() then
            add_log("没有可自动刷的奇波（均已满 50 或无闲置奇波）")
            ret_code = "no_work"
            return
        end
        state.running = true
        state.stallCount = 0
        if state.inDungeon then
            set_phase("EXIT", "当前在副本内，先退回大世界再换宠")
            add_log("启动自动挂机：检测到当前在副本内，先退回大世界")
        else
            set_phase("SWAP", "开始换宠")
            add_log(string.format("启动自动挂机：目标副本 %d (%s)", get_target_dungeon_id(), state.resolvedDungeonName))
        end
        ret_code = "started"
    end, function(e)
        return tostring(e) .. " | " .. (debug and debug.traceback and debug.traceback("", 2) or "")
    end)
    if not ok_start then
        state.running = false
        state.lastError = "启动异常: " .. tostring(err_start)
        add_log(state.lastError)
        return "error"
    end
    return ret_code
end

function M.stop(reason)
    state.running = false
    state.singleStep = nil
    set_phase("IDLE", reason or "已停止")
    add_log("停止：" .. (reason or "用户手动停止"))
    return "stopped"
end

function M.step_swap_first()
    if state.running then return "busy" end
    if not M.scan(false) then return "scan_failed" end
    if not prepare_next_batch() then
        add_log("无可用排班批次")
        return "no_work"
    end
    state.running = true
    state.singleStep = "swap"
    set_phase("SWAP", "单步换宠中")
    return "ok"
end

function M.step_enter()
    if state.running then return "busy" end
    if state.cfg.farmMode == 1 then
        if not state.activeBatch then
            if not M.scan(false) then return "scan_failed" end
            if not prepare_next_batch() then
                add_log("无可用排班批次")
                return "no_work"
            end
        end
        if not check_abyss_unlocked() then
            add_log("日渡尘影（塑流圜影Ⅰ）尚未解锁")
            return "abyss_locked"
        end
        state.running = true
        state.singleStep = "enter"
        set_phase("ABYSS_ENTER", "单步进入日渡尘影中")
        return "ok"
    end
    if get_target_dungeon_id() <= 0 then
        M.search_dungeons(state.cfg.dungeonKeyword, false)
    end
    if get_target_dungeon_id() <= 0 then
        add_log("未找到目标副本 ID")
        return "no_dungeon"
    end
    state.running = true
    state.singleStep = "enter"
    state.enterAttemptModeIdx = 1
    state.enterModeList = build_enter_mode_list()
    set_phase("ENTER", "单步进本中")
    return "ok"
end

function M.step_abyss_activate()
    if state.running then return "busy" end
    state.running = true
    state.singleStep = "activate"
    set_phase("ABYSS_ACTIVATE", "单步激活深渊战斗中")
    return "ok"
end

function M.step_abyss_retry()
    if state.running then return "busy" end
    state.running = true
    state.singleStep = "retry"
    set_phase("ABYSS_RETRY", "单步重新挑战深渊中")
    return "ok"
end

function M.step_cast()
    if state.running then return "busy" end
    state.running = true
    state.singleStep = "cast"
    state.activeSlotIdx = 1
    state.castSubStep = "switch"
    state.castRetries = 0
    state.castConfirmedInRun = 0
    set_phase("CAST", "单步放技能中")
    return "ok"
end

function M.step_exit()
    if state.running then return "busy" end
    state.running = true
    state.singleStep = "exit"
    state.exitFallbackSent = false
    if state.cfg.farmMode == 1 or state.inAbyss then
        set_phase("ABYSS_QUIT", "单步退出深渊中")
    else
        set_phase("EXIT", "单步退本中")
    end
    return "ok"
end

function M.tick(dt)
    dt = tonumber(dt) or 0.016
    if dt < 0 then dt = 0 elseif dt > 0.5 then dt = 0.5 end
    state.totalClock = state.totalClock + dt

    if not state.running then
        state.pollTimer = state.pollTimer + dt
        if state.pollTimer >= 0.5 then
            state.pollTimer = 0.0
            query_scene_status()
            state.abyssUnlocked = check_abyss_unlocked()
        end
        return "idle"
    end

    state.phaseTimer = state.phaseTimer + dt
    local in_dungeon, loading_done, ctrl_valid, ctrl_handle, _, in_abyss = query_scene_status()
    local in_scene = (state.cfg.farmMode == 1 or in_abyss) and in_abyss or in_dungeon

    local ok, err = xpcall(function()
        if state.phase == "SWAP" then
            step_swap(dt)
        elseif state.phase == "ENTER" then
            step_enter(in_dungeon, loading_done, ctrl_valid)
        elseif state.phase == "WAIT_IN_DUNGEON" then
            step_wait_in_dungeon(in_dungeon, loading_done, ctrl_valid)
        elseif state.phase == "CAST" then
            step_cast(in_scene, loading_done, ctrl_valid, ctrl_handle)
        elseif state.phase == "EXIT" then
            step_exit(in_dungeon, loading_done, ctrl_valid)
        elseif state.phase == "WAIT_WORLD" then
            step_wait_world(in_dungeon, loading_done, ctrl_valid)
        elseif state.phase == "ABYSS_ENTER" then
            step_abyss_enter(in_abyss, loading_done, ctrl_valid)
        elseif state.phase == "ABYSS_WAIT_READY" then
            step_abyss_wait_ready(in_abyss, loading_done, ctrl_valid)
        elseif state.phase == "ABYSS_ACTIVATE" then
            step_abyss_activate(in_abyss, loading_done, ctrl_valid)
        elseif state.phase == "ABYSS_CHECK" then
            step_abyss_check(in_abyss)
        elseif state.phase == "ABYSS_RETRY" then
            step_abyss_retry(in_abyss, loading_done, ctrl_valid)
        elseif state.phase == "ABYSS_WAIT_RETRY" then
            step_abyss_wait_retry(in_abyss, loading_done, ctrl_valid)
        elseif state.phase == "ABYSS_QUIT" then
            step_abyss_quit(in_abyss, loading_done, ctrl_valid)
        elseif state.phase == "ABYSS_WAIT_WORLD" then
            step_abyss_wait_world(in_abyss, loading_done, ctrl_valid)
        end
    end, function(e)
        return tostring(e) .. " | " .. (debug and debug.traceback and debug.traceback("", 2) or "")
    end)

    if not ok then
        state.lastError = tostring(err)
        M.stop("状态机异常: " .. state.lastError)
    end
    return state.phase
end

function M.get_snapshot_json()
    local batch_desc = ""
    if state.activeBatch and state.activeBatch.slots then
        local parts = {}
        for i, sl in ipairs(state.activeBatch.slots) do
            local it = state.catalogMap[sl.petId]
            local cur = it and it.count or sl.cur
            parts[#parts + 1] = string.format("%d:%s %d/%d", i, sl.name, cur, sl.target)
        end
        batch_desc = table.concat(parts, " | ")
    end
    return json_encode({
        running = state.running,
        phase = state.phase,
        phaseDetail = state.phaseDetail,
        inDungeon = state.inDungeon,
        inAbyss = state.inAbyss,
        abyssUnlocked = state.abyssUnlocked,
        farmMode = state.cfg.farmMode,
        loadingDone = state.loadingDone,
        ctrlValid = state.ctrlValid,
        runsCompleted = state.runsCompleted,
        castsConfirmed = state.castsConfirmed,
        stallCount = state.stallCount,
        resolvedDungeonId = state.resolvedDungeonId,
        resolvedDungeonName = state.resolvedDungeonName,
        resolvedDungeonKind = state.resolvedDungeonKind,
        resolvedEnterMode = state.resolvedEnterMode,
        dungeonDiag = state.dungeonDiag,
        activeBatchDesc = batch_desc,
        lastError = state.lastError,
        catalogTotal = state.summary.catalogTotal,
        doneCount = state.summary.doneCount,
        todoCount = state.summary.todoCount,
        missingCount = state.summary.missingCount,
        totalBatches = state.summary.totalBatches,
        totalRuns = state.summary.totalRuns,
        totalPets = state.summary.totalPets,
        idlePets = state.summary.idlePets,
        workingPets = state.summary.workingPets,
    })
end

function M.get_workflow_tsv()
    local lines = {}
    for _, b in ipairs(state.workflow) do
        local s1 = b.slots[1] and (b.slots[1].name .. "(" .. b.slots[1].simRem .. ")") or "-"
        local s2 = b.slots[2] and (b.slots[2].name .. "(" .. b.slots[2].simRem .. ")") or "-"
        local s3 = b.slots[3] and (b.slots[3].name .. "(" .. b.slots[3].simRem .. ")") or "-"
        lines[#lines + 1] = string.format("%d\t%s\t%s\t%s\t%d", b.index, safe_str(s1), safe_str(s2), safe_str(s3), b.runs)
    end
    return table.concat(lines, "\n")
end

-- view_mode: 0=待刷, 1=缺闲置, 2=已完成, 3=全部
function M.get_catalog_tsv(view_mode, filter_kw)
    view_mode = tonumber(view_mode) or 0
    filter_kw = lower_str(trim(filter_kw or ""))
    local lines = {}
    for _, item in ipairs(state.catalogList) do
        local ok = true
        if view_mode == 0 then ok = (not item.isDone and item.idleCount > 0)
        elseif view_mode == 1 then ok = (not item.isDone and item.idleCount == 0)
        elseif view_mode == 2 then ok = item.isDone
        end
        if ok and filter_kw ~= "" then
            local nm = lower_str(item.name)
            local id_s = tostring(item.petId)
            if not string.find(nm, filter_kw, 1, true) and not string.find(id_s, filter_kw, 1, true) then
                ok = false
            end
        end
        if ok then
            lines[#lines + 1] = string.format("%s\t%d\t%d/%d\t%d\t%d\t%d",
                safe_str(item.name), item.petId, item.count, item.target,
                item.remaining, item.idleCount, item.workingCount)
            if #lines >= 300 then break end
        end
    end
    return table.concat(lines, "\n")
end

function M.get_logs_text()
    return table.concat(state.logs, "\n")
end

function M.get_dungeon_diag()
    return state.dungeonDiag or ""
end

add_log("KiboSkillAuto Lua 模块已加载")
rawset(_G, "KiboSkillAuto", M)
return "installed"
