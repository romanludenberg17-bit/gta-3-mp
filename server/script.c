/*
 * Lua scripting for the GTA3MP server (game modes in gamemodes/<name>/main.lua).
 *
 * Natives (SA-MP style):
 *   SendClientMessage(id, color, text)      SendClientMessageToAll(color, text)
 *   ShowPlayerDialog(id, dialogid, style, title, text, button1, button2)
 *   SetPlayerMoney(id, amount)              SetPlayerPos(id, x, y, z, heading)
 *   SetPlayerHealth(id, health, armour)     SetPlayerSpawn(id, x, y, z, heading)
 *   SetPlayerWanted(id, level)              GameText(id, text, ms, style)  (id -1 = all)
 *   SetPlayerSkin(id, skin)                 GetPlayerSkin(id) -> skin id (shared/skins.h)
 *   SetPlayerRole(id, role)  (0 player, 1 admin = red nick, 2 owner = gold nick + crown)
 *   SetPlayerWorld(id, world) GetPlayerWorld(id)  (players see each other only in the same world)
 *   CreateMarker(id, x, y, z, radius, color, sprite, flags)   DestroyMarker(id)   (0..399, everyone)
 *   SetPlayerMarker(playerid, id, x, y, z, radius, color, sprite, flags)  (400..511, one player)
 *   RemovePlayerMarker(playerid, id)        (z <= -99: the client finds the ground)
 *   GetPlayerName(id)  GetPlayerIP(id)  IsPlayerConnected(id)  IsPlayerBot(id)
 *   GetPlayerPos(id) -> x, y, z | nil       GetPlayerHealth(id) -> health, armour | nil
 *   GetMaxPlayers()  GetTickCount()  Kick(id, reason)  Hash(text) -> sha256 hex
 *   print(...) -> server log
 * Callbacks (global functions, all optional):
 *   OnGameModeInit()  OnGameModeExit()  OnTick(ms)
 *   OnPlayerConnect(id)  OnPlayerDisconnect(id, reason)
 *   OnPlayerText(id, text) -> false blocks the message   OnPlayerCommand(id, cmdtext)
 *   OnDialogResponse(id, dialogid, response, listitem, inputtext)
 *   OnPlayerEnterMarker(id, markerid)  OnPlayerLeaveMarker(id, markerid)
 *   OnPlayerDeath(id, killerid, weapon)  (killerid -1 = nobody)   OnPlayerSpawn(id)
 *   OnPlayerDamage(victim, attacker, weapon, amount) -> false blocks the hit
 *   OnConsoleCommand(line) -> true if handled
 * Combat natives:
 *   GivePlayerWeapon(id, weapon, ammo)  ResetPlayerWeapons(id)  GetPlayerWeapon(id) -> weapon, ammo
 *   GetPlayerWanted(id)  GetPlayerVehicle(id) -> model (0 = on foot), passenger(bool)
 *   GetPlayerDeathWeapons(id) -> { {weapon, ammo}, ... } carried at the last death
 *   CreateMarker(..., flags = 4): a pickup everybody can walk into (no action button)
 *   SpawnPlayerCar(id, model, x, y, z, heading, col1, col2, put_in)  (the player's own car)
 *   ShowCarDealer(id, dialogid, {x, y, z, h}, {cx, cy, cz}, { {model, price, name}, ... })
 *     3D showroom on the client; OnDialogResponse(id, dialogid, buy, index, "")
 */
#include "server.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../shared/reliable.h"
#include "lua/lauxlib.h"
#include "lua/lua.h"
#include "lua/lualib.h"

static lua_State *L;

/* ---- SHA-256 ------------------------------------------------------------ */
typedef struct { uint32_t h[8]; uint64_t len; uint8_t buf[64]; size_t n; } sha256_t;
static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
static void sha_block(sha256_t *s, const uint8_t *p)
{
    uint32_t w[64], a, b, c, d, e, f, g, h;
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3]; e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
    s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}
static void sha256_hex(const void *data, size_t len, char out[65])
{
    sha256_t s = {{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19},
                  0, {0}, 0};
    const uint8_t *p = data;
    s.len = (uint64_t)len * 8;
    while (len >= 64) {
        sha_block(&s, p);
        p += 64;
        len -= 64;
    }
    uint8_t last[128] = {0};
    memcpy(last, p, len);
    last[len] = 0x80;
    size_t total = len + 1 + 8 <= 64 ? 64 : 128;
    for (int i = 0; i < 8; i++)
        last[total - 1 - i] = (uint8_t)(s.len >> (8 * i));
    sha_block(&s, last);
    if (total == 128)
        sha_block(&s, last + 64);
    for (int i = 0; i < 8; i++)
        snprintf(out + i * 8, 9, "%08x", s.h[i]);
}

