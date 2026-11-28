/* Server core API used by the Lua scripting layer (script.c). */
#ifndef GTA3MP_SERVER_H
#define GTA3MP_SERVER_H

#include <stddef.h>
#include <stdint.h>

#include "../shared/protocol.h"

void        logf_(const char *fmt, ...);
uint64_t    srv_now(void);
int         srv_max_players(void);
int         srv_connected(int id);          /* 1 if the slot holds a player (or the bot) */
int         srv_is_bot(int id);
const char *srv_nick(int id);
const char *srv_ip(int id);
const mp_state *srv_state(int id);          /* NULL until the first SYNC */
/* reliable RPC to one player (id >= 0) or all (id < 0) */
void        srv_rpc(int id, const void *data, size_t len);
void        srv_chat(int to, uint8_t from, uint32_t color, const char *text);
void        srv_kick(int id, const char *reason);
void        srv_set_role(int id, int role);    /* MP_ROLE_*, shown in the roster */
void        srv_set_world(int id, int world);  /* players only see others in the same world */
int         srv_world(int id);
/* weapons the player carried when it last died (RPC_C_DEATH) */
int         srv_death_weapons(int id, uint8_t *weapon, uint16_t *ammo, int max);

/* global markers: kept by the core and sent to every player that joins */
int         srv_marker_set(int marker_id, float x, float y, float z, float radius,
                           int color, int sprite, int flags);
void        srv_marker_del(int marker_id);
void        srv_send_markers(int to);

/* ---- script.c (implemented there; no-ops when no script is loaded) ---- */
int  script_load(const char *path);
void script_on_connect(int id);
void script_on_disconnect(int id, const char *reason);
int  script_on_text(int id, const char *text);      /* returns 1 to broadcast */
void script_on_command(int id, const char *cmd);
void script_on_dialog(int id, int dialog, int button, int item, const char *input);
void script_on_marker(int id, int marker, int entered);
void script_on_death(int id, int killer, int weapon);
int  script_on_damage(int victim, int attacker, int weapon, float amount); /* 0 = block */
void script_on_spawn(int id);
void script_tick(uint64_t now);
int  script_on_console(const char *line);          /* returns 1 if handled */
void script_shutdown(void);

#endif
