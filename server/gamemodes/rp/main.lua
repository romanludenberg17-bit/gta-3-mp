-- GTA3MP Role Play game mode (Portland, Liberty City).
-- Accounts, money, houses, businesses, gangs, a courier job, PayDay, admin tools.
-- Data lives in gamemodes/rp/data/*.lua (plain Lua tables, safe to edit while the server is off).

local util = require("util")
local C = util.COLOR

-- ======================================================================
-- settings
-- ======================================================================
local CFG = {
    start_money = 500,
    payday_minutes = 15,
    house_tax = 50,                -- per PayDay
    sell_back = 0.7,               -- the state buys houses/businesses back at 70%
    max_login_tries = 3,
    spawn = { x = 1144.25, y = -596.875, z = 13.875, h = 90 },   -- Portland hospital (main.scm)
}

-- ======================================================================
-- world data (coordinates from the game's main.scm; z = -100 means "ground")
-- ======================================================================
local DEFAULT_HOUSES = {
    { x = 893.5,  y = -306.0, z = -100, price = 15000, name = "Убежище в Портленде" },
    { x = 1230.0, y = -310.0, z = -100, price = 25000, name = "Квартира у мамы Тони" },
    { x = 1430.0, y = -200.0, z = -100, price = 90000, name = "Вилла в Сент-Маркс" },
    { x = 1260.0, y = -80.0,  z = -100, price = 30000, name = "Дом у гаража 8-Болла" },
    { x = 1180.0, y = -860.0, z = -100, price = 20000, name = "Квартира в Трентоне" },
    { x = 950.0,  y = -245.0, z = -100, price = 18000, name = "Дом в Хепберн-Хайтс" },
    { x = 880.0,  y = -440.0, z = -100, price = 22000, name = "Квартира в Квартале красных фонарей" },
}

local BIZ_TYPES = {
    club    = { title = "Клуб",            income = 400, items = { { "Напиток (+20 HP)", 30, "hp", 20 }, { "Коктейль (+50 HP)", 70, "hp", 50 } } },
    food    = { title = "Ресторан",        income = 300, items = { { "Обед (+40 HP)", 40, "hp", 40 }, { "Полный обед (100 HP)", 90, "hp", 100 } } },
    spray   = { title = "Автомастерская",  income = 350, items = { { "Сбросить розыск", 250, "wanted", 0 } } },
    ammo    = { title = "Оружейный",       income = 500, items = { { "Бронежилет (100)", 300, "armour", 100 } } },
    bomb    = { title = "Мастерская",      income = 450, items = { { "Бронежилет (50)", 150, "armour", 50 } } },
}

local DEFAULT_BUSINESSES = {
    { type = "club",  x = 892.75,  y = -425.75, z = 13.875, price = 120000, name = "Клуб Луиджи" },
    { type = "food",  x = 1219.56, y = -321.0,  z = -100,   price = 60000,  name = "Ресторан мамы Тони" },
    { type = "spray", x = 925.0,   y = -359.5,  z = 11.0,   price = 80000,  name = "Pay'n'Spray Портленд" },
    { type = "ammo",  x = 879.19,  y = -810.0,  z = -100,   price = 150000, name = "Ammu-Nation Чайна-таун" },
    { type = "bomb",  x = 1282.0,  y = -104.0,  z = -100,   price = 100000, name = "Мастерская 8-Болла" },
}

local GANGS = {
    { key = "leone",   name = "Мафия Леоне", color = 0xE0E0E0FF, x = 1455.69, y = -187.25, z = -100 },
    { key = "triads",  name = "Триады",      color = 0x40C040FF, x = 900.0,   y = -790.0,  z = -100 },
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

-- dialog ids
local D = {
    LOGIN = 1, REGISTER = 2, MENU = 10, STATS = 11, HELP = 12,
    HOUSE_BUY = 20, HOUSE_MENU = 21, BIZ_BUY = 30, BIZ_MENU = 31, BIZ_SHOP = 32,
    GANG_JOIN = 40, GANG_MENU = 41, GANG_DEPOSIT = 42, GANG_WITHDRAW = 43,
    JOB = 50, SPAWN = 60, NONE = 99,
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
for _, g in ipairs(GANGS) do gangdata[g.key] = gangdata[g.key] or { bank = 0, leader = nil } end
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
            "Добро пожаловать обратно, " .. name .. "!\n\nВведите пароль от аккаунта:", "Войти", "Выход")
    else
        ShowPlayerDialog(id, D.REGISTER, 3, "Регистрация",
            "Аккаунт " .. name .. " не зарегистрирован.\n\nПридумайте пароль (от 4 символов):",
            "Создать", "Выход")
    end
end

local function after_login(id, new)
    local a = acc(id)
    a.last_ip = GetPlayerIP(id)
    SetPlayerMoney(id, a.money)
    apply_spawn(id, a.spawn ~= nil and a.spawn ~= "hospital")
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
    if p.tries >= CFG.max_login_tries then
        Kick(id, "Неверный пароль")
        return
    end
    util.err(id, "Неверный пароль. Осталось попыток: " .. (CFG.max_login_tries - p.tries))
    show_login(id)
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

local function on_house_marker(id, i)
    local a, h = acc(id), houses[i]
    P[id].ctx = i
    if not h.owner then
        ShowPlayerDialog(id, D.HOUSE_BUY, 0, "Дом продаётся", house_info(i), "Купить", "Отмена")
    elseif h.owner == a.name then
        ShowPlayerDialog(id, D.HOUSE_MENU, 2, h.name or "Мой дом",
            "Отдохнуть (100 HP)\nПоявляться здесь после смерти\nПродать государству за "
            .. util.money(h.price * CFG.sell_back), "Выбрать", "Закрыть")
    else
        ShowPlayerDialog(id, D.NONE, 0, "Дом", house_info(i), "OK", "")
    end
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

local function biz_shop(id, i)
    local b = businesses[i]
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
local function show_stats(id)
    local a = acc(id)
    local g = gang_of(a)
    local own_biz
    for _, b in ipairs(businesses) do if b.owner == a.name then own_biz = b.name end end
    ShowPlayerDialog(id, D.STATS, 0, "Статистика " .. a.name, string.format(
        "Деньги: %s\nВремя в игре: %d мин.\nДом: %s\nБизнес: %s\nБанда: %s\nКурьер: навык %d, доставок %d\nАдмин: %d",
        util.money(a.money), a.minutes or 0,
        (a.house and houses[a.house] and houses[a.house].owner == a.name) and houses[a.house].name or "нет",
        own_biz or "нет", g and (g.name .. " — " .. GANG_RANKS[a.gang_rank or 1]) or "нет",
        a.job_skill or 0, a.deliveries or 0, a.admin or 0), "OK", "")
end

local HELP = [[Основное:
/menu — меню игрока   /stats — статистика
/pay [id] [сумма] — передать деньги
/me [действие]   /b [текст] — OOC-чат
/f [текст] — чат банды   /gang — инфо о банде
/spawn — где появляться после смерти

Дома и бизнесы: подойдите к зелёной/жёлтой метке.
Работа курьером: гараж Джоуи в Трентоне (жёлтая метка).
Банды: штабы Мафии Леоне (Сент-Маркс), Триад (Чайна-таун),
Диабло (Хепберн-Хайтс) — красные метки.
Каждые ]] .. CFG.payday_minutes .. [[ минут — PayDay: зарплата, доход, налоги.]]

local function show_menu(id)
    ShowPlayerDialog(id, D.MENU, 2, "Меню игрока",
        "Статистика\nПомощь\nМесто появления\nМоя банда\nРабота курьером (статус)", "Выбрать", "Закрыть")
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

admin_cmds.ahelp = { 1, function(id)
    ShowPlayerDialog(id, D.NONE, 0, "Команды администратора",
        "1: /goto [id]  /gethere [id]  /kick [id] [причина]  /tp [x] [y] [z]  /pos\n"
        .. "2: /givemoney [id] [сумма]  /setmoney [id] [сумма]  /sethp [id] [hp]\n"
        .. "3: /addhouse [цена] [название]  /addbiz [тип] [цена] [название]\n"
        .. "    /setleader [id] [банда 1-3]  /makeadmin [id] [уровень]  /payday  /save\n"
        .. "Типы бизнеса: club food spray ammo bomb", "OK", "")
end }
admin_cmds.pos = { 1, function(id)
    local x, y, z = GetPlayerPos(id)
    if x then util.info(id, string.format("Позиция: %.2f %.2f %.2f", x, y, z)) end
end }
admin_cmds["goto"] = { 1, function(id, args)
    local t = tonumber(args[1])
    local x, y, z = GetPlayerPos(t or -1)
    if not x then return util.err(id, "/goto [id]") end
    SetPlayerPos(id, x + 1, y, z, 0)
end }
admin_cmds.gethere = { 1, function(id, args)
    local t = tonumber(args[1])
    local x, y, z = GetPlayerPos(id)
    if not t or not acc(t) or not x then return util.err(id, "/gethere [id]") end
    SetPlayerPos(t, x + 1, y, z, 0)
end }
admin_cmds.tp = { 1, function(id, args)
    local x, y, z = tonumber(args[1]), tonumber(args[2]), tonumber(args[3])
    if not x or not y then return util.err(id, "/tp [x] [y] [z]") end
    SetPlayerPos(id, x, y, z or -100, 0)
end }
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
    print("RP mode: " .. #houses .. " houses, " .. #businesses .. " businesses, " .. #GANGS .. " gangs")
end

function OnGameModeExit() util.flush(true) end

function OnTick(ms) util.tick(ms) end

function OnPlayerConnect(id)
    if IsPlayerBot(id) then return end
    P[id] = { name = GetPlayerName(id), logged = false, tries = 0 }
    util.msg(id, C.WHITE, "Добро пожаловать на GTA3MP Role Play!")
    show_login(id)
end

function OnPlayerDisconnect(id, reason)
    local p = P[id]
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
    local g = gang_of(acc(id))
    local tag = g and ("[" .. g.name .. "] ") or ""
    SendClientMessageToAll(C.WHITE, tag .. acc(id).name .. "[" .. id .. "]: " .. text)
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
    if dialog == D.LOGIN then
        if not response then return Kick(id, "Отказ от входа") end
        return do_login(id, input)
    elseif dialog == D.REGISTER then
        if not response then return Kick(id, "Отказ от регистрации") end
        return do_register(id, input)
    end
    if not p.logged or not response then return end
    local a = p.acc

    if dialog == D.MENU then
        if item == 0 then show_stats(id)
        elseif item == 1 then cmds.help(id)
        elseif item == 2 then show_spawn(id)
        elseif item == 3 then gang_info(id)
        elseif item == 4 then
            util.info(id, p.delivery and ("Доставка: " .. p.delivery[1]) or "Вы не на смене. Гараж Джоуи, Трентон.")
        end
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
        buy_house(id, p.ctx)
    elseif dialog == D.HOUSE_MENU then
        if item == 0 then SetPlayerHealth(id, 100); util.msg(id, C.GREEN, "Вы отдохнули")
        elseif item == 1 then a.spawn = "house"; util.dirty("accounts"); apply_spawn(id, false); util.info(id, "Готово")
        elseif item == 2 then sell_house(id) end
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
    if m == M_JOB then job_menu(id)
    elseif m == M_DELIVERY then if P[id].delivery then job_delivered(id) end
    elseif m > M_HOUSE and m <= M_HOUSE + #houses then on_house_marker(id, m - M_HOUSE)
    elseif m > M_BIZ and m <= M_BIZ + #businesses then on_biz_marker(id, m - M_BIZ)
    elseif m > M_GANG and m <= M_GANG + #GANGS then on_gang_marker(id, m - M_GANG)
    end
end

function OnPlayerDeath(id)
    local a = acc(id)
    if not a then return end
    local loss = math.min(a.money, 100)
    if loss > 0 then
        give_money(id, -loss)
        util.msg(id, C.RED, "Вы погибли. Лечение стоило " .. util.money(loss))
    end
    apply_spawn(id, false)
end

function OnPlayerSpawn(id)
    if not acc(id) then return end
    SetPlayerMoney(id, acc(id).money)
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