/* ---- natives ------------------------------------------------------------ */
static int pid(lua_State *l, int i)
{
    return (int)luaL_checkinteger(l, i);
}

static uint32_t color_arg(lua_State *l, int i)
{
    return (uint32_t)(luaL_checkinteger(l, i) & 0xFFFFFFFF);
}

static int l_SendClientMessage(lua_State *l)
{
    srv_chat(pid(l, 1), GTA3MP_SERVER_ID, color_arg(l, 2), luaL_checkstring(l, 3));
    return 0;
}

static int l_SendClientMessageToAll(lua_State *l)
{
    srv_chat(-1, GTA3MP_SERVER_ID, color_arg(l, 1), luaL_checkstring(l, 2));
    return 0;
}

static int l_ShowPlayerDialog(lua_State *l)
{
    rpc_w w;
    rpc_begin(&w, RPC_S_DIALOG);
    rpc_u16(&w, (uint16_t)luaL_checkinteger(l, 2));
    rpc_u8(&w, (uint8_t)luaL_checkinteger(l, 3));
    rpc_str(&w, luaL_checkstring(l, 4));
    rpc_str(&w, luaL_checkstring(l, 5));
    rpc_str(&w, luaL_optstring(l, 6, "OK"));
    rpc_str(&w, luaL_optstring(l, 7, ""));
    srv_rpc(pid(l, 1), w.buf, w.n);
    return 0;
}

static int l_SetPlayerMoney(lua_State *l)
{
    rpc_w w;
    rpc_begin(&w, RPC_S_MONEY);
    rpc_i32(&w, (int32_t)luaL_checkinteger(l, 2));
    srv_rpc(pid(l, 1), w.buf, w.n);
    return 0;
}

static int send_xyzh(lua_State *l, uint8_t rpc)
{
    rpc_w w;
    rpc_begin(&w, rpc);
    rpc_f32(&w, (float)luaL_checknumber(l, 2));
    rpc_f32(&w, (float)luaL_checknumber(l, 3));
    rpc_f32(&w, (float)luaL_checknumber(l, 4));
    rpc_f32(&w, (float)luaL_optnumber(l, 5, 0));
    srv_rpc(pid(l, 1), w.buf, w.n);
    return 0;
}
static int l_SetPlayerPos(lua_State *l) { return send_xyzh(l, RPC_S_POS); }
static int l_SetPlayerSpawn(lua_State *l) { return send_xyzh(l, RPC_S_SPAWNPOINT); }

static int l_SetPlayerHealth(lua_State *l)
{
    rpc_w w;
    rpc_begin(&w, RPC_S_HEALTH);
    rpc_f32(&w, (float)luaL_checknumber(l, 2));
    rpc_f32(&w, (float)luaL_optnumber(l, 3, -1));
    srv_rpc(pid(l, 1), w.buf, w.n);
    return 0;
}

static int l_SetPlayerWanted(lua_State *l)
{
    rpc_w w;
    rpc_begin(&w, RPC_S_WANTED);
    rpc_u8(&w, (uint8_t)luaL_checkinteger(l, 2));
    srv_rpc(pid(l, 1), w.buf, w.n);
    return 0;
}

static int l_SetPlayerSkin(lua_State *l)
{
    rpc_w w;
    rpc_begin(&w, RPC_S_SKIN);
    rpc_u16(&w, (uint16_t)luaL_checkinteger(l, 2));
    srv_rpc(pid(l, 1), w.buf, w.n);
    return 0;
}

static int l_GetPlayerSkin(lua_State *l)
{
    const mp_state *s = srv_state(pid(l, 1));
    if (!s)
        return 0;
    lua_pushinteger(l, s->model);
    return 1;
}

static int l_SetPlayerRole(lua_State *l)
{
    srv_set_role(pid(l, 1), (int)luaL_checkinteger(l, 2));
    return 0;
}

static int l_SetPlayerWorld(lua_State *l)
{
    srv_set_world(pid(l, 1), (int)luaL_checkinteger(l, 2));
    return 0;
}

static int l_GetPlayerWorld(lua_State *l)
{
    lua_pushinteger(l, srv_world(pid(l, 1)));
    return 1;
}

