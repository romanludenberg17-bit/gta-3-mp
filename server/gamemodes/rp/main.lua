-- GTA3MP Role Play game mode (Portland, Liberty City).
-- Accounts, money, houses, businesses, gangs, a courier job, PayDay, admin tools.
-- Data lives in gamemodes/rp/data/*.lua (plain Lua tables, safe to edit while the server is off).

local util = require("util")
local SKINS = require("skins")
local C = util.COLOR

-- ======================================================================
-- settings
-- ======================================================================
local CFG = {
    start_money = 500,
    payday_minutes = 15,
    house_tax = 50,                -- per PayDay
    sell_back = 0.7,               -- the state buys houses/businesses back at 70%
    cheap_skins = { 1, 2, 3, 4 },  -- a new player gets one of these (never Claude)
    owner = "rommy",               -- server owner: gold nick with a crown, full admin rights
    -- house interior: Claude's Portland hideout room (floor from the main.scm pickups there);
    -- every house is its own virtual world, so owners do not meet each other inside
    interior = { spawn = { 869.6, -311.8, 8.5, 90 }, exit = { 877.6, -311.8, 8.5 }, menu = { 863.6, -315.0, 8.5 } },
    spawn = { x = 1144.25, y = -596.875, z = 13.875, h = 90 },   -- Portland hospital (main.scm)
}

-- ======================================================================
-- world data (coordinates from the game's main.scm; z = -100 means "ground")
-- ======================================================================
-- Positions are real spots from the game's main.scm (pickup / contact coordinates),
-- so they are on reachable ground with a known height.
local WORLD_VERSION = 2          -- bump when default positions change (data is migrated)
local DEFAULT_HOUSES = {
    { x = 889.5,  y = -305.8,  z = 8.7,  price = 15000,  name = "Убежище в Портленде" },
    { x = 938.5,  y = -181.9,  z = 4.9,  price = 18000,  name = "Дом в Хепберн-Хайтс" },
    { x = 972.9,  y = -413.2,  z = 15.1, price = 22000,  name = "Квартира в Квартале красных фонарей" },
    { x = 918.0,  y = -735.9,  z = 14.6, price = 20000,  name = "Квартира в Чайна-тауне" },
    { x = 1061.9, y = -567.7,  z = 16.6, price = 30000,  name = "Квартира в Портленд-Вью" },
    { x = 1236.0, y = -920.6,  z = 15.1, price = 25000,  name = "Квартира в Трентоне" },
    { x = 1141.8, y = -63.0,   z = 7.4,  price = 35000,  name = "Дом в Харвуде" },
    { x = 1267.6, y = -296.6,  z = 39.9, price = 60000,  name = "Дом в Сент-Маркс" },
    { x = 1387.7, y = -456.5,  z = 49.6, price = 120000, name = "Вилла в Сент-Маркс" },
    { x = 1391.1, y = -1023.5, z = 11.9, price = 40000,  name = "Дом у гавани Портленда" },
}

local BIZ_TYPES = {
    club    = { title = "Клуб",            income = 400, items = { { "Напиток (+20 HP)", 30, "hp", 20 }, { "Коктейль (+50 HP)", 70, "hp", 50 } } },
    food    = { title = "Ресторан",        income = 300, items = { { "Обед (+40 HP)", 40, "hp", 40 }, { "Полный обед (100 HP)", 90, "hp", 100 } } },
    spray   = { title = "Автомастерская",  income = 350, items = { { "Сбросить розыск", 250, "wanted", 0 } } },
    ammo    = { title = "Оружейный",       income = 500, items = {
        { "Бронежилет (100)", 300, "armour", 100 },
        { "Бита", 100, "weapon", 1, 1 },
        { "Пистолет + 60 патронов", 400, "weapon", 2, 60 },
        { "Узи + 150 патронов", 900, "weapon", 3, 150 },
        { "Дробовик + 30 патронов", 1200, "weapon", 4, 30 },
        { "АК-47 + 120 патронов", 2500, "weapon", 5, 120 },
        { "М16 + 120 патронов", 3500, "weapon", 6, 120 },
        { "Снайперка + 20 патронов", 5000, "weapon", 7, 20 },
        { "Коктейль Молотова x5", 600, "weapon", 10, 5 },
        { "Гранаты x5", 1500, "weapon", 11, 5 },
        { "Гранатомёт + 3 ракеты", 12000, "weapon", 8, 3 },
    } },
    bomb    = { title = "Мастерская",      income = 450, items = { { "Бронежилет (50)", 150, "armour", 50 } } },
    clothes = { title = "Магазин одежды",  income = 600, items = {} },      -- sells skins
}

local DEFAULT_BUSINESSES = {
    { type = "club",    x = 892.75,  y = -425.75, z = 13.875, price = 120000, name = "Клуб Луиджи" },
    { type = "food",    x = 1219.56, y = -321.0,  z = -100,   price = 60000,  name = "Ресторан мамы Тони" },
    { type = "spray",   x = 921.2,   y = -352.8,  z = 10.9,   price = 80000,  name = "Pay'n'Spray Портленд" },
    { type = "ammo",    x = 1065.0,  y = -392.8,  z = 14.9,   price = 150000, name = "Ammu-Nation Портленд" },
    { type = "bomb",    x = 1279.5,  y = -98.2,   z = 15.0,   price = 100000, name = "Мастерская 8-Болла" },
    { type = "clothes", x = 1147.8,  y = -585.2,  z = 14.9,   price = 200000, name = "Магазин одежды у больницы" },
}

local GANGS = {
    { key = "leone",   name = "Мафия Леоне", color = 0xE0E0E0FF, x = 1455.69, y = -187.25, z = -100 },
    { key = "triads",  name = "Триады",      color = 0x40C040FF, x = 883.2,   y = -806.2,  z = 15.0 },
    { key = "diablos", name = "Диабло",      color = 0xFF8020FF, x = 938.38,  y = -230.5,  z = -100 },
}
local GANG_RANKS = { "Новичок", "Боец", "Солдат", "Капо", "Правая рука", "Лидер" }

local JOB = {
    title = "Курьер",
    x = 1191.69, y = -870.0, z = -100,            -- Joey's garage, Trenton
    points = {
        { "Клуб Луиджи", 892.75, -425.75 },  { "Ресторан мамы Тони", 1219.56, -321.0 },
        { "Особняк Сальваторе", 1455.69, -187.25 }, { "Гараж 8-Болла", 1272.19, -92.88 },
        { "Эль Бурро", 938.38, -230.5 },     { "Убежище", 893.5, -306.06 },
        { "Pay'n'Spray", 925.0, -359.5 },    { "Больница", 1144.25, -596.88 },
        { "Полиция", 1143.88, -675.19 },     { "Ammu-Nation", 879.19, -810.0 },
    },
}

-- marker id ranges (global markers are 0..399, per-player 400..511)
local M_JOB, M_HOUSE, M_BIZ, M_GANG, M_DELIVERY = 50, 100, 200, 300, 400
local SPRITE_SAVE, SPRITE_WEAPON, SPRITE_SPRAY, SPRITE_BOMB = 17, 20, 18, 2
local M_GPS, M_INT_EXIT, M_INT_MENU = 401, 402, 403
local M_DROP, M_DROP_N = 350, 40          -- death drops (pickups), global 350..389
local MARKER_AUTO = 4                     -- protocol MARKER_FLAG_AUTO
local drops = {}                          -- [slot] = { money, weapons = {{w, a}}, until_ms }
local drop_take, show_top                 -- defined in the DM section
local M_DEALER = 60

-- ======================================================================
-- cars: the showroom (3D preview on the client) and personal cars
-- ======================================================================
local DEALER = {
    -- the showroom marker (action button), where the preview car stands and the camera
    marker = { 1157.0, -614.0, -100 },
    car    = { 1150.0, -626.0, -100, 30.0 },
    cam    = { 1157.0, -619.0, 16.5 },
    exit   = { 1160.0, -626.0, -100, 90.0 },     -- a bought car appears here
    max_cars = 5,
}
local CARS = {          -- model, price, name (GTA III vehicle ids)
    { 100, 8000, "Manana" }, { 102, 9000, "Blista" }, { 109, 11000, "Esperanto" },
    { 94, 12000, "Perennial" }, { 108, 12000, "Moonbeam" }, { 111, 15000, "Kuruma" },
    { 112, 16000, "Bobcat" }, { 91, 18000, "Idaho" }, { 129, 22000, "Stallion" },
    { 95, 25000, "Sentinel" }, { 134, 32000, "Mafia Sentinel" }, { 90, 35000, "Landstalker" },
    { 96, 40000, "Patriot" }, { 114, 45000, "BF Injection" }, { 99, 60000, "Stretch" },
    { 119, 75000, "Banshee" }, { 92, 85000, "Stinger" }, { 105, 110000, "Cheetah" },
    { 101, 150000, "Infernus" },
}
local CAR_NAMES = {}
for _, c in ipairs(CARS) do CAR_NAMES[c[1]] = c[3] end
CAR_NAMES[116] = "Police"; CAR_NAMES[110] = "Taxi"; CAR_NAMES[128] = "Cabbie"; CAR_NAMES[122] = "Rhino"
local function car_name(m) return CAR_NAMES[m] or ("Машина #" .. m) end

local WEAPON_NAMES = { [0] = "кулаки", "бита", "пистолет", "узи", "дробовик", "АК-47", "М16",
    "снайперка", "гранатомёт", "огнемёт", "молотов", "граната", "детонатор",
    [15] = "машина", [16] = "машина", [17] = "взрыв", [18] = "узи из машины" }

-- dialog ids
local D = {
    LOGIN = 1, REGISTER = 2, MENU = 10, STATS = 11, HELP = 12,
    HOUSE_BUY = 20, HOUSE_MENU = 21, BIZ_BUY = 30, BIZ_MENU = 31, BIZ_SHOP = 32,
    GANG_JOIN = 40, GANG_MENU = 41, GANG_DEPOSIT = 42, GANG_WITHDRAW = 43,
    JOB = 50, SPAWN = 60, NONE = 99, DEALER = 90, MYCARS = 91, ADMIN = 92, ADMIN_ACT = 93,
    SKIN_SHOP = 70, SKIN_BUY = 71, WARDROBE = 72, SKIN_CAT = 73, GPS = 80, GPS_LIST = 81,
    HOUSE_GUEST = 22, HOUSE_INSIDE = 23,
}

-- ======================================================================
-- state
-- ======================================================================
local accounts = util.load("accounts", {})
local houses = util.load("houses", nil)
local businesses = util.load("businesses", nil)
local gangdata = util.load("gangs", {})
if not houses then
    houses = {}
    for i, h in ipairs(DEFAULT_HOUSES) do houses[i] = { x = h.x, y = h.y, z = h.z, price = h.price, name = h.name } end
end
if not businesses then
    businesses = {}
    for i, b in ipairs(DEFAULT_BUSINESSES) do
        businesses[i] = { type = b.type, x = b.x, y = b.y, z = b.z, price = b.price, name = b.name, cash = 0 }
    end
end
for _, def in ipairs(DEFAULT_BUSINESSES) do          -- shops added in later versions
    local found = false
    for _, b in ipairs(businesses) do if b.name == def.name then found = true end end
    if not found then
        businesses[#businesses + 1] = { type = def.type, x = def.x, y = def.y, z = def.z,
                                        price = def.price, name = def.name, cash = 0 }
    end
end
for _, g in ipairs(GANGS) do gangdata[g.key] = gangdata[g.key] or { bank = 0, leader = nil } end

-- move houses/businesses of older versions to the current positions (owners are kept)
local meta = util.load("meta", { world = 1 })
if (meta.world or 1) < WORLD_VERSION then
    for i, def in ipairs(DEFAULT_HOUSES) do
        local h = houses[i]
        if h then h.x, h.y, h.z, h.name = def.x, def.y, def.z, def.name
        else houses[i] = { x = def.x, y = def.y, z = def.z, price = def.price, name = def.name } end
    end
    local done = {}
    for _, def in ipairs(DEFAULT_BUSINESSES) do
        for _, b in ipairs(businesses) do
            if b.type == def.type and not done[b] then
                b.x, b.y, b.z, b.name = def.x, def.y, def.z, def.name
                done[b] = true
                break
            end
        end
    end
    meta.world = WORLD_VERSION
    util.save("meta", meta)
    util.save("houses", houses)
    util.save("businesses", businesses)
    print("world data migrated to version " .. WORLD_VERSION)
end
util.store("accounts", accounts)
util.store("houses", houses)
util.store("businesses", businesses)
util.store("gangs", gangdata)

local P = {}           -- runtime per player id

local function acc(id) return P[id] and P[id].logged and P[id].acc or nil end
local function gang_of(a) for i, g in ipairs(GANGS) do if g.key == a.gang then return g, i end end end

local function set_money(id, value)
    local a = acc(id)
    if not a then return end
    a.money = math.floor(value)
    SetPlayerMoney(id, a.money)
    util.dirty("accounts")
end
local function give_money(id, delta) local a = acc(id); if a then set_money(id, a.money + delta) end end
local function can_pay(id, amount)
    local a = acc(id)
    if a and a.money >= amount then return true end
    util.err(id, "Недостаточно денег: нужно " .. util.money(amount))
    return false
end

-- ======================================================================
-- markers
-- ======================================================================
local function house_marker(i)
    local h = houses[i]
    -- green = for sale, blue = owned; save-house icon on the radar
    CreateMarker(M_HOUSE + i, h.x, h.y, h.z, 1.5, h.owner and 2 or 1, SPRITE_SAVE, 0)
end
local function biz_marker(i)
    local b = businesses[i]
    local sprite = ({ ammo = SPRITE_WEAPON, spray = SPRITE_SPRAY, bomb = SPRITE_BOMB })[b.type] or 0
    CreateMarker(M_BIZ + i, b.x, b.y, b.z, 1.5, 4, sprite, 0)
end
local function create_markers()
    CreateMarker(M_JOB, JOB.x, JOB.y, JOB.z, 2.0, 4, 0, 0)
    for i in ipairs(houses) do house_marker(i) end
    for i in ipairs(businesses) do biz_marker(i) end
    for i, g in ipairs(GANGS) do CreateMarker(M_GANG + i, g.x, g.y, g.z, 2.0, 0, 0, 0) end
    CreateMarker(M_DEALER, DEALER.marker[1], DEALER.marker[2], DEALER.marker[3], 2.0, 2, 0, 0)
end

-- ======================================================================
-- spawn
-- ======================================================================
local function spawn_point(id)
    local a = acc(id)
    if a then
        if a.spawn == "house" and a.house and houses[a.house] and houses[a.house].owner == a.name then
            local h = houses[a.house]
            return h.x, h.y, h.z, 0
        elseif a.spawn == "gang" and a.gang then
            local g = gang_of(a)
            if g then return g.x, g.y, g.z, 0 end
        end
    end
    return CFG.spawn.x, CFG.spawn.y, CFG.spawn.z, CFG.spawn.h
end

local function apply_spawn(id, teleport)
    local x, y, z, h = spawn_point(id)
    SetPlayerSpawn(id, x, y, z, h)
    if teleport then SetPlayerPos(id, x, y, z, h) end
end

-- ======================================================================
-- accounts
-- ======================================================================
local function show_login(id)
    local name = GetPlayerName(id)
    if accounts[name] then
        ShowPlayerDialog(id, D.LOGIN, 3, "Вход",
            "Добро пожаловать обратно, " .. name .. "!\n\nВведите пароль от аккаунта:", "Войти", "")
    else
        ShowPlayerDialog(id, D.REGISTER, 3, "Регистрация",
            "Аккаунт " .. name .. " не зарегистрирован.\n\nПридумайте пароль (от 4 символов):",
            "Создать", "")
    end
end

local function role_of(a)
    if a.name == CFG.owner then return 2 end
    return (a.admin or 0) >= 1 and 1 or 0
end

local function after_login(id, new)
    local a = acc(id)
    a.last_ip = GetPlayerIP(id)
    if a.name == CFG.owner then a.admin = 4 end           -- the owner always has every right
    SetPlayerRole(id, role_of(a))
    if a.skin == nil then                          -- accounts from 0.2.0
        a.skin = CFG.cheap_skins[math.random(#CFG.cheap_skins)]
        a.skins = { [a.skin] = true }
    end
    SetPlayerSkin(id, a.skin)
    SetPlayerMoney(id, a.money)
    local lp = a.last_pos
    if lp and os.time() - (lp.t or 0) < 6 * 3600 then
        apply_spawn(id, false)
        SetPlayerPos(id, lp.x, lp.y, lp.z, lp.h or 0)    -- back where the player left
    else
        apply_spawn(id, a.spawn ~= nil and a.spawn ~= "hospital")
    end
    local g = gang_of(a)
    if new then
        GameText(id, "Добро пожаловать в Либерти-Сити!", 4000, 0)
        util.msg(id, C.GREEN, "Аккаунт создан. Стартовые деньги: " .. util.money(CFG.start_money))
    else
        GameText(id, "С возвращением, " .. a.name .. "!", 3000, 0)
    end
    util.msg(id, C.WHITE, "Меню: /menu   Помощь: /help   Работа курьером — гараж Джоуи (Трентон)")
    SendClientMessageToAll(C.GREY, a.name .. " вошёл в игру" .. (g and (" [" .. g.name .. "]") or ""))
end

local function do_login(id, password)
    local p = P[id]
    local a = accounts[p.name]
    if a and Hash(a.salt .. password) == a.pass then
        p.logged, p.acc = true, a
        print(p.name .. " logged in")
        after_login(id, false)
        return
    end
    p.tries = p.tries + 1
    util.err(id, "Неверный пароль. Попробуйте ещё раз.")
    -- no kick: just ask again (a short pause slows down password guessing)
    util.after(math.min(p.tries, 5) * 1000, function() if P[id] == p and not p.logged then show_login(id) end end)
end

local function do_register(id, password)
    local p = P[id]
    if #password < 4 then
        util.err(id, "Пароль слишком короткий")
        show_login(id)
        return
    end
    local salt = util.salt()
    accounts[p.name] = {
        name = p.name, salt = salt, pass = Hash(salt .. password),
        money = CFG.start_money, bank = 0, admin = 0, minutes = 0,
        spawn = "hospital", job_skill = 0, deliveries = 0, created = os.date("%Y-%m-%d"),
    }
    local start = CFG.cheap_skins[math.random(#CFG.cheap_skins)]
    accounts[p.name].skin = start
    accounts[p.name].skins = { [start] = true }
    util.dirty("accounts")
    p.logged, p.acc = true, accounts[p.name]
    print(p.name .. " registered")
    after_login(id, true)
end

-- ======================================================================
-- houses
-- ======================================================================
local function house_info(i)
    local h = houses[i]
    return string.format("%s (№%d)\nЦена: %s\nНалог: %s за PayDay\nВладелец: %s",
        h.name or "Дом", i, util.money(h.price), util.money(CFG.house_tax), h.owner or "нет — продаётся")
end

-- ---- interiors: the house is a private virtual world inside the hideout room ----
local function enter_house(id, i)
    local p, h = P[id], houses[i]
    local int = CFG.interior
    p.inside = i
    SetPlayerWorld(id, 1000 + i)
    SetPlayerPos(id, int.spawn[1], int.spawn[2], int.spawn[3], int.spawn[4])
    SetPlayerMarker(id, M_INT_EXIT, int.exit[1], int.exit[2], int.exit[3], 1.2, 0, 0, 2)
    if h.owner == p.acc.name then
        SetPlayerMarker(id, M_INT_MENU, int.menu[1], int.menu[2], int.menu[3], 1.2, 4, 0, 2)
        GameText(id, "Добро пожаловать домой", 2500, 0)
        util.info(id, "Жёлтая метка — шкаф и кровать (гардероб, отдых, сохранение). Красная — выход.")
    else
        GameText(id, h.name or "Дом", 2500, 0)
        util.info(id, "Красная метка — выход на улицу.")
    end
end

local function leave_house(id, teleport)
    local p = P[id]
    local i = p and p.inside
    if not i then return end
    p.inside = nil
    SetPlayerWorld(id, 0)
    RemovePlayerMarker(id, M_INT_EXIT)
    RemovePlayerMarker(id, M_INT_MENU)
    local h = houses[i]
    if teleport and h then SetPlayerPos(id, h.x, h.y, h.z, 0) end
end

local function on_house_marker(id, i)
    local a, h = acc(id), houses[i]
    P[id].ctx = i
    if not h.owner then
        ShowPlayerDialog(id, D.HOUSE_BUY, 2, h.name or "Дом продаётся",
            "🚪  Осмотреть внутри\t\n💰  Купить\t" .. util.money(h.price) .. "\nℹ️  Информация\t",
            "Выбрать", "Закрыть")
    elseif h.owner == a.name then
        ShowPlayerDialog(id, D.HOUSE_MENU, 2, h.name or "Мой дом",
            "🚪  Войти\t\n" .. (h.open and "🔓  Дверь открыта для гостей\tзакрыть" or "🔒  Дверь закрыта\tоткрыть") ..
            "\n📍  Появляться здесь\t\n💰  Продать государству\t" .. util.money(h.price * CFG.sell_back),
            "Выбрать", "Закрыть")
    elseif h.open then
        ShowPlayerDialog(id, D.HOUSE_GUEST, 0, h.name or "Дом", "Хозяин: " .. h.owner .. "\nДверь открыта. Зайти в гости?", "Войти", "Отмена")
    else
        ShowPlayerDialog(id, D.NONE, 0, h.name or "Дом", "Хозяин: " .. h.owner .. "\n\n🔒 Дверь заперта.", "OK", "")
    end
end

local function house_inside_menu(id)
    ShowPlayerDialog(id, D.HOUSE_INSIDE, 2, "🏠 Дома",
        "😴  Отдохнуть\t100 HP\n👕  Гардероб\t\n💾  Сохраниться здесь\tпоявление после смерти\n🚪  Выйти на улицу\t",
        "Выбрать", "Закрыть")
end

local function buy_house(id, i)
    local a, h = acc(id), houses[i]
    if h.owner then return util.err(id, "Этот дом уже купили") end
    if a.house and houses[a.house] and houses[a.house].owner == a.name then
        return util.err(id, "У вас уже есть дом. Сначала продайте его.")
    end
    if not can_pay(id, h.price) then return end
    give_money(id, -h.price)
    h.owner, a.house, a.spawn = a.name, i, "house"
    util.dirty("houses")
    house_marker(i)
    apply_spawn(id, false)
    GameText(id, "Дом куплен!", 3000, 0)
    util.msg(id, C.GREEN, "Вы купили " .. (h.name or "дом") .. ". Теперь вы появляетесь здесь после смерти.")
end

local function sell_house(id)
    local a = acc(id)
    local i = a.house
    local h = i and houses[i]
    if not h or h.owner ~= a.name then return util.err(id, "У вас нет дома") end
    local back = math.floor(h.price * CFG.sell_back)
    h.owner, a.house = nil, nil
    if a.spawn == "house" then a.spawn = "hospital" end
    give_money(id, back)
    util.dirty("houses")
    house_marker(i)
    apply_spawn(id, false)
    util.msg(id, C.YELLOW, "Дом продан государству за " .. util.money(back))
end

-- ======================================================================
-- businesses
-- ======================================================================
local function biz_info(i)
    local b = businesses[i]
    local t = BIZ_TYPES[b.type]
    return string.format("%s (%s)\nЦена: %s\nДоход: ~%s за PayDay\nВладелец: %s",
        b.name, t.title, util.money(b.price), util.money(t.income), b.owner or "нет — продаётся")
end

-- ======================================================================
-- skins (clothes shop + wardrobe)
-- ======================================================================
local function skin_title(sid) return SKINS[sid] and SKINS[sid][1] or ("Скин " .. sid) end

local skin_order = {}
for sid in pairs(SKINS) do skin_order[#skin_order + 1] = sid end
table.sort(skin_order, function(a, b) return SKINS[a][2] < SKINS[b][2] or (SKINS[a][2] == SKINS[b][2] and a < b) end)

local SKIN_CATS = {
    { "👟  Повседневная одежда", function(sid) return sid >= 1 and sid <= 5 or sid == 20 or sid == 21 end },
    { "🔫  Банды",               function(sid) return sid >= 6 and sid <= 19 end },
    { "🚓  Службы и охрана",     function(sid) return sid >= 22 and sid <= 29 end },
    { "🎭  Персонажи Либерти",   function(sid) return sid >= 30 and SKINS[sid][2] < 150000 end },
    { "👑  Легенды",             function(sid) return sid == 0 or SKINS[sid][2] >= 150000 end },
}

local function show_skin_shop(id, biz)
    local p = P[id]
    p.ctx = biz
    local lines = {}
    for i, c in ipairs(SKIN_CATS) do
        local lo, hi = math.huge, 0
        for sid, sk in pairs(SKINS) do
            if c[2](sid) then lo = math.min(lo, sk[2]); hi = math.max(hi, sk[2]) end
        end
        lines[i] = c[1] .. "\t" .. util.money(lo) .. " – " .. util.money(hi)
    end
    ShowPlayerDialog(id, D.SKIN_CAT, 2, "👕 Магазин одежды", table.concat(lines, "\n"), "Открыть", "Закрыть")
end

local function show_skin_category(id, cat)
    local a = acc(id)
    local p = P[id]
    p.skin_cat, p.skin_list = cat, {}
    local lines = {}
    for _, sid in ipairs(skin_order) do
        if SKIN_CATS[cat][2](sid) then
            local mark = (a.skin == sid and "✔ надето") or (a.skins and a.skins[sid] and "куплено")
                         or util.money(SKINS[sid][2])
            lines[#lines + 1] = skin_title(sid) .. "\t" .. mark
            p.skin_list[#p.skin_list + 1] = sid
        end
    end
    ShowPlayerDialog(id, D.SKIN_SHOP, 2, SKIN_CATS[cat][1], table.concat(lines, "\n"), "Выбрать", "Назад")
end

local function wear_skin(id, sid)
    local a = acc(id)
    a.skin = sid
    util.dirty("accounts")
    SetPlayerSkin(id, sid)
    GameText(id, skin_title(sid), 2500, 1)
end

local function show_wardrobe(id)
    local a = acc(id)
    local p = P[id]
    p.skin_list = {}
    local lines = {}
    for _, sid in ipairs(skin_order) do
        if a.skins and a.skins[sid] then
            lines[#lines + 1] = skin_title(sid) .. "\t" .. (a.skin == sid and "✔ надето" or "")
            p.skin_list[#p.skin_list + 1] = sid
        end
    end
    if #lines == 0 then return util.err(id, "У вас нет одежды. Магазин одежды — у больницы.") end
    ShowPlayerDialog(id, D.WARDROBE, 2, "👕 Гардероб", table.concat(lines, "\n"), "Надеть", "Закрыть")
end

local function buy_skin(id, sid)
    local a = acc(id)
    local p = P[id]
    if a.skins and a.skins[sid] then return wear_skin(id, sid) end
    local price = SKINS[sid][2]
    if not can_pay(id, price) then return end
    give_money(id, -price)
    local b = businesses[p.ctx or 0]
    if b and b.owner then b.cash = (b.cash or 0) + math.floor(price * 0.3); util.dirty("businesses") end
    a.skins = a.skins or {}
    a.skins[sid] = true
    wear_skin(id, sid)
    util.msg(id, C.GREEN, "Куплено: " .. skin_title(sid) .. " за " .. util.money(price) .. ". Сменить одежду: /menu → Гардероб")
    if price >= 100000 then
        SendClientMessageToAll(C.PURPLE, a.name .. " теперь носит образ «" .. skin_title(sid) .. "»!")
    end
end

local function biz_shop(id, i)
    local b = businesses[i]
    if b.type == "clothes" then return show_skin_shop(id, i) end
    local lines = {}
    for k, it in ipairs(BIZ_TYPES[b.type].items) do lines[k] = it[1] .. " — " .. util.money(it[2]) end
    P[id].ctx = i
    ShowPlayerDialog(id, D.BIZ_SHOP, 2, b.name, table.concat(lines, "\n"), "Купить", "Закрыть")
end

local function on_biz_marker(id, i)
    local a, b = acc(id), businesses[i]
    P[id].ctx = i
    if b.owner == a.name then
        ShowPlayerDialog(id, D.BIZ_MENU, 2, b.name .. " (ваш)",
            "Забрать кассу (" .. util.money(b.cash or 0) .. ")\nМагазин\nИнформация\nПродать государству за "
            .. util.money(b.price * CFG.sell_back), "Выбрать", "Закрыть")
    elseif not b.owner then
        ShowPlayerDialog(id, D.BIZ_BUY, 2, b.name,
            "Магазин\nКупить бизнес за " .. util.money(b.price) .. "\nИнформация", "Выбрать", "Закрыть")
    else
        biz_shop(id, i)
    end
end

local function buy_from_shop(id, i, item)
    local b = businesses[i]
    local it = BIZ_TYPES[b.type].items[item + 1]
    if not it then return end
    if not can_pay(id, it[2]) then return end
    give_money(id, -it[2])
    if b.owner then b.cash = (b.cash or 0) + it[2]; util.dirty("businesses") end
    if it[3] == "hp" then
        local hp = GetPlayerHealth(id) or 100
        SetPlayerHealth(id, math.min(100, hp + it[4]))
    elseif it[3] == "armour" then
        local _, ar = GetPlayerHealth(id)
        SetPlayerHealth(id, GetPlayerHealth(id) or 100, math.max(ar or 0, it[4]))
    elseif it[3] == "wanted" then
        SetPlayerWanted(id, 0)
    elseif it[3] == "weapon" then
        GivePlayerWeapon(id, it[4], it[5])
    end
    util.msg(id, C.GREEN, "Покупка: " .. it[1])
end

local function buy_biz(id, i)
    local a, b = acc(id), businesses[i]
    if b.owner then return util.err(id, "Этот бизнес уже купили") end
    for _, o in ipairs(businesses) do
        if o.owner == a.name then return util.err(id, "У вас уже есть бизнес") end
    end
    if not can_pay(id, b.price) then return end
    give_money(id, -b.price)
    b.owner, b.cash = a.name, 0
    util.dirty("businesses")
    GameText(id, "Бизнес куплен!", 3000, 0)
    util.msg(id, C.GREEN, "Вы владелец «" .. b.name .. "». Доход копится в кассе каждый PayDay.")
end

-- ======================================================================
-- gangs
-- ======================================================================
local function gang_msg(key, color, text)
    for id, p in pairs(P) do
        if p.logged and p.acc.gang == key then util.msg(id, color, text) end
    end
end

local function on_gang_marker(id, gi)
    local a, g = acc(id), GANGS[gi]
    P[id].ctx = gi
    if a.gang == g.key then
        local gd = gangdata[g.key]
        ShowPlayerDialog(id, D.GANG_MENU, 2, g.name .. " — штаб",
            "Положить деньги в общак\nВзять из общака (ранг 4+)\nИнформация\nПоявляться в штабе\nПокинуть банду",
            "Выбрать", "Закрыть")
        P[id].gd = gd
    elseif a.gang then
        util.err(id, "Это штаб чужой банды!")
    else
        ShowPlayerDialog(id, D.GANG_JOIN, 0, g.name,
            "Вступить в банду «" .. g.name .. "»?\n\nУчастники получают зарплату каждый PayDay,\n"
            .. "общак банды и чат /f.", "Вступить", "Отмена")
    end
end

local function gang_info(id)
    local a = acc(id)
    local g = gang_of(a)
    if not g then return util.err(id, "Вы не состоите в банде") end
    local gd = gangdata[g.key]
    local online = {}
    for pid, p in pairs(P) do
        if p.logged and p.acc.gang == g.key then
            online[#online + 1] = p.name .. " (" .. GANG_RANKS[p.acc.gang_rank or 1] .. ")"
        end
    end
    ShowPlayerDialog(id, D.NONE, 0, g.name, string.format(
        "Ваш ранг: %s\nОбщак: %s\nЛидер: %s\n\nВ сети:\n%s",
        GANG_RANKS[a.gang_rank or 1], util.money(gd.bank), gd.leader or "нет",
        table.concat(online, "\n")), "OK", "")
end

-- ======================================================================
-- courier job
-- ======================================================================
local function job_next(id)
    local p = P[id]
    local pt = JOB.points[math.random(#JOB.points)]
    p.delivery = pt
    SetPlayerMarker(id, M_DELIVERY, pt[2], pt[3], -100, 2.0, 1, 0, 0)
    util.msg(id, C.YELLOW, "Посылка для: " .. pt[1] .. ". Отнесите её к зелёной метке.")
end

local function job_menu(id)
    local a = acc(id)
    local working = P[id].delivery ~= nil
    ShowPlayerDialog(id, D.JOB, 2, "Работа: " .. JOB.title,
        (working and "Закончить смену" or "Начать смену") .. "\nМоя статистика\nО работе",
        "Выбрать", "Закрыть")
end

local function job_delivered(id)
    local p, a = P[id], acc(id)
    local pt = p.delivery
    local d = util.dist2d(JOB.x, JOB.y, pt[2], pt[3])
    local skill = a.job_skill or 0
    local pay = math.floor((60 + d * 0.4) * (1 + skill * 0.1))
    give_money(id, pay)
    a.deliveries = (a.deliveries or 0) + 1
    if a.deliveries % 10 == 0 and skill < 10 then
        a.job_skill = skill + 1
        util.msg(id, C.GREEN, "Навык курьера повышен до " .. a.job_skill .. "! Оплата выросла.")
    end
    GameText(id, "Доставлено: +" .. util.money(pay), 2500, 1)
    job_next(id)
end

local function job_stop(id)
    if P[id].delivery then
        P[id].delivery = nil
        RemovePlayerMarker(id, M_DELIVERY)
        util.msg(id, C.YELLOW, "Смена закончена.")
    end
end

-- ======================================================================
-- PayDay
-- ======================================================================
local function payday()
    for _, b in ipairs(businesses) do
        if b.owner then b.cash = (b.cash or 0) + BIZ_TYPES[b.type].income end
    end
    for id, p in pairs(P) do
        if p.logged then
            local a = p.acc
            local total, lines = 0, {}
            local g = gang_of(a)
            if g then
                local salary = 100 * (a.gang_rank or 1)
                total = total + salary
                lines[#lines + 1] = "Зарплата банды: +" .. util.money(salary)
            end
            if a.house and houses[a.house] and houses[a.house].owner == a.name then
                total = total - CFG.house_tax
                lines[#lines + 1] = "Налог на дом: -" .. util.money(CFG.house_tax)
            end
            if a.gang and (a.gang_rank or 1) < 5 then
                a.gang_xp = (a.gang_xp or 0) + 1
                if a.gang_xp >= 4 then
                    a.gang_xp = 0
                    a.gang_rank = (a.gang_rank or 1) + 1
                    lines[#lines + 1] = "Повышение в банде: " .. GANG_RANKS[a.gang_rank]
                end
            end
            give_money(id, total)
            util.msg(id, C.GREEN, "===== PayDay =====")
            for _, l in ipairs(lines) do util.msg(id, C.WHITE, l) end
            util.msg(id, C.GREEN, "Итого: " .. util.money(total) .. "   Баланс: " .. util.money(a.money))
        end
    end
    util.dirty("businesses")
    util.dirty("accounts")
end

-- ======================================================================
-- menus
-- ======================================================================
local function add_car(a, model)
    a.cars = a.cars or {}
    if #a.cars >= DEALER.max_cars then return false end
    a.cars[#a.cars + 1] = { model = model, c1 = math.random(0, 60), c2 = math.random(0, 60) }
    util.dirty("accounts")
    return true
end

local function summon_car(id, idx)
    local a = acc(id)
    local c = a and a.cars and a.cars[idx]
    if not c then return end
    local x, y, z = GetPlayerPos(id)
    if not x then return end
    if P[id].inside then return util.err(id, "Выйдите из дома") end
    SpawnPlayerCar(id, c.model, x + 3.0, y + 3.0, z, 0, c.c1, c.c2, false)
    util.info(id, car_name(c.model) .. " подана рядом с вами")
end

function show_my_cars(id)
    local a = acc(id)
    local rows = {}
    for i, c in ipairs(a.cars or {}) do rows[#rows + 1] = "🚗  " .. car_name(c.model) .. "\tвызвать" end
    if #rows == 0 then
        return ShowPlayerDialog(id, D.NONE, 0, "Мои машины",
            "У вас нет машин.\nАвтосалон: синяя метка у больницы Портленда (GPS → Автосалон).", "OK", "")
    end
    ShowPlayerDialog(id, D.MYCARS, 2, "Мои машины (" .. #rows .. "/" .. DEALER.max_cars .. ")",
        table.concat(rows, "\n"), "Вызвать", "Закрыть")
end

local function open_dealer(id)
    ShowCarDealer(id, D.DEALER, DEALER.car, DEALER.cam, CARS)
end

local function dealer_buy(id, idx)
    local a = acc(id)
    local c = CARS[idx + 1]
    if not c then return end
    if #(a.cars or {}) >= DEALER.max_cars then
        return util.err(id, "Максимум " .. DEALER.max_cars .. " машин. Продайте старую через /sellcar")
    end
    if not can_pay(id, c[2]) then return end
    give_money(id, -c[2])
    add_car(a, c[1])
    local car = a.cars[#a.cars]
    SpawnPlayerCar(id, c[1], DEALER.exit[1], DEALER.exit[2], DEALER.exit[3], DEALER.exit[4], car.c1, car.c2, true)
    GameText(id, "Покупка: " .. c[3], 3000, 0)
    util.msg(id, C.GREEN, "Вы купили " .. c[3] .. " за " .. util.money(c[2]) .. ". Вызвать: /menu → Мои машины")
end

-- /give from the server console or by an admin: money or a car
local function give(target, what, amount, by)
    local a = acc(target)
    if not a then return "игрок не в игре" end
    if what == "money" or what == "деньги" then
        local n = tonumber(amount)
        if not n then return "сумма?" end
        give_money(target, math.floor(n))
        util.msg(target, C.GREEN, "Вам выдано " .. util.money(math.floor(n)) .. " (" .. by .. ")")
        return "выдано " .. util.money(math.floor(n)) .. " игроку " .. a.name
    elseif what == "car" or what == "машину" then
        local m = tonumber(amount)
        if not m then
            for _, c in ipairs(CARS) do if c[3]:lower() == tostring(amount):lower() then m = c[1] end end
        end
        if not m or m < 90 or m > 150 then return "модель 90..150 или название из салона" end
        if not add_car(a, m) then return "у игрока уже " .. DEALER.max_cars .. " машин" end
        local car = a.cars[#a.cars]
        local x, y, z = GetPlayerPos(target)
        if x then SpawnPlayerCar(target, m, x + 3, y + 3, z, 0, car.c1, car.c2, false) end
        util.msg(target, C.GREEN, "Вам подарена машина " .. car_name(m) .. " (" .. by .. ")")
        return "выдана " .. car_name(m) .. " игроку " .. a.name
    end
    return "give <ник|id> money <сумма> | give <ник|id> car <модель|название>"
end

local function find_player(s)
    local n = tonumber(s)
    if n and acc(n) then return n end
    for id, p in pairs(P) do if p.logged and p.name:lower() == tostring(s):lower() then return id end end
end

local function kd(a)
    local k, d = a.kills or 0, a.deaths or 0
    return string.format("%d / %d (K/D %.2f)", k, d, d > 0 and k / d or k)
end

local function show_stats(id)
    local a = acc(id)
    local g = gang_of(a)
    local own_biz
    for _, b in ipairs(businesses) do if b.owner == a.name then own_biz = b.name end end
    ShowPlayerDialog(id, D.STATS, 0, "Статистика " .. a.name, string.format(
        "Деньги: %s\nУбийства / смерти: %s\nВремя в игре: %d мин.\nДом: %s\nБизнес: %s\nБанда: %s\nКурьер: навык %d, доставок %d\nАдмин: %d",
        util.money(a.money), kd(a), a.minutes or 0,
        (a.house and houses[a.house] and houses[a.house].owner == a.name) and houses[a.house].name or "нет",
        own_biz or "нет", g and (g.name .. " — " .. GANG_RANKS[a.gang_rank or 1]) or "нет",
        a.job_skill or 0, a.deliveries or 0, a.admin or 0), "OK", "")
end

local HELP = [[Основное:
/menu — меню игрока   /stats — статистика   /top — топ убийц
/car — мои машины (вызвать)   /sellcar — продать машину
/pay [id] [сумма] — передать деньги
/me [действие]   /b [текст] — OOC-чат
/f [текст] — чат банды   /gang — инфо о банде
/spawn — где появляться после смерти
/skin — гардероб   /gps — навигатор

Дома и бизнесы: подойдите к зелёной/жёлтой метке.
Работа курьером: гараж Джоуи в Трентоне (жёлтая метка).
Банды: штабы Мафии Леоне (Сент-Маркс), Триад (Чайна-таун),
Диабло (Хепберн-Хайтс) — красные метки.
Каждые ]] .. CFG.payday_minutes .. [[ минут — PayDay: зарплата, доход, налоги.]]

local SPAWN_NAMES = { hospital = "больница", house = "дом", gang = "штаб банды" }

local function my_house(a)
    if a.house and houses[a.house] and houses[a.house].owner == a.name then return houses[a.house], a.house end
end
local function my_biz(a)
    for i, b in ipairs(businesses) do if b.owner == a.name then return b, i end end
end

local function show_menu(id)
    local a = acc(id)
    local h = my_house(a)
    local b = my_biz(a)
    local g = gang_of(a)
    local items = {
        "📊  Статистика\t" .. util.money(a.money),
        "🧭  GPS-навигатор\t",
        "👕  Гардероб\t" .. skin_title(a.skin or 1),
        "🏠  Мой дом\t" .. (h and h.name or "нет"),
        "💼  Мой бизнес\t" .. (b and b.name or "нет"),
        "👥  Банда\t" .. (g and g.name or "нет"),
        "📦  Работа курьером\t" .. (P[id].delivery and "на смене" or "—"),
        "📍  Место появления\t" .. (SPAWN_NAMES[a.spawn or "hospital"] or "больница"),
        "❓  Помощь\t",
        "🚗  Мои машины\t" .. #(a.cars or {}),
    }
    ShowPlayerDialog(id, D.MENU, 2, "Меню игрока", table.concat(items, "\n"), "Выбрать", "Закрыть")
end

-- GPS: personal marker 401 + a list of places
local function gps_set(id, name, x, y, z)
    SetPlayerMarker(id, M_GPS, x, y, z or -100, 2.0, 2, 0, 0)
    P[id].gps = name
    GameText(id, "GPS: " .. name, 2500, 1)
    util.info(id, "Метка GPS: " .. name .. " (синий маркер на радаре)")
end

local function show_gps(id)
    ShowPlayerDialog(id, D.GPS, 2, "🧭 GPS-навигатор",
        "🏠  Дома на продажу\n💼  Бизнесы и магазины\n👥  Штабы банд\n📦  Работа курьером\t" .. "Трентон" ..
        "\n🏥  Больница\n🚓  Полицейский участок\n🚗  Автосалон\t" .. #CARS .. " моделей\n❌  Убрать метку", "Выбрать", "Закрыть")
end

local function show_gps_list(id, cat)
    local p = P[id]
    p.gps_items = {}
    local lines = {}
    local function add(label, right, x, y, z)
        lines[#lines + 1] = label .. "\t" .. right
        p.gps_items[#p.gps_items + 1] = { label, x, y, z }
    end
    if cat == 0 then
        for _, h in ipairs(houses) do
            if not h.owner then add(h.name or "Дом", util.money(h.price), h.x, h.y, h.z) end
        end
    elseif cat == 1 then
        for _, b in ipairs(businesses) do add(b.name, BIZ_TYPES[b.type].title, b.x, b.y, b.z) end
    elseif cat == 2 then
        for _, g in ipairs(GANGS) do add(g.name, "штаб", g.x, g.y, g.z) end
    end
    if #lines == 0 then return util.info(id, "Ничего не найдено") end
    ShowPlayerDialog(id, D.GPS_LIST, 2, "🧭 Куда едем?", table.concat(lines, "\n"), "Проложить", "Назад")
end

local function show_spawn(id)
    ShowPlayerDialog(id, D.SPAWN, 2, "Где появляться после смерти",
        "Больница Портленда\nМой дом\nШтаб банды", "Выбрать", "Отмена")
end

-- ======================================================================
-- commands
-- ======================================================================
local cmds, admin_cmds = {}, {}

cmds.help = function(id) ShowPlayerDialog(id, D.HELP, 0, "Помощь", HELP, "OK", "") end
cmds.menu = show_menu
cmds.stats = show_stats
cmds.top = function(id) show_top(id) end
cmds.car = function(id) show_my_cars(id) end
cmds.cars = cmds.car
cmds.sellcar = function(id, args)
    local a = acc(id)
    local n = tonumber(args[1])
    if not n or not a.cars or not a.cars[n] then
        local rows = {}
        for i, c in ipairs(a.cars or {}) do rows[#rows + 1] = i .. ". " .. car_name(c.model) end
        return util.info(id, "/sellcar [номер] — продать за половину цены. " .. table.concat(rows, ", "))
    end
    local c = table.remove(a.cars, n)
    local price = 2000
    for _, d in ipairs(CARS) do if d[1] == c.model then price = d[2] end end
    give_money(id, math.floor(price / 2))
    util.dirty("accounts")
    util.msg(id, C.GREEN, car_name(c.model) .. " продана за " .. util.money(math.floor(price / 2)))
end
cmds.spawn = show_spawn
cmds.gang = gang_info
cmds.me = function(id, args, raw)
    if raw == "" then return util.err(id, "/me [действие]") end
    SendClientMessageToAll(C.ME, "* " .. acc(id).name .. " " .. raw)
end
cmds.b = function(id, args, raw)
    if raw == "" then return util.err(id, "/b [текст]") end
    SendClientMessageToAll(C.GREY, "(( " .. acc(id).name .. ": " .. raw .. " ))")
end
cmds.f = function(id, args, raw)
    local a = acc(id)
    local g = gang_of(a)
    if not g then return util.err(id, "Вы не в банде") end
    if raw == "" then return util.err(id, "/f [текст]") end
    gang_msg(g.key, g.color, "[" .. g.name .. "] " .. GANG_RANKS[a.gang_rank or 1] .. " " .. a.name .. ": " .. raw)
end
cmds.pay = function(id, args)
    local to, amount = tonumber(args[1]), tonumber(args[2])
    if not to or not amount or amount <= 0 then return util.err(id, "/pay [id] [сумма]") end
    amount = math.floor(amount)
    if to == id or not acc(to) then return util.err(id, "Игрок не найден") end
    if not can_pay(id, amount) then return end
    give_money(id, -amount)
    give_money(to, amount)
    util.msg(id, C.GREEN, "Вы передали " .. util.money(amount) .. " игроку " .. acc(to).name)
    util.msg(to, C.GREEN, acc(id).name .. " передал вам " .. util.money(amount))
end
cmds.quitjob = function(id) job_stop(id) end
cmds.skin = function(id) show_wardrobe(id) end
cmds.gps = function(id) show_gps(id) end

admin_cmds.ahelp = { 1, function(id)
    ShowPlayerDialog(id, D.NONE, 0, "Команды администратора",
        "1: /admin — панель  /tp [ник] — к себе  /goto [ник]  /kick [id] [причина]  /heal [ник]\n"
        .. "   /a [текст] — чат админов  /tp [x] [y] [z]  /pos\n"
        .. "2: /ban [ник] [причина]  /unban [ник]  /give [ник] money|car [сумма|модель]\n"
        .. "   /givemoney [id] [сумма]  /setmoney [id] [сумма]  /sethp [id] [hp]\n"
        .. "3: /addhouse [цена] [название]  /addbiz [тип] [цена] [название]\n"
        .. "    /setleader [id] [банда 1-3]  /makeadmin [id] [уровень]  /payday  /save\n"
        .. "Типы бизнеса: club food spray ammo bomb", "OK", "")
end }
admin_cmds.pos = { 1, function(id)
    local x, y, z = GetPlayerPos(id)
    if x then util.info(id, string.format("Позиция: %.2f %.2f %.2f", x, y, z)) end
end }
admin_cmds["goto"] = { 1, function(id, args)
    local t = find_player(args[1] or "")
    local x, y, z = GetPlayerPos(t or -1)
    if not x then return util.err(id, "/goto [ник|id]") end
    SetPlayerPos(id, x + 1, y, z, 0)
end }
local function bring(id, t)
    local x, y, z = GetPlayerPos(id)
    if not t or not acc(t) or not x then return util.err(id, "Игрок не найден") end
    SetPlayerPos(t, x + 1.5, y, z, 0)
    util.msg(t, C.YELLOW, "Администратор " .. acc(id).name .. " телепортировал вас к себе")
    util.info(id, acc(t).name .. " телепортирован к вам")
end
admin_cmds.gethere = { 1, function(id, args) bring(id, find_player(args[1] or "")) end }
admin_cmds.tp = { 1, function(id, args)
    -- /tp [ник|id] - the player to me;  /tp [x] [y] [z] - me to the coordinates
    local x, y, z = tonumber(args[1]), tonumber(args[2]), tonumber(args[3])
    if x and y then return SetPlayerPos(id, x, y, z or -100, 0) end
    if not args[1] then return util.err(id, "/tp [ник|id] — к себе, /tp [x] [y] [z]") end
    bring(id, find_player(args[1]))
end }

-- bans: by account name and by IP, kept in data/bans.lua
local bans = util.load("bans", {})
util.store("bans", bans)

local function ban(by, t, reason)
    local a = acc(t)
    local name = a and a.name or GetPlayerName(t)
    bans[#bans + 1] = { name = name, ip = GetPlayerIP(t), reason = reason, by = by, t = os.time() }
    util.dirty("bans")
    SendClientMessageToAll(C.RED, name .. " забанен (" .. by .. "). " .. reason)
    Kick(t, "Бан: " .. reason)
end

local function is_banned(id)
    local name, ip = GetPlayerName(id):lower(), GetPlayerIP(id)
    for _, b in ipairs(bans) do
        if b.name:lower() == name or (b.ip and b.ip == ip and ip ~= "127.0.0.1") then return b end
    end
end

admin_cmds.ban = { 2, function(id, args, raw)
    local t = find_player(args[1] or "")
    if not t then return util.err(id, "/ban [ник|id] [причина]") end
    if (acc(t) and (acc(t).admin or 0) >= (acc(id).admin or 0)) then return util.err(id, "Нельзя забанить старшего администратора") end
    local reason = raw:gsub("^%S+%s*", "")
    ban(acc(id).name, t, reason ~= "" and reason or "нарушение правил")
end }
admin_cmds.unban = { 2, function(id, args)
    local name = (args[1] or ""):lower()
    for i = #bans, 1, -1 do
        if bans[i].name:lower() == name then
            table.remove(bans, i)
            util.dirty("bans")
            return util.info(id, args[1] .. " разбанен")
        end
    end
    util.err(id, "/unban [ник] — не найден в банах")
end }
admin_cmds.heal = { 1, function(id, args)
    local t = find_player(args[1] or "") or id
    SetPlayerHealth(t, 100, 100)
    util.info(id, (acc(t) and acc(t).name or "?") .. " вылечен")
end }
admin_cmds.a = { 1, function(id, args, raw)
    for pid, p in pairs(P) do
        if p.logged and (p.acc.admin or 0) > 0 then
            util.msg(pid, 0xFF8080FF, "[A] " .. acc(id).name .. ": " .. raw)
        end
    end
end }

-- ======================================================================
-- anticheat (server side: the server sees every position, health and hit)
-- ======================================================================
local AC = { foot_speed = 16, car_speed = 75, kick_after = 4, window_ms = 60000 }
local MAX_DMG = { [0] = 15, 30, 40, 35, 200, 50, 60, 200, 300, 50, 300, 300, 300, [17] = 300, [18] = 40 }

local function ac_flag(id, what)
    local p = P[id]
    if not p or not p.logged or (p.acc.admin or 0) > 0 then return end
    local now = GetTickCount()
    p.ac_hits = p.ac_hits or {}
    p.ac_hits[#p.ac_hits + 1] = now
    while p.ac_hits[1] and now - p.ac_hits[1] > AC.window_ms do table.remove(p.ac_hits, 1) end
    print("[anticheat] " .. p.name .. ": " .. what)
    if not p.ac_said or now - p.ac_said > 5000 then
        p.ac_said = now
        for pid, q in pairs(P) do
            if q.logged and (q.acc.admin or 0) > 0 then
                util.msg(pid, 0xFF8040FF, "⚠ Античит: " .. p.name .. " (" .. id .. ") — " .. what)
            end
        end
    end
    if #p.ac_hits >= AC.kick_after then
        SendClientMessageToAll(C.RED, p.name .. " кикнут античитом (" .. what .. ")")
        Kick(id, "Античит: " .. what)
    end
end

-- server teleports / heals are expected: skip the checks for a moment
local real_SetPlayerPos, real_SetPlayerHealth = SetPlayerPos, SetPlayerHealth
function SetPlayerPos(id, ...)
    if P[id] then P[id].ac_skip = GetTickCount() + 6000 end
    return real_SetPlayerPos(id, ...)
end
function SetPlayerHealth(id, ...)
    if P[id] then P[id].ac_heal = GetTickCount() + 3000 end
    return real_SetPlayerHealth(id, ...)
end

local function anticheat_tick()
    local now = GetTickCount()
    for id, p in pairs(P) do
        local x, y, z = GetPlayerPos(id)
        if p.logged and x then
            local last = p.ac_last
            p.ac_last = { x, y, now }
            local skip = (p.ac_skip or 0) > now or p.inside
            if last and not skip and now > last[3] then
                local dt = (now - last[3]) / 1000
                local d = math.sqrt((x - last[1]) ^ 2 + (y - last[2]) ^ 2)
                local car = GetPlayerVehicle(id) ~= 0
                local limit = car and AC.car_speed or AC.foot_speed
                if d > 300 then ac_flag(id, string.format("телепорт %.0f м", d))
                elseif d / dt > limit * 1.5 then ac_flag(id, string.format("скорость %.0f м/с", d / dt)) end
            end
            local hp, ar = GetPlayerHealth(id)
            if hp and (p.ac_heal or 0) < now and (hp > 105 or ar > 105) then
                ac_flag(id, "здоровье " .. hp .. " / броня " .. ar)
            end
        end
    end
end

-- the admin panel: a small list menu (Java shows a 🛡 button for admins)
local function admin_panel(id)
    local rows, ids = {}, {}
    for pid, p in pairs(P) do
        if p.logged then
            ids[#ids + 1] = pid
            local hp = GetPlayerHealth(pid) or 0
            rows[#rows + 1] = string.format("%d. %s\t%s  ❤%d", pid, p.name, util.money(p.acc.money), hp)
        end
    end
    P[id].admin_ids = ids
    ShowPlayerDialog(id, D.ADMIN, 2, "🛡 Админ-панель: игроки (" .. #rows .. ")", table.concat(rows, "\n"),
        "Выбрать", "Закрыть")
end
local ADMIN_ACTIONS = { "📍 Телепортировать ко мне", "🚀 Телепорт к игроку", "❤ Вылечить",
    "💰 Выдать $10 000", "👢 Кикнуть", "⛔ Забанить" }
admin_cmds.admin = { 4, function(id) admin_panel(id) end }   -- the panel: the owner only
admin_cmds.kick = { 1, function(id, args, raw)
    local t = tonumber(args[1])
    if not t or not IsPlayerConnected(t) then return util.err(id, "/kick [id] [причина]") end
    local reason = raw:gsub("^%S+%s*", "")
    SendClientMessageToAll(C.RED, GetPlayerName(t) .. " кикнут администратором. " .. reason)
    Kick(t, reason ~= "" and reason or "Kicked")
end }
admin_cmds.givemoney = { 2, function(id, args)
    local t, n = tonumber(args[1]), tonumber(args[2])
    if not t or not n or not acc(t) then return util.err(id, "/givemoney [id] [сумма]") end
    give_money(t, n)
    util.info(id, "Выдано " .. util.money(n) .. " игроку " .. acc(t).name)
end }
admin_cmds.give = { 2, function(id, args)
    local t = find_player(args[1])
    if not t then return util.err(id, "/give [id|ник] money [сумма] | /give [id|ник] car [модель|название]") end
    util.info(id, give(t, args[2], args[3], acc(id).name))
end }
admin_cmds.setmoney = { 2, function(id, args)
    local t, n = tonumber(args[1]), tonumber(args[2])
    if not t or not n or not acc(t) then return util.err(id, "/setmoney [id] [сумма]") end
    set_money(t, n)
end }
admin_cmds.sethp = { 2, function(id, args)
    local t, n = tonumber(args[1]), tonumber(args[2])
    if not t or not n then return util.err(id, "/sethp [id] [hp]") end
    SetPlayerHealth(t, n)
end }
admin_cmds.addhouse = { 3, function(id, args, raw)
    local price = tonumber(args[1])
    local x, y, z = GetPlayerPos(id)
    if not price or not x then return util.err(id, "/addhouse [цена] [название]") end
    local name = raw:gsub("^%S+%s*", "")
    houses[#houses + 1] = { x = x, y = y, z = z, price = math.floor(price), name = name ~= "" and name or "Дом" }
    util.dirty("houses")
    house_marker(#houses)
    util.info(id, "Дом №" .. #houses .. " создан")
end }
admin_cmds.addbiz = { 3, function(id, args, raw)
    local t, price = args[1], tonumber(args[2])
    local x, y, z = GetPlayerPos(id)
    if not t or not BIZ_TYPES[t] or not price or not x then
        return util.err(id, "/addbiz [club|food|spray|ammo|bomb] [цена] [название]")
    end
    local name = raw:gsub("^%S+%s+%S+%s*", "")
    businesses[#businesses + 1] = { type = t, x = x, y = y, z = z, price = math.floor(price),
                                    name = name ~= "" and name or BIZ_TYPES[t].title, cash = 0 }
    util.dirty("businesses")
    biz_marker(#businesses)
    util.info(id, "Бизнес №" .. #businesses .. " создан")
end }
admin_cmds.setleader = { 3, function(id, args)
    local t, gi = tonumber(args[1]), tonumber(args[2])
    local g = GANGS[gi or 0]
    if not t or not acc(t) or not g then return util.err(id, "/setleader [id] [1-3]") end
    local a = acc(t)
    a.gang, a.gang_rank = g.key, #GANG_RANKS
    gangdata[g.key].leader = a.name
    util.dirty("accounts"); util.dirty("gangs")
    SendClientMessageToAll(g.color, a.name .. " назначен лидером: " .. g.name)
end }
admin_cmds.makeadmin = { 3, function(id, args)
    local t, lvl = tonumber(args[1]), tonumber(args[2])
    if not t or not acc(t) or not lvl then return util.err(id, "/makeadmin [id] [0-3]") end
    acc(t).admin = math.floor(lvl)
    util.dirty("accounts")
    SetPlayerRole(t, role_of(acc(t)))
    util.msg(t, C.YELLOW, "Ваш уровень администратора: " .. acc(t).admin)
end }
admin_cmds.payday = { 3, function() payday() end }
admin_cmds.save = { 3, function(id) util.flush(true); util.info(id, "Сохранено") end }

-- ======================================================================
-- callbacks
-- ======================================================================
function OnGameModeInit()
    math.randomseed(os.time())
    create_markers()
    util.every(CFG.payday_minutes * 60000, payday)
    util.every(60000, function()
        for _, p in pairs(P) do if p.logged then p.acc.minutes = (p.acc.minutes or 0) + 1 end end
        util.dirty("accounts")
    end)
    util.every(5000, function() util.flush(false) end)
    util.every(1000, anticheat_tick)
    util.every(5000, function()
        local now = GetTickCount()
        for slot, d in pairs(drops) do
            if now > d.until_ms then drops[slot] = nil; DestroyMarker(M_DROP + slot) end
        end
    end)
    print("RP mode: " .. #houses .. " houses, " .. #businesses .. " businesses, " .. #GANGS .. " gangs")
end

function OnGameModeExit() util.flush(true) end

function OnTick(ms) util.tick(ms) end

function OnPlayerConnect(id)
    if IsPlayerBot(id) then return end
    local b = is_banned(id)
    if b then
        print("banned player tried to join: " .. GetPlayerName(id))
        return Kick(id, "Вы забанены: " .. (b.reason or ""))
    end
    P[id] = { name = GetPlayerName(id), logged = false, tries = 0 }
    util.msg(id, C.WHITE, "Добро пожаловать на GTA3MP Role Play! (сервер " .. (SERVER_VERSION or "?") .. ")")
    show_login(id)
end

local function remember_pos(id)
    local p = P[id]
    if not (p and p.logged) or p.inside then return end     -- not from inside a house
    local x, y, z = GetPlayerPos(id)
    if x then p.acc.last_pos = { x = x, y = y, z = z, t = os.time() } end
end

function OnPlayerDisconnect(id, reason)
    local p = P[id]
    remember_pos(id)
    if p and p.logged and p.inside then
        local h = houses[p.inside]
        if h then p.acc.last_pos = { x = h.x, y = h.y, z = h.z, t = os.time() } end
    end
    if p and p.logged then
        SendClientMessageToAll(C.GREY, p.name .. " вышел из игры (" .. reason .. ")")
        util.dirty("accounts")
    end
    P[id] = nil
end

function OnPlayerText(id, text)
    if not acc(id) then
        util.err(id, "Сначала войдите в аккаунт")
        return false
    end
    local a = acc(id)
    local g = gang_of(a)
    local tag = g and ("[" .. g.name .. "] ") or ""
    local role = role_of(a)
    if role == 2 then
        SendClientMessageToAll(0xFFC83CFF, "👑 " .. tag .. a.name .. "[" .. id .. "]: " .. text)
    elseif role == 1 then
        SendClientMessageToAll(0xFF5050FF, "[Админ] " .. tag .. a.name .. "[" .. id .. "]: " .. text)
    else
        SendClientMessageToAll(C.WHITE, tag .. a.name .. "[" .. id .. "]: " .. text)
    end
    return false                                  -- we already sent it (with tags)
end

function OnPlayerCommand(id, text)
    if not acc(id) then return util.err(id, "Сначала войдите в аккаунт") end
    local name, raw = text:match("^/(%S+)%s*(.*)$")
    if not name then return end
    name = name:lower()
    local args = util.split(raw)
    if cmds[name] then return cmds[name](id, args, raw) end
    local ac = admin_cmds[name]
    if ac then
        if (acc(id).admin or 0) < ac[1] then return util.err(id, "Недостаточно прав") end
        return ac[2](id, args, raw)
    end
    util.err(id, "Неизвестная команда. Список: /help")
end

function OnDialogResponse(id, dialog, response, item, input)
    local p = P[id]
    if not p then return end
    if dialog == D.LOGIN or dialog == D.REGISTER then
        if not response then
            util.info(id, "Без входа в аккаунт играть нельзя.")
            return util.after(1500, function() if P[id] == p and not p.logged then show_login(id) end end)
        end
        if dialog == D.LOGIN then return do_login(id, input) end
        return do_register(id, input)
    end
    if not p.logged then return end
    if not response then
        if dialog == D.GPS_LIST then show_gps(id)
        elseif dialog == D.SKIN_SHOP then show_skin_shop(id, p.ctx)
        elseif dialog == D.SKIN_BUY then show_skin_category(id, p.skin_cat or 1) end
        return
    end
    local a = p.acc

    if dialog == D.ADMIN then
        if (acc(id).admin or 0) < 4 then return end
        local t = response and p.admin_ids and p.admin_ids[item + 1]
        if not t then return end
        p.admin_target = t
        return ShowPlayerDialog(id, D.ADMIN_ACT, 2, "🛡 " .. (P[t] and P[t].name or "?"),
            table.concat(ADMIN_ACTIONS, "\n"), "OK", "Назад")
    elseif dialog == D.ADMIN_ACT then
        if not response then return admin_panel(id) end
        local t = p.admin_target
        if not t or not acc(t) or (acc(id).admin or 0) < 4 then return end
        local lvl = acc(id).admin or 0
        if item == 0 then bring(id, t)
        elseif item == 1 then local x, y, z = GetPlayerPos(t); if x then SetPlayerPos(id, x + 1, y, z, 0) end
        elseif item == 2 then SetPlayerHealth(t, 100, 100); util.info(id, "Вылечен")
        elseif item == 3 and lvl >= 2 then util.info(id, give(t, "money", 10000, acc(id).name))
        elseif item == 4 then SendClientMessageToAll(C.RED, acc(t).name .. " кикнут администратором"); Kick(t, "Kicked")
        elseif item == 5 and lvl >= 2 and (acc(t).admin or 0) < lvl then ban(acc(id).name, t, "админ-панель")
        else util.err(id, "Недостаточно прав") end
        return
    elseif dialog == D.DEALER then
        if response and item >= 0 then dealer_buy(id, item) end
        return
    elseif dialog == D.MYCARS then
        if response then summon_car(id, item + 1) end
        return
    end
    if dialog == D.MENU then
        if item == 0 then show_stats(id)
        elseif item == 1 then show_gps(id)
        elseif item == 2 then show_wardrobe(id)
        elseif item == 3 then
            local h, hi = my_house(a)
            if not h then return util.info(id, "У вас нет дома. Свободные дома: /menu → GPS → Дома на продажу") end
            gps_set(id, h.name, h.x, h.y, h.z)
        elseif item == 4 then
            local b, bi = my_biz(a)
            if not b then return util.info(id, "У вас нет бизнеса. Список: /menu → GPS → Бизнесы") end
            ShowPlayerDialog(id, D.NONE, 0, b.name, biz_info(bi) .. "\nВ кассе: " .. util.money(b.cash or 0), "OK", "")
        elseif item == 5 then gang_info(id)
        elseif item == 6 then
            if p.delivery then util.info(id, "Доставка: " .. p.delivery[1])
            else gps_set(id, "Работа курьером", JOB.x, JOB.y, JOB.z) end
        elseif item == 7 then show_spawn(id)
        elseif item == 8 then cmds.help(id)
        elseif item == 9 then show_my_cars(id)
        end
    elseif dialog == D.GPS then
        if item <= 2 then show_gps_list(id, item)
        elseif item == 3 then gps_set(id, "Работа курьером", JOB.x, JOB.y, JOB.z)
        elseif item == 4 then gps_set(id, "Больница", CFG.spawn.x, CFG.spawn.y, CFG.spawn.z)
        elseif item == 5 then gps_set(id, "Полицейский участок", 1143.88, -675.19, -100)
        elseif item == 6 then gps_set(id, "Автосалон", DEALER.marker[1], DEALER.marker[2], DEALER.marker[3])
        else RemovePlayerMarker(id, M_GPS); p.gps = nil; util.info(id, "Метка убрана") end
    elseif dialog == D.GPS_LIST then
        local it = p.gps_items and p.gps_items[item + 1]
        if it then gps_set(id, it[1], it[2], it[3], it[4]) end
    elseif dialog == D.SKIN_CAT then
        if SKIN_CATS[item + 1] then show_skin_category(id, item + 1) end
    elseif dialog == D.SKIN_SHOP then
        local sid = p.skin_list and p.skin_list[item + 1]
        if not sid then return end
        p.skin_pick = sid
        if a.skins and a.skins[sid] then return wear_skin(id, sid) end
        ShowPlayerDialog(id, D.SKIN_BUY, 0, "👕 " .. skin_title(sid),
            "Купить образ «" .. skin_title(sid) .. "» за " .. util.money(SKINS[sid][2]) .. "?\n\nУ вас: " .. util.money(a.money),
            "Купить", "Назад")
    elseif dialog == D.SKIN_BUY then
        if p.skin_pick then buy_skin(id, p.skin_pick) end
    elseif dialog == D.WARDROBE then
        local sid = p.skin_list and p.skin_list[item + 1]
        if sid then wear_skin(id, sid) end
    elseif dialog == D.SPAWN then
        if item == 0 then a.spawn = "hospital"
        elseif item == 1 then
            if not (a.house and houses[a.house] and houses[a.house].owner == a.name) then return util.err(id, "У вас нет дома") end
            a.spawn = "house"
        elseif item == 2 then
            if not a.gang then return util.err(id, "Вы не в банде") end
            a.spawn = "gang"
        end
        util.dirty("accounts")
        apply_spawn(id, false)
        util.info(id, "Место появления сохранено")
    elseif dialog == D.HOUSE_BUY then
        if item == 0 then enter_house(id, p.ctx)
        elseif item == 1 then buy_house(id, p.ctx)
        else ShowPlayerDialog(id, D.NONE, 0, "Дом", house_info(p.ctx), "OK", "") end
    elseif dialog == D.HOUSE_GUEST then
        enter_house(id, p.ctx)
    elseif dialog == D.HOUSE_MENU then
        local h = houses[p.ctx]
        if not h or h.owner ~= a.name then return end
        if item == 0 then enter_house(id, p.ctx)
        elseif item == 1 then
            h.open = not h.open
            util.dirty("houses")
            util.info(id, h.open and "Дверь открыта: гости могут заходить" or "Дверь закрыта")
        elseif item == 2 then a.spawn = "house"; util.dirty("accounts"); apply_spawn(id, false); util.info(id, "Готово")
        elseif item == 3 then sell_house(id) end
    elseif dialog == D.HOUSE_INSIDE then
        if item == 0 then SetPlayerHealth(id, 100); util.msg(id, C.GREEN, "Вы отдохнули")
        elseif item == 1 then show_wardrobe(id)
        elseif item == 2 then
            a.spawn = "house"; util.dirty("accounts"); apply_spawn(id, false)
            util.flush(true)
            GameText(id, "Сохранено", 2000, 0)
        elseif item == 3 then leave_house(id, true) end
    elseif dialog == D.BIZ_BUY then
        if item == 0 then biz_shop(id, p.ctx)
        elseif item == 1 then buy_biz(id, p.ctx)
        else ShowPlayerDialog(id, D.NONE, 0, "Бизнес", biz_info(p.ctx), "OK", "") end
    elseif dialog == D.BIZ_MENU then
        local b = businesses[p.ctx]
        if b.owner ~= a.name then return end
        if item == 0 then
            local cash = b.cash or 0
            b.cash = 0
            give_money(id, cash)
            util.dirty("businesses")
            util.msg(id, C.GREEN, "Вы забрали из кассы " .. util.money(cash))
        elseif item == 1 then biz_shop(id, p.ctx)
        elseif item == 2 then ShowPlayerDialog(id, D.NONE, 0, "Бизнес", biz_info(p.ctx), "OK", "")
        elseif item == 3 then
            local back = math.floor(b.price * CFG.sell_back) + (b.cash or 0)
            b.owner, b.cash = nil, 0
            give_money(id, back)
            util.dirty("businesses")
            util.msg(id, C.YELLOW, "Бизнес продан за " .. util.money(back))
        end
    elseif dialog == D.BIZ_SHOP then
        buy_from_shop(id, p.ctx, item)
    elseif dialog == D.GANG_JOIN then
        local g = GANGS[p.ctx]
        if a.gang then return end
        a.gang, a.gang_rank, a.gang_xp = g.key, 1, 0
        util.dirty("accounts")
        gang_msg(g.key, g.color, a.name .. " вступил в " .. g.name .. "!")
        util.msg(id, C.GREEN, "Вы в банде. Чат банды: /f, информация: /gang, штаб — красная метка.")
    elseif dialog == D.GANG_MENU then
        local g = gang_of(a)
        if not g then return end
        if item == 0 then
            ShowPlayerDialog(id, D.GANG_DEPOSIT, 1, "Общак", "Сколько положить?\nУ вас: " .. util.money(a.money), "Положить", "Отмена")
        elseif item == 1 then
            if (a.gang_rank or 1) < 4 then return util.err(id, "Брать из общака можно с ранга «Капо»") end
            ShowPlayerDialog(id, D.GANG_WITHDRAW, 1, "Общак", "Сколько взять?\nВ общаке: " .. util.money(gangdata[g.key].bank), "Взять", "Отмена")
        elseif item == 2 then gang_info(id)
        elseif item == 3 then a.spawn = "gang"; util.dirty("accounts"); apply_spawn(id, false); util.info(id, "Готово")
        elseif item == 4 then
            gang_msg(g.key, g.color, a.name .. " покинул банду")
            if gangdata[g.key].leader == a.name then gangdata[g.key].leader = nil end
            a.gang, a.gang_rank = nil, nil
            if a.spawn == "gang" then a.spawn = "hospital" end
            util.dirty("accounts"); util.dirty("gangs")
            apply_spawn(id, false)
        end
    elseif dialog == D.GANG_DEPOSIT or dialog == D.GANG_WITHDRAW then
        local g = gang_of(a)
        local n = math.floor(tonumber(input) or 0)
        if not g or n <= 0 then return util.err(id, "Неверная сумма") end
        local gd = gangdata[g.key]
        if dialog == D.GANG_DEPOSIT then
            if not can_pay(id, n) then return end
            give_money(id, -n)
            gd.bank = gd.bank + n
            gang_msg(g.key, g.color, a.name .. " положил в общак " .. util.money(n))
        else
            if gd.bank < n then return util.err(id, "В общаке нет столько денег") end
            gd.bank = gd.bank - n
            give_money(id, n)
            gang_msg(g.key, g.color, a.name .. " взял из общака " .. util.money(n))
        end
        util.dirty("gangs")
    elseif dialog == D.JOB then
        if item == 0 then
            if p.delivery then job_stop(id) else
                util.msg(id, C.GREEN, "Смена начата. Доставляйте посылки по городу.")
                job_next(id)
            end
        elseif item == 1 then
            util.info(id, string.format("Навык: %d, доставок: %d", a.job_skill or 0, a.deliveries or 0))
        else
            ShowPlayerDialog(id, D.NONE, 0, JOB.title,
                "Берите посылки и доставляйте по адресу (зелёная метка).\n"
                .. "Оплата зависит от расстояния и навыка.\nКаждые 10 доставок навык растёт (до 10).", "OK", "")
        end
    end
end

function OnPlayerEnterMarker(id, m)
    if not acc(id) then return end
    if m >= M_DROP and m < M_DROP + M_DROP_N then drop_take(id, m - M_DROP)
    elseif m == M_DEALER then open_dealer(id)
    elseif m == M_JOB then job_menu(id)
    elseif m == M_DELIVERY then if P[id].delivery then job_delivered(id) end
    elseif m == M_INT_EXIT then leave_house(id, true)
    elseif m == M_INT_MENU then house_inside_menu(id)
    elseif m == M_GPS then
        RemovePlayerMarker(id, M_GPS)
        GameText(id, "Вы прибыли: " .. (P[id].gps or ""), 2500, 1)
        P[id].gps = nil
    elseif m > M_HOUSE and m <= M_HOUSE + #houses then on_house_marker(id, m - M_HOUSE)
    elseif m > M_BIZ and m <= M_BIZ + #businesses then on_biz_marker(id, m - M_BIZ)
    elseif m > M_GANG and m <= M_GANG + #GANGS then on_gang_marker(id, m - M_GANG)
    end
end

-- ======================================================================
-- DM: kills, deaths, drops (10% of the money + part of the weapons)
-- ======================================================================

local function drop_create(x, y, z, money, weapons)
    local slot
    for i = 0, M_DROP_N - 1 do if not drops[i] then slot = i break end end
    if not slot then           -- all busy: reuse the oldest
        slot = 0
        for i = 1, M_DROP_N - 1 do if drops[i].until_ms < drops[slot].until_ms then slot = i end end
    end
    drops[slot] = { money = money, weapons = weapons, until_ms = GetTickCount() + 90000 }
    CreateMarker(M_DROP + slot, x, y, z, 1.2, 1, 0, MARKER_AUTO + 2)   -- green, no radar blip
end

drop_take = function(id, slot)
    local d = drops[slot]
    if not d then return end
    drops[slot] = nil
    DestroyMarker(M_DROP + slot)
    local parts = {}
    if d.money > 0 then
        give_money(id, d.money)
        parts[#parts + 1] = util.money(d.money)
    end
    for _, w in ipairs(d.weapons) do
        GivePlayerWeapon(id, w[1], w[2])
        parts[#parts + 1] = (WEAPON_NAMES[w[1]] or ("оружие " .. w[1])) .. " (" .. w[2] .. ")"
    end
    if #parts > 0 then GameText(id, "Подобрано: " .. table.concat(parts, ", "), 3000, 1) end
end

function OnPlayerDamage(victim, attacker, weapon, amount)
    if not acc(victim) or not acc(attacker) then return false end   -- not logged in yet
    if amount > (MAX_DMG[weapon] or 300) * 1.5 then
        ac_flag(attacker, string.format("урон %.0f (оружие %d)", amount, weapon))
        return false
    end
    if P[victim].inside or P[attacker].inside then return false end  -- no fights in interiors
    return true
end

function OnPlayerDeath(id, killer, weapon)
    local a = acc(id)
    if not a then return end
    P[id].ac_skip = GetTickCount() + 25000      -- the respawn moves the player across the map
    a.deaths = (a.deaths or 0) + 1
    -- the drop: 10% of the money and half of the ammo of every weapon
    local x, y, z = GetPlayerPos(id)
    local cash = math.floor(a.money * 0.10)
    if cash > 0 then give_money(id, -cash) end
    local weapons = {}
    for _, w in ipairs(GetPlayerDeathWeapons(id)) do
        local half = math.floor(w[2] / 2)
        if w[1] >= 1 and w[1] <= 11 and half > 0 then weapons[#weapons + 1] = { w[1], half } end
    end
    if x and (cash > 0 or #weapons > 0) then drop_create(x, y, z, cash, weapons) end
    ResetPlayerWeapons(id)
    for _, w in ipairs(GetPlayerDeathWeapons(id)) do      -- the other half stays
        local keep = w[2] - math.floor(w[2] / 2)
        if w[1] >= 1 and w[1] <= 11 and keep > 0 then GivePlayerWeapon(id, w[1], keep) end
    end
    local k = killer >= 0 and acc(killer)
    if k then
        k.kills = (k.kills or 0) + 1
        P[killer].streak = (P[killer].streak or 0) + 1
        local wn = WEAPON_NAMES[weapon] or "?"
        SendClientMessageToAll(C.RED, string.format("☠ %s убил %s (%s)", k.name, a.name, wn))
        GameText(killer, "Убийство: " .. a.name, 2000, 1)
        if P[killer].streak == 3 or P[killer].streak == 5 or P[killer].streak == 10 then
            SendClientMessageToAll(C.YELLOW, string.format("🔥 %s: серия из %d убийств!", k.name, P[killer].streak))
        end
    else
        SendClientMessageToAll(C.GREY or C.WHITE, "☠ " .. a.name .. " погиб")
    end
    P[id].streak = 0
    util.msg(id, C.RED, "Вы погибли" .. (cash > 0 and (" и выронили " .. util.money(cash)) or "")
        .. ". Статистика: " .. kd(a))
    util.dirty("accounts")
    apply_spawn(id, false)
end

show_top = function(id)
    local list = {}
    for _, a in pairs(accounts) do
        if (a.kills or 0) > 0 then list[#list + 1] = a end
    end
    table.sort(list, function(x, y) return (x.kills or 0) > (y.kills or 0) end)
    local rows = {}
    for i = 1, math.min(10, #list) do
        rows[#rows + 1] = string.format("%d. %s\t%s", i, list[i].name, kd(list[i]))
    end
    if #rows == 0 then rows[1] = "Пока никто никого не убил\t" end
    ShowPlayerDialog(id, D.NONE, 2, "Топ убийц", table.concat(rows, "\n"), "", "Закрыть")
end

function OnPlayerSpawn(id)
    if not acc(id) then return end
    P[id].ac_skip = GetTickCount() + 6000
    leave_house(id, false)
    SetPlayerMoney(id, acc(id).money)
    SetPlayerSkin(id, acc(id).skin or 1)
    apply_spawn(id, false)
end

function OnConsoleCommand(line)
    local cmd, a1, a2 = line:match("^/?(%S+)%s*(%S*)%s*(%S*)")
    if cmd == "makeadmin" and a1 ~= "" then
        local acct = accounts[a1]
        if not acct then print("no account " .. a1) return true end
        acct.admin = tonumber(a2) or 3
        util.dirty("accounts")
        for id, p in pairs(P) do if p.name == a1 then util.msg(id, C.YELLOW, "Вы назначены администратором " .. acct.admin .. " уровня") end end
        print(a1 .. " is now admin level " .. acct.admin)
        return true
    elseif cmd == "ban" or cmd == "unban" then
        if cmd == "ban" then
            local t = find_player(a1)
            if not t then print("ban <nick|id> (player must be online)") return true end
            ban("сервер", t, a2 ~= "" and a2 or "нарушение правил")
        else
            for i = #bans, 1, -1 do if bans[i].name:lower() == a1:lower() then table.remove(bans, i) end end
            util.dirty("bans")
            print(a1 .. " unbanned")
        end
        return true
    elseif cmd == "give" then
        local t, what, amount = line:match("^/?%S+%s+(%S+)%s+(%S+)%s+(.+)$")
        local target = t and find_player(t)
        if not target then print("give <nick|id> money <amount> | give <nick|id> car <model|name> (player must be online)") return true end
        print(give(target, what, amount, "сервер"))
        return true
    elseif cmd == "payday" then
        payday()
        return true
    elseif cmd == "save" then
        util.flush(true)
        print("saved")
        return true
    end
    return false
end
