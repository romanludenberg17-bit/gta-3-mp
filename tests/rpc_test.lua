-- server side of test_client's RPC check
function OnPlayerConnect(id)
    if GetPlayerName(id) ~= "Tester" then return end
    SetPlayerMoney(id, 1234)
    CreateMarker(5, 10, 20, 30, 2.0, 1, 17, 0)
    SetPlayerMarker(id, 401, 10, 20, 30, 2.0)
    SetPlayerRole(id, 2)
    ShowPlayerDialog(id, 7, 2, "Список", "один\nдва", "OK", "Нет")
    GameText(id, "Привет", 1500, 0)
    SetPlayerSkin(id, 47)
end
function OnPlayerEnterMarker(id, m) SendClientMessage(id, 0x00FF00FF, "entered " .. m) end
function OnDialogResponse(id, d, resp, item, text)
    SendClientMessage(id, 0xFFFFFFFF, string.format("dlg %d %s %d %s", d, tostring(resp), item, text))
end
function OnPlayerCommand(id, cmd)
    if cmd == "/tp" then SetPlayerPos(id, 100, 200, 15, 90) end
    if cmd == "/hp" then SetPlayerHealth(id, 55, 40) end
    if cmd == "/regular" then SetPlayerSkin(id, 1) end
    if cmd == "/gun" then GivePlayerWeapon(id, 2, 45) end
    if cmd == "/myskin" then SendClientMessage(id, -1, "skin " .. tostring(GetPlayerSkin(id))) end
end
function OnPlayerDeath(id, killer, weapon)
    SendClientMessage(id, -1, string.format("you died killer=%d weapon=%d", killer, weapon))
    for _, w in ipairs(GetPlayerDeathWeapons(id)) do
        SendClientMessage(id, -1, string.format("carried %d %d", w[1], w[2]))
    end
end
function OnPlayerDamage(victim, attacker, weapon, amount)
    SendClientMessage(-1, -1, string.format("dmg %s<-%s w%d %.0f", GetPlayerName(victim), GetPlayerName(attacker), weapon, amount))
    return true
end
function OnPlayerSpawn(id) SendClientMessage(id, -1, "spawned") end