static int l_GameText(lua_State *l)
{
    rpc_w w;
    rpc_begin(&w, RPC_S_GAMETEXT);
    rpc_u16(&w, (uint16_t)luaL_optinteger(l, 3, 3000));
    rpc_u8(&w, (uint8_t)luaL_optinteger(l, 4, 0));
    rpc_str(&w, luaL_checkstring(l, 2));
    srv_rpc(pid(l, 1), w.buf, w.n);
    return 0;
}

static int l_CreateMarker(lua_State *l)
{
    luaL_argcheck(l, luaL_checkinteger(l, 1) >= 0 && luaL_checkinteger(l, 1) < 400, 1,
                  "global marker ids are 0..399");
    int r = srv_marker_set(pid(l, 1), (float)luaL_checknumber(l, 2), (float)luaL_checknumber(l, 3),
                           (float)luaL_checknumber(l, 4), (float)luaL_optnumber(l, 5, 1.5),
                           (int)luaL_optinteger(l, 6, 4), (int)luaL_optinteger(l, 7, 0),
                           (int)luaL_optinteger(l, 8, 0));
    lua_pushboolean(l, r == 0);
    return 1;
}

static int l_SetPlayerMarker(lua_State *l)
{
    int id = (int)luaL_checkinteger(l, 2);
    luaL_argcheck(l, id >= 400 && id <= 511, 2, "player marker ids are 400..511");
    rpc_w w;
    rpc_begin(&w, RPC_S_MARKER);
    rpc_u16(&w, (uint16_t)id);
    rpc_f32(&w, (float)luaL_checknumber(l, 3));
    rpc_f32(&w, (float)luaL_checknumber(l, 4));
    rpc_f32(&w, (float)luaL_checknumber(l, 5));
    rpc_f32(&w, (float)luaL_optnumber(l, 6, 1.5));
    rpc_u8(&w, (uint8_t)luaL_optinteger(l, 7, 4));
    rpc_u8(&w, (uint8_t)luaL_optinteger(l, 8, 0));
    rpc_u8(&w, (uint8_t)luaL_optinteger(l, 9, 0));
    srv_rpc(pid(l, 1), w.buf, w.n);
    return 0;
}

static int l_RemovePlayerMarker(lua_State *l)
{
    rpc_w w;
    rpc_begin(&w, RPC_S_MARKER_DEL);
    rpc_u16(&w, (uint16_t)luaL_checkinteger(l, 2));
    srv_rpc(pid(l, 1), w.buf, w.n);
    return 0;
}

static int l_DestroyMarker(lua_State *l)
{
    srv_marker_del(pid(l, 1));
    return 0;
}

static int l_GetPlayerName(lua_State *l)
{
    lua_pushstring(l, srv_nick(pid(l, 1)));
    return 1;
}

static int l_GetPlayerIP(lua_State *l)
{
    lua_pushstring(l, srv_ip(pid(l, 1)));
    return 1;
}

static int l_IsPlayerConnected(lua_State *l)
{
    lua_pushboolean(l, srv_connected(pid(l, 1)));
    return 1;
}

static int l_IsPlayerBot(lua_State *l)
{
    lua_pushboolean(l, srv_is_bot(pid(l, 1)));
    return 1;
}

static int l_GetPlayerPos(lua_State *l)
{
    const mp_state *s = srv_state(pid(l, 1));
    if (!s)
        return 0;
    lua_pushnumber(l, s->pos[0]);
    lua_pushnumber(l, s->pos[1]);
    lua_pushnumber(l, s->pos[2]);
    return 3;
}

static int l_GetPlayerHealth(lua_State *l)
{
    const mp_state *s = srv_state(pid(l, 1));
    if (!s)
        return 0;
    lua_pushinteger(l, s->health);
    lua_pushinteger(l, s->armour);
    return 2;
}

static int l_GivePlayerWeapon(lua_State *l)
{
    rpc_w w;
    rpc_begin(&w, RPC_S_WEAPON);
    rpc_u8(&w, (uint8_t)luaL_checkinteger(l, 2));
    lua_Integer a = luaL_optinteger(l, 3, 100);
    rpc_u16(&w, (uint16_t)(a < 0 ? 0 : a > 65535 ? 65535 : a));
    srv_rpc(pid(l, 1), w.buf, w.n);
    return 0;
}

static int l_ResetPlayerWeapons(lua_State *l)
{
    uint8_t b = RPC_S_RESET_WEAPONS;
    srv_rpc(pid(l, 1), &b, 1);
    return 0;
}

