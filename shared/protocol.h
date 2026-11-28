/*
 * GTA3MP network protocol (UDP, little-endian, packed structs).
 *
 * Shared by the Android client (client/native) and the dedicated server
 * (server/). Bump GTA3MP_PROTO_VERSION on every incompatible change.
 *
 * Reliability model (kept deliberately simple):
 *   - SYNC packets are unreliable and sent ~20 times per second;
 *     only the newest one (by seq) is applied.
 *   - The server broadcasts a full ROSTER (id + nick + model) every second,
 *     so joins/leaves self-heal even if JOIN/LEAVE notifications are lost.
 *   - CHAT is reliable: the sender repeats the packet until it receives
 *     a CHAT_ACK with the same msg_id; receivers drop duplicates.
 */
#ifndef GTA3MP_PROTOCOL_H
#define GTA3MP_PROTOCOL_H

#include <stdint.h>

#define GTA3MP_PROTO_MAGIC    0x4D33u      /* "3M" */
#define GTA3MP_PROTO_VERSION  1
#define GTA3MP_DEFAULT_PORT   7777
#define GTA3MP_MAX_PLAYERS    32
#define GTA3MP_NICK_LEN       24           /* including NUL */
#define GTA3MP_CHAT_LEN       128          /* including NUL */
#define GTA3MP_SERVER_ID      0xFF         /* "from" id of server messages */

#define GTA3MP_SYNC_HZ        20
#define GTA3MP_TIMEOUT_MS     10000
#define GTA3MP_ROSTER_MS      1000

enum {
    /* client -> server */
    PKT_C_JOIN      = 1,
    PKT_C_SYNC      = 2,
    PKT_C_CHAT      = 3,
    PKT_C_LEAVE     = 4,
    PKT_C_CHAT_ACK  = 5,

    /* server -> client */
    PKT_S_WELCOME   = 10,
    PKT_S_DENY      = 11,
    PKT_S_ROSTER    = 12,
    PKT_S_SYNC      = 13,
    PKT_S_CHAT      = 14,
    PKT_S_CHAT_ACK  = 15,
    PKT_S_KICK      = 16,
};

enum {
    DENY_VERSION    = 1,
    DENY_FULL       = 2,
    DENY_BAD_NICK   = 3,
};

/* Ped move states, numerically equal to the game's eMoveState. */
enum {
    MP_MOVE_NONE   = 0,
    MP_MOVE_STILL  = 1,
    MP_MOVE_TURN_L = 2,
    MP_MOVE_TURN_R = 3,
    MP_MOVE_WALK   = 4,
    MP_MOVE_JOG    = 5,
    MP_MOVE_RUN    = 6,
    MP_MOVE_SPRINT = 7,
};

/* mp_state.flags */
#define MP_FLAG_IN_VEHICLE  0x01
#define MP_FLAG_DEAD        0x02
#define MP_FLAG_PAUSED      0x04

#pragma pack(push, 1)

typedef struct {
    uint16_t magic;      /* GTA3MP_PROTO_MAGIC */
    uint8_t  type;       /* PKT_* */
} mp_hdr;

/* Player state carried by SYNC packets (40 bytes). */
typedef struct {
    float    pos[3];
    float    vel[3];     /* metres per game step (game's m_vecMoveSpeed units) */
    float    heading;    /* radians, game's m_fRotationCur */
    uint8_t  move_state; /* MP_MOVE_* */
    uint8_t  health;     /* 0..255 (clamped) */
    uint8_t  armour;
    uint8_t  weapon;     /* eWeaponType of the current weapon */
    uint16_t model;      /* model index */
    uint8_t  flags;      /* MP_FLAG_* */
    uint8_t  reserved;
    uint32_t reserved2;
} mp_state;

typedef struct {
    mp_hdr   h;
    uint16_t version;
    uint16_t model;
    char     nick[GTA3MP_NICK_LEN];
} pkt_c_join;

typedef struct {
    mp_hdr   h;
    uint32_t seq;
    mp_state st;
} pkt_c_sync;

typedef struct {
    mp_hdr   h;
    uint32_t msg_id;
    char     text[GTA3MP_CHAT_LEN];
} pkt_c_chat;

typedef struct {
    mp_hdr   h;
    uint32_t msg_id;
} pkt_chat_ack;             /* used for both PKT_C_CHAT_ACK and PKT_S_CHAT_ACK */

typedef struct {
    mp_hdr   h;
} pkt_c_leave;

typedef struct {
    mp_hdr   h;
    uint8_t  your_id;
    uint8_t  max_players;
    char     server_name[32];
} pkt_s_welcome;

typedef struct {
    mp_hdr   h;
    uint8_t  reason;     /* DENY_* */
} pkt_s_deny;

typedef struct {
    uint8_t  id;
    uint16_t model;
    char     nick[GTA3MP_NICK_LEN];
} mp_roster_entry;

typedef struct {
    mp_hdr   h;
    uint8_t  count;
    mp_roster_entry e[GTA3MP_MAX_PLAYERS];   /* only `count` entries are sent */
} pkt_s_roster;

typedef struct {
    mp_hdr   h;
    uint8_t  id;
    uint32_t seq;
    mp_state st;
} pkt_s_sync;

typedef struct {
    mp_hdr   h;
    uint32_t msg_id;     /* per-receiver sequence, acked with PKT_C_CHAT_ACK */
    uint8_t  from;       /* player id or GTA3MP_SERVER_ID */
    char     text[GTA3MP_CHAT_LEN];
} pkt_s_chat;

typedef struct {
    mp_hdr   h;
    char     reason[64];
} pkt_s_kick;

#pragma pack(pop)

/* Compile-time layout checks (C11). */
_Static_assert(sizeof(mp_hdr) == 3, "mp_hdr");
_Static_assert(sizeof(mp_state) == 40, "mp_state");
_Static_assert(sizeof(pkt_c_join) == 3 + 4 + GTA3MP_NICK_LEN, "pkt_c_join");
_Static_assert(sizeof(mp_roster_entry) == 3 + GTA3MP_NICK_LEN, "roster entry");

#define ROSTER_PKT_SIZE(n) (sizeof(mp_hdr) + 1 + (n) * sizeof(mp_roster_entry))
#define CHAT_PKT_SIZE(len) (sizeof(pkt_s_chat) - GTA3MP_CHAT_LEN + (len) + 1)

static inline void mp_hdr_init(mp_hdr *h, uint8_t type)
{
    h->magic = GTA3MP_PROTO_MAGIC;
    h->type = type;
}

/* Nick validation shared by client and server: 3..23 printable ASCII,
 * no spaces. Returns 1 if valid. */
static inline int mp_nick_valid(const char *n)
{
    int len = 0;
    for (; n[len]; len++) {
        unsigned char c = (unsigned char)n[len];
        if (len >= GTA3MP_NICK_LEN - 1 || c < 0x21 || c > 0x7e)
            return 0;
    }
    return len >= 3;
}

#endif
