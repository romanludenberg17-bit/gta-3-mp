-- Common helpers: colours, persistence, timers, command parsing.
local util = {}

util.COLOR = {
    WHITE  = 0xFFFFFFFF,
    GREY   = 0xBBBBBBFF,
    RED    = 0xFF5555FF,
    GREEN  = 0x66DD66FF,
    YELLOW = 0xFFDC50FF,
    BLUE   = 0x6AA8FFFF,
    ORANGE = 0xFFA040FF,
    PURPLE = 0xC080FFFF,
    ME     = 0xC2A2DAFF,
}

-- ---- persistence: <SCRIPT_DIR>/data/<name>.lua holds `return { ... }` ----
local function serialize(v, indent)
    indent = indent or ""
    local t = type(v)
    if t == "number" then
        if math.type(v) == "integer" then return tostring(v) end
        return string.format("%.4f", v)
    elseif t == "string" then
        return string.format("%q", v)
    elseif t == "boolean" then
        return tostring(v)
    elseif t == "table" then
        local keys = {}
        for k in pairs(v) do keys[#keys + 1] = k end
        table.sort(keys, function(a, b)
            if type(a) == type(b) then return a < b end
            return type(a) == "number"
        end)
        local out = { "{\n" }
        local ni = indent .. "  "
        for _, k in ipairs(keys) do
            local key
            if type(k) == "string" and k:match("^[%a_][%w_]*$") then
                key = k
            else
                key = "[" .. serialize(k) .. "]"
            end
            out[#out + 1] = ni .. key .. " = " .. serialize(v[k], ni) .. ",\n"
        end
        out[#out + 1] = indent .. "}"
        return table.concat(out)
    end
    return "nil"
end

local DATA = (SCRIPT_DIR or ".") .. "/data/"

function util.load(name, default)
    local f = io.open(DATA .. name .. ".lua", "r")
    if not f then return default end
    local src = f:read("a")
    f:close()
    local chunk, err = load(src, name, "t", {})
    if not chunk then
        print("data/" .. name .. ".lua is damaged: " .. err)
        return default
    end
    local ok, v = pcall(chunk)
    if ok and type(v) == "table" then return v end
    return default
end

function util.save(name, value)
    local path = DATA .. name .. ".lua"
    local f, err = io.open(path .. ".tmp", "w")
    if not f then
        print("cannot save " .. path .. ": " .. tostring(err))
        return false
    end
    f:write("return ", serialize(value), "\n")
    f:close()
    os.remove(path)
    return os.rename(path .. ".tmp", path)
end

-- dirty-flag saving: util.dirty("accounts") and the store is written within a few seconds
local stores, dirty = {}, {}
function util.store(name, value) stores[name] = value end
function util.dirty(name) dirty[name] = true end
function util.flush(force)
    for name in pairs(force and stores or dirty) do
        if stores[name] then util.save(name, stores[name]) end
    end
    dirty = {}
end

-- ---- timers (driven by OnTick) ----
local timers, now = {}, 0
function util.now() return now end
function util.after(ms, fn) timers[#timers + 1] = { at = now + ms, fn = fn } end
function util.every(ms, fn) timers[#timers + 1] = { at = now + ms, fn = fn, every = ms } end
function util.tick(ms)
    now = ms
    local i = 1
    while i <= #timers do
        local t = timers[i]
        if now >= t.at then
            local ok, err = pcall(t.fn)
            if not ok then print("timer error: " .. tostring(err)) end
            if t.every then
                t.at = now + t.every
                i = i + 1
            else
                table.remove(timers, i)
            end
        else
            i = i + 1
        end
    end
end

-- ---- helpers ----
function util.msg(id, color, text) SendClientMessage(id, color, text) end
function util.err(id, text) SendClientMessage(id, util.COLOR.RED, text) end
function util.info(id, text) SendClientMessage(id, util.COLOR.YELLOW, text) end

function util.money(n)
    local s = tostring(math.floor(n))
    local neg = s:sub(1, 1) == "-"
    if neg then s = s:sub(2) end
    s = s:reverse():gsub("(%d%d%d)", "%1 "):reverse():gsub("^ ", "")
    return (neg and "-$" or "$") .. s
end

function util.split(s)
    local out = {}
    for w in s:gmatch("%S+") do out[#out + 1] = w end
    return out
end

function util.dist2d(x1, y1, x2, y2)
    local dx, dy = x1 - x2, y1 - y2
    return math.sqrt(dx * dx + dy * dy)
end

function util.salt()
    local t = {}
    for i = 1, 16 do t[i] = string.format("%x", math.random(0, 15)) end
    return table.concat(t)
end

return util