static int l_GetPlayerWeapon(lua_State *l)
{
    const mp_state *s = srv_state(pid(l, 1));
    if (!s)
        return 0;
    lua_pushinteger(l, s->weapon);
    lua_pushinteger(l, s->ammo);
    return 2;
}

static int l_GetPlayerWanted(lua_State *l)
{
    const mp_state *s = srv_state(pid(l, 1));
    lua_pushinteger(l, s ? s->wanted : 0);
    return 1;
}

static int l_GetPlayerVehicle(lua_State *l)
{
    const mp_state *s = srv_state(pid(l, 1));
    int in = s && (s->flags & MP_FLAG_IN_VEHICLE);
    lua_pushinteger(l, in ? s->veh_model : 0);
    lua_pushboolean(l, in && (s->flags & MP_FLAG_PASSENGER));
    return 2;
}

static int l_SpawnPlayerCar(lua_State *l)
{
    rpc_w w;
    rpc_begin(&w, RPC_S_SPAWN_CAR);
    rpc_u16(&w, (uint16_t)luaL_checkinteger(l, 2));
    for (int i = 3; i <= 6; i++)
        rpc_f32(&w, (float)luaL_optnumber(l, i, i == 5 ? -100 : 0));
    rpc_u8(&w, (uint8_t)luaL_optinteger(l, 7, 255));
    rpc_u8(&w, (uint8_t)luaL_optinteger(l, 8, 255));
    rpc_u8(&w, lua_toboolean(l, 9) ? 1 : 0);
    srv_rpc(pid(l, 1), w.buf, w.n);
    return 0;
}

static float tnum(lua_State *l, int t, int i, float def)
{
    lua_rawgeti(l, t, i);
    float v = lua_isnumber(l, -1) ? (float)lua_tonumber(l, -1) : def;
    lua_pop(l, 1);
    return v;
}

static int l_ShowCarDealer(lua_State *l)
{
    rpc_w w;
    rpc_begin(&w, RPC_S_DEALER);
    rpc_u16(&w, (uint16_t)luaL_checkinteger(l, 2));
    int n = 0;
    if (lua_istable(l, 3) && lua_istable(l, 4) && lua_istable(l, 5)) {
        for (int i = 1; i <= 4; i++)
            rpc_f32(&w, tnum(l, 3, i, 0));
        for (int i = 1; i <= 3; i++)
            rpc_f32(&w, tnum(l, 4, i, 0));
        n = (int)lua_rawlen(l, 5);
        if (n > 60)
            n = 60;
        rpc_u8(&w, (uint8_t)n);
        for (int i = 1; i <= n; i++) {
            lua_rawgeti(l, 5, i);
            int e = lua_gettop(l);
            rpc_u16(&w, (uint16_t)tnum(l, e, 1, 0));
            rpc_i32(&w, (int32_t)tnum(l, e, 2, 0));
            lua_rawgeti(l, e, 3);
            rpc_str(&w, lua_isstring(l, -1) ? lua_tostring(l, -1) : "?");
            lua_pop(l, 2);
        }
    } else {
        for (int i = 0; i < 7; i++)
            rpc_f32(&w, 0);
        rpc_u8(&w, 0);                     /* close */
    }
    srv_rpc(pid(l, 1), w.buf, w.n);
    return 0;
}

static int l_GetPlayerDeathWeapons(lua_State *l)
{
    uint8_t wt[13];
    uint16_t am[13];
    int n = srv_death_weapons(pid(l, 1), wt, am, 13);
    lua_createtable(l, n, 0);
    for (int i = 0; i < n; i++) {
        lua_createtable(l, 2, 0);
        lua_pushinteger(l, wt[i]);
        lua_rawseti(l, -2, 1);
        lua_pushinteger(l, am[i]);
        lua_rawseti(l, -2, 2);
        lua_rawseti(l, -2, i + 1);
    }
    return 1;
}

static int l_GetMaxPlayers(lua_State *l)
{
    lua_pushinteger(l, srv_max_players());
    return 1;
}

static int l_GetTickCount(lua_State *l)
{
    lua_pushinteger(l, (lua_Integer)srv_now());
    return 1;
}

static int l_Kick(lua_State *l)
{
    srv_kick(pid(l, 1), luaL_optstring(l, 2, "Kicked"));
    return 0;
}

static int l_Hash(lua_State *l)
{
    size_t n;
    const char *s = luaL_checklstring(l, 1, &n);
    char hex[65];
    sha256_hex(s, n, hex);
    lua_pushstring(l, hex);
    return 1;
}

