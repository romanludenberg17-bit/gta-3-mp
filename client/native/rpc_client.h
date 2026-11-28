/*
 * Server RPCs on the client: money, position, health, wanted level, markers
 * (radar blips + enter/leave detection), spawn point, dialogs and game text
 * (shown by the Java side), death/spawn notifications.
 *
 * rpcc_on_rpc() runs on whichever thread ticks the network (game thread or the
 * keep-alive thread) and only records requests; rpcc_frame() applies them on
 * the game thread. Both run under g_tick_mu.
 */
#ifndef GTA3MP_RPC_CLIENT_H
#define GTA3MP_RPC_CLIENT_H

#include <stddef.h>
#include <stdint.h>

void rpcc_on_rpc(const uint8_t *data, size_t len);
void rpcc_on_session(int started);
/* game thread, every frame while online; `ped` may be NULL */
void rpcc_frame(void *ped, uint64_t now);
/* world reloaded (new player ped): radar blips are gone */
void rpcc_world_reset(void);

/* UI events for Java, '\x1f'-separated:
 *   "D" id style title text button1 button2   (dialog)
 *   "T" ms style text                          (game text)
 * Returns 0 if there is none. */
int  rpcc_poll_ui(char *out, size_t cap);
void rpcc_dialog_response(int id, int button, int item, const char *text);
/* skin id the local player currently wears (sent in SYNC) */
int  rpcc_local_skin(void);
/* global marker the player stands in (-1 = none) and its "Действие" button */
int  rpcc_marker_prompt(void);
/* own car / showroom requests (RPC_S_SPAWN_CAR, RPC_S_DEALER), taken on the game thread */
typedef struct { int model; float x, y, z, h; int c1, c2, warp; } car_req;
#define DEALER_MAX 60
typedef struct {
    int   dialog, n;
    float car[4], cam[3];
    int   model[DEALER_MAX];
} dealer_req;
int  rpcc_take_car_request(car_req *out);
int  rpcc_take_dealer(dealer_req *out);    /* 1 = open (n > 0) or close (n == 0) */
/* implemented in main.c */
#include "../../shared/reliable.h"
void mp_apply_hit(void *ped, int attacker, int weapon, float dmg, int piece);
void mp_death_info(void *ped, rpc_w *w);
void rpcc_marker_action(void);

#endif
