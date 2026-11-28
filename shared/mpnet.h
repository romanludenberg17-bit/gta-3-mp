/*
 * GTA3MP client networking core (portable C, no game dependencies).
 * Used by the Android client and by the host-side test bots.
 *
 * Threading: mpn_tick() and the readers of mpn_remote[] run on the game
 * thread. mpn_configure()/mpn_disconnect()/mpn_send_chat() may be called from
 * any thread (they take a mutex).
 */
#ifndef GTA3MP_MPNET_H
#define GTA3MP_MPNET_H

#include <stddef.h>
#include <stdint.h>
#include "protocol.h"

enum {
    MPN_OFF = 0,        /* not configured / disconnected by user */
    MPN_CONNECTING,     /* sending JOIN, waiting for WELCOME */
    MPN_CONNECTED,
    MPN_DENIED,         /* server refused (see mpn_deny_reason) */
    MPN_KICKED,
    MPN_LOST,           /* no packets for GTA3MP_TIMEOUT_MS, retrying */
};

typedef struct {
    int      used;          /* present in the latest roster */
    char     nick[GTA3MP_NICK_LEN];
    uint16_t model;
    uint8_t  role;          /* MP_ROLE_* */
    int      has_state;
    uint32_t seq;
    mp_state st;            /* newest state */
    mp_state prev;          /* state before it (for interpolation) */
    uint64_t t_st;          /* local time the newest state arrived */
    uint64_t t_prev;
} mpn_remote_t;

#define MPN_CHAT_LINES 8
typedef struct {
    char     text[GTA3MP_NICK_LEN + 512];
    uint64_t t;
    uint8_t  from;
    uint32_t color;      /* 0xRRGGBBAA */
} mpn_chat_line;

extern mpn_remote_t mpn_remote[GTA3MP_MAX_PLAYERS];
extern int  mpn_my_id;
extern uint32_t mpn_tx_count;   /* packets sent since the last (re)connect */
extern uint32_t mpn_rx_count;   /* valid packets received since the last (re)connect */
extern char mpn_server_name[32];
extern int  mpn_deny_reason;
extern char mpn_kick_reason[64];

/* Chat history ring (newest at index (mpn_chat_head-1) mod MPN_CHAT_LINES). */
extern mpn_chat_line mpn_chat[MPN_CHAT_LINES];
extern int mpn_chat_head;
extern int mpn_chat_count;

/* ip must be numeric IPv4 ("1.2.3.4"). Returns 0 on success. */
int  mpn_configure(const char *ip, int port, const char *nick, uint16_t model);
void mpn_disconnect(void);
int  mpn_status(void);
int  mpn_send_chat(const char *text);
/* queue an RPC (first byte = RPC_C_*) on the reliable channel; any thread */
int  mpn_send_rpc(const void *data, size_t len);
/* called (on the ticking thread) for every RPC from the server except RPC_S_CHAT */
extern void (*mpn_rpc_cb)(const uint8_t *data, size_t len);
/* called when a new session starts (WELCOME) and when it ends */
extern void (*mpn_session_cb)(int started);
const char *mpn_status_text(void);

/* Call once per game frame. `local` may be NULL (no player yet). */
void mpn_tick(uint64_t now_ms, const mp_state *local);

/* Optional log hook (default: none). */
extern void (*mpn_log)(const char *fmt, ...);

#endif