static int l_print(lua_State *l)
{
    char line[2048];
    size_t used = 0;
    int n = lua_gettop(l);
    line[0] = 0;
    for (int i = 1; i <= n; i++) {
        size_t len;
        const char *t = luaL_tolstring(l, i, &len);
        if (i > 1 && used + 1 < sizeof line)
            line[used++] = ' ';
        if (len > sizeof line - 1 - used)
            len = sizeof line - 1 - used;
        memcpy(line + used, t, len);
        used += len;
        line[used] = 0;
        lua_pop(l, 1);
    }
    logf_("[script] %s", line);
    return 0;
}

static const luaL_Reg NATIVES[] = {
    {"SendClientMessage", l_SendClientMessage},
    {"SendClientMessageToAll", l_SendClientMessageToAll},
    {"ShowPlayerDialog", l_ShowPlayerDialog},
    {"SetPlayerMoney", l_SetPlayerMoney},
    {"SetPlayerPos", l_SetPlayerPos},
    {"SetPlayerSpawn", l_SetPlayerSpawn},
    {"SetPlayerHealth", l_SetPlayerHealth},
    {"SetPlayerWanted", l_SetPlayerWanted},
    {"GameText", l_GameText},
    {"SetPlayerSkin", l_SetPlayerSkin},
    {"SetPlayerRole", l_SetPlayerRole},
    {"SetPlayerWorld", l_SetPlayerWorld},
    {"GetPlayerWorld", l_GetPlayerWorld},
    {"GetPlayerSkin", l_GetPlayerSkin},
    {"CreateMarker", l_CreateMarker},
    {"DestroyMarker", l_DestroyMarker},
    {"SetPlayerMarker", l_SetPlayerMarker},
    {"RemovePlayerMarker", l_RemovePlayerMarker},
    {"GetPlayerName", l_GetPlayerName},
    {"GetPlayerIP", l_GetPlayerIP},
    {"IsPlayerConnected", l_IsPlayerConnected},
    {"IsPlayerBot", l_IsPlayerBot},
    {"GetPlayerPos", l_GetPlayerPos},
    {"GetPlayerHealth", l_GetPlayerHealth},
    {"GetMaxPlayers", l_GetMaxPlayers},
    {"GivePlayerWeapon", l_GivePlayerWeapon},
    {"ResetPlayerWeapons", l_ResetPlayerWeapons},
    {"GetPlayerWeapon", l_GetPlayerWeapon},
    {"GetPlayerWanted", l_GetPlayerWanted},
    {"GetPlayerVehicle", l_GetPlayerVehicle},
    {"GetPlayerDeathWeapons", l_GetPlayerDeathWeapons},
    {"SpawnPlayerCar", l_SpawnPlayerCar},
    {"ShowCarDealer", l_ShowCarDealer},
    {"GetTickCount", l_GetTickCount},
    {"Kick", l_Kick},
    {"Hash", l_Hash},
    {"print", l_print},
    {NULL, NULL},
};

/* ---- calling into Lua --------------------------------------------------- */
static int traceback(lua_State *l)
{
    luaL_traceback(l, l, lua_tostring(l, 1), 1);
    return 1;
}

/* push the global function `name`; returns 0 if it does not exist */
static int get_cb(const char *name)
{
    if (!L)
        return 0;
    lua_pushcfunction(L, traceback);
    if (lua_getglobal(L, name) != LUA_TFUNCTION) {
        lua_pop(L, 2);
        return 0;
    }
    return 1;
}

/* call with `nargs` pushed after get_cb; returns the boolean result (default `def`) */
static int call_cb(const char *name, int nargs, int def)
{
    int base = lua_gettop(L) - nargs - 1;          /* traceback handler index */
    int r = def;
    if (lua_pcall(L, nargs, 1, base) != LUA_OK) {
        logf_("[script] error in %s: %s", name, lua_tostring(L, -1));
    } else if (!lua_isnil(L, -1)) {
        r = lua_toboolean(L, -1);
    }
    lua_settop(L, base - 1);
    return r;
}

int script_load(const char *path)
{
    L = luaL_newstate();
    luaL_openlibs(L);
    lua_pushglobaltable(L);
    luaL_setfuncs(L, NATIVES, 0);
    lua_pop(L, 1);
    /* scripts find their modules next to main.lua */
    char dir[512];
    snprintf(dir, sizeof dir, "%s", path);
    char *slash = strrchr(dir, '/');
    char *bslash = strrchr(dir, '\\');
    if (bslash > slash)
        slash = bslash;
    if (slash)
        *slash = 0;
    else
        snprintf(dir, sizeof dir, ".");
    lua_getglobal(L, "package");
    lua_pushfstring(L, "%s/?.lua", dir);
    lua_setfield(L, -2, "path");
    lua_pop(L, 1);
    lua_pushstring(L, dir);
    lua_setglobal(L, "SCRIPT_DIR");
#ifndef GTA3MP_VERSION
#define GTA3MP_VERSION "dev"
#endif
    lua_pushstring(L, GTA3MP_VERSION);
    lua_setglobal(L, "SERVER_VERSION");

    lua_pushcfunction(L, traceback);
    if (luaL_loadfile(L, path) != LUA_OK || lua_pcall(L, 0, 0, -2) != LUA_OK) {
        logf_("[script] cannot load %s: %s", path, lua_tostring(L, -1));
        lua_close(L);
        L = NULL;
        return -1;
    }
    lua_pop(L, 1);
    logf_("[script] loaded %s", path);
    if (get_cb("OnGameModeInit"))
        call_cb("OnGameModeInit", 0, 0);
    return 0;
}

void script_shutdown(void)
{
    if (!L)
        return;
    if (get_cb("OnGameModeExit"))
        call_cb("OnGameModeExit", 0, 0);
    lua_close(L);
    L = NULL;
}

void script_on_connect(int id)
{
    if (get_cb("OnPlayerConnect")) {
        lua_pushinteger(L, id);
        call_cb("OnPlayerConnect", 1, 0);
    }
}

void script_on_disconnect(int id, const char *reason)
{
    if (get_cb("OnPlayerDisconnect")) {
        lua_pushinteger(L, id);
        lua_pushstring(L, reason);
        call_cb("OnPlayerDisconnect", 2, 0);
    }
}

int script_on_text(int id, const char *text)
{
    if (!get_cb("OnPlayerText"))
        return 1;
    lua_pushinteger(L, id);
    lua_pushstring(L, text);
    return call_cb("OnPlayerText", 2, 1);
}

void script_on_command(int id, const char *cmd)
{
    if (!get_cb("OnPlayerCommand")) {
        srv_chat(id, GTA3MP_SERVER_ID, 0xFF6060FFu, "Unknown command");
        return;
    }
    lua_pushinteger(L, id);
    lua_pushstring(L, cmd);
    call_cb("OnPlayerCommand", 2, 0);
}

void script_on_dialog(int id, int dialog, int button, int item, const char *input)
{
    if (get_cb("OnDialogResponse")) {
        lua_pushinteger(L, id);
        lua_pushinteger(L, dialog);
        lua_pushboolean(L, button == 1);
        lua_pushinteger(L, item);
        lua_pushstring(L, input);
        call_cb("OnDialogResponse", 5, 0);
    }
}

void script_on_marker(int id, int marker, int entered)
{
    const char *cb = entered ? "OnPlayerEnterMarker" : "OnPlayerLeaveMarker";
    if (get_cb(cb)) {
        lua_pushinteger(L, id);
        lua_pushinteger(L, marker);
        call_cb(cb, 2, 0);
    }
}

void script_on_death(int id, int killer, int weapon)
{
    if (get_cb("OnPlayerDeath")) {
        lua_pushinteger(L, id);
        lua_pushinteger(L, killer);
        lua_pushinteger(L, weapon);
        call_cb("OnPlayerDeath", 3, 0);
    }
}

int script_on_damage(int victim, int attacker, int weapon, float amount)
{
    if (!get_cb("OnPlayerDamage"))
        return 1;
    lua_pushinteger(L, victim);
    lua_pushinteger(L, attacker);
    lua_pushinteger(L, weapon);
    lua_pushnumber(L, amount);
    return call_cb("OnPlayerDamage", 4, 1);
}

void script_on_spawn(int id)
{
    if (get_cb("OnPlayerSpawn")) {
        lua_pushinteger(L, id);
        call_cb("OnPlayerSpawn", 1, 0);
    }
}

void script_tick(uint64_t now)
{
    static uint64_t next;
    if (now < next)
        return;
    next = now + 100;
    if (get_cb("OnTick")) {
        lua_pushinteger(L, (lua_Integer)now);
        call_cb("OnTick", 1, 0);
    }
}

int script_on_console(const char *line)
{
    if (!get_cb("OnConsoleCommand"))
        return 0;
    lua_pushstring(L, line);
    return call_cb("OnConsoleCommand", 1, 0);
}
