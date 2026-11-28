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
 *   - Everything else (chat, commands, dialogs, money, markers...) is an RPC
 *     on a reliable, ordered channel (shared/reliable.h): PKT_*_REL carries
 *     (seq, rpc id, payload), PKT_*_REL_ACK acknowledges cumulatively.
 */
#ifndef GTA3MP_PROTOCOL_H
#define GTA3MP_PROTOCOL_H

#include <stdint.h>

#define GTA3MP_PROTO_MAGIC    0x4D33u      /* "3M" */
#define GTA3MP_PROTO_VERSION  5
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
    PKT_C_LEAVE     = 4,
    PKT_C_PING      = 8,     /* keep-alive while there is no ped */
    PKT_C_DISCOVER  = 9,     /* LAN broadcast: is a GTA3MP server here? (pkt_discover) */
    PKT_C_REL       = 20,
    PKT_C_REL_ACK   = 21,

    /* server -> client */
    PKT_S_WELCOME   = 10,
    PKT_S_DENY      = 11,
    PKT_S_ROSTER    = 12,
    PKT_S_SYNC      = 13,
    PKT_S_KICK      = 16,
    PKT_S_DISCOVER  = 17,    /* answer to PKT_C_DISCOVER (pkt_discover) */
    PKT_S_REL       = 30,
    PKT_S_REL_ACK   = 31,
};

/* ---- RPCs on the reliable channel (first payload byte) ------------------ */
enum {
    /* client -> server */
    RPC_C_CHAT        = 1,   /* text (a leading '/' makes it a command) */
    RPC_C_DIALOG      = 2,   /* u16 dialog id, u8 button (1 = left), i16 list item, text */
    RPC_C_MARKER_IN   = 3,   /* u16 marker id: the player entered the marker */
    RPC_C_MARKER_OUT  = 4,   /* u16 marker id */
    RPC_C_DEATH       = 5,   /* (empty) the player died / was arrested */
    RPC_C_SPAWN       = 6,   /* (empty) the player (re)spawned in the world */
    RPC_C_HIT         = 7,   /* u8 victim id, u8 weapon, f32 damage, u8 body piece:
                                the local player hurt a remote player (attacker reports) */
    /* RPC_C_DEATH payload (v5): u8 killer id (0xFF = none), u8 weapon,
       u8 n, n x (u8 weapon, u16 ammo) = what the player carried */

    /* server -> client */
    RPC_S_CHAT        = 1,   /* u8 from, u32 colour 0xRRGGBBAA, text */
    RPC_S_DIALOG      = 2,   /* u16 id, u8 style, title\0 text\0 button1\0 button2\0 */
    RPC_S_MONEY       = 3,   /* i32 */
    RPC_S_POS         = 4,   /* f32 x, y, z, heading (degrees) */
    RPC_S_HEALTH      = 5,   /* f32 health, armour */
    RPC_S_MARKER      = 6,   /* u16 id, f32 x, y, z, radius, u8 colour, u8 sprite, u8 flags */
    RPC_S_MARKER_DEL  = 7,   /* u16 id (0xFFFF = all) */
    RPC_S_GAMETEXT    = 8,   /* u16 ms, u8 style (0 big, 1 subtitle), text */
    RPC_S_SPAWNPOINT  = 9,   /* f32 x, y, z, heading */
    RPC_S_WANTED      = 10,  /* u8 level */
    RPC_S_SKIN        = 11,  /* u16 skin id (shared/skins.h) for the local player */
    RPC_S_HIT         = 12,  /* u8 attacker id, u8 weapon, f32 damage, u8 body piece */
    RPC_S_WEAPON      = 13,  /* u8 weapon, u16 ammo: give (adds ammo) */
    RPC_S_RESET_WEAPONS = 14,/* (empty) take all weapons */
    RPC_S_SPAWN_CAR   = 15,  /* u16 model, f32 x, y, z (<= -99: find ground), heading (deg),
                                u8 colour1, colour2, u8 flags (1 = put the player in):
                                the player's own car (the previous one is removed) */
    RPC_S_DEALER      = 16,  /* u16 dialog id, f32 car x, y, z, heading, f32 camera x, y, z,
                                u8 n, n x (u16 model, i32 price, name\0); n = 0 closes.
                                The client shows a 3D preview; the choice comes back as a
                                dialog response (button 1 = buy, listitem = index) */
};

/* dialog styles (SA-MP compatible numbering) */
enum { DIALOG_MSGBOX = 0, DIALOG_INPUT = 1, DIALOG_LIST = 2, DIALOG_PASSWORD = 3 };

/* marker colours = GTA III radar trace colours, sprites = eRadarSprite */
enum { MARKER_RED = 0, MARKER_GREEN = 1, MARKER_BLUE = 2, MARKER_WHITE = 3, MARKER_YELLOW = 4 };
#define MARKER_FLAG_NO_3D   0x01   /* radar blip only */
#define MARKER_FLAG_NO_BLIP 0x02   /* 3D marker only */
#define MARKER_FLAG_AUTO    0x04   /* global marker that triggers by walking in (pickups) */

#define GTA3MP_REL_PAYLOAD  4000   /* max RPC size incl. the id byte (split into fragments) */
#define GTA3MP_REL_FRAG     900    /* max bytes per UDP packet: mobile networks drop big ones */

enum {
    DENY_VERSION    = 1,
    DENY_FULL       = 2,
    DENY_BAD_NICK   = 3,
    DENY_NICK_IN_USE = 4,  /* the nick is still connected: the client keeps retrying */
    DENY_NICK_WORD  = 5,   /* the nick contains a forbidden word */
};

/* kick reason that asks the client to rejoin at once (server-side resync) */
#define GTA3MP_KICK_REJOIN "@rejoin"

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
#define MP_FLAG_FIRING      0x08   /* the weapon is firing (remote shots are drawn) */
#define MP_FLAG_PASSENGER   0x10   /* in vehicle as passenger of player veh_owner */
#define MP_FLAG_WRECKED     0x20   /* the vehicle blew up */

/* mp_state.veh_type */
enum { MP_VEH_NONE = 0, MP_VEH_CAR = 1, MP_VEH_BOAT = 2, MP_VEH_OTHER = 3 };

#pragma pack(push, 1)

typedef struct {
    uint16_t magic;      /* GTA3MP_PROTO_MAGIC */
    uint8_t  type;       /* PKT_* */
} mp_hdr;

/* Player state carried by SYNC packets (88 bytes). In a vehicle pos/vel are
 * the vehicle's. */
typedef struct {
    float    pos[3];
    float    vel[3];     /* metres per game step (game's m_vecMoveSpeed units) */
    float    heading;    /* radians, game's m_fRotationCur */
    uint8_t  move_state; /* MP_MOVE_* */
    uint8_t  health;     /* 0..255 (clamped) */
    uint8_t  armour;
    uint8_t  weapon;     /* eWeaponType of the current weapon */
    uint16_t model;      /* skin id (shared/skins.h) */
    uint8_t  flags;      /* MP_FLAG_* */
    uint8_t  wanted;     /* police stars 0..6 */
    uint16_t ammo;       /* ammo of the current weapon */
    uint8_t  seat;       /* passenger: seat index */
    uint8_t  veh_owner;  /* passenger: id of the driving player (0xFF = not a player's car) */
    uint16_t veh_model;  /* vehicle model index (0 = on foot) */
    uint8_t  veh_col[2];
    float    veh_right[3];   /* vehicle orientation */
    float    veh_fwd[3];
    float    veh_turn[3];    /* m_vecTurnSpeed */
    float    veh_health;
    int8_t   aim[3];         /* aim direction * 127 (camera front) */
    uint8_t  veh_type;       /* MP_VEH_* */
} mp_state;

typedef struct {
    mp_hdr   h;
    uint16_t version;
    uint16_t model;
    char     nick[GTA3MP_NICK_LEN];
    uint32_t session;    /* random per (re)connect: a new value = new session */
} pkt_c_join;

typedef struct {
    mp_hdr   h;
    uint32_t seq;
    mp_state st;
} pkt_c_sync;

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
    uint8_t  role;       /* MP_ROLE_* (nametag colour / crown) */
    char     nick[GTA3MP_NICK_LEN];
} mp_roster_entry;

enum { MP_ROLE_PLAYER = 0, MP_ROLE_ADMIN = 1, MP_ROLE_OWNER = 2 };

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
    uint32_t seq;
    uint16_t len;
    uint8_t  data[GTA3MP_REL_FRAG];       /* only (len & 0x7fff) bytes are sent */
} pkt_rel;

typedef struct {
    mp_hdr   h;
    uint32_t ack;        /* every seq <= ack has been delivered */
} pkt_rel_ack;

typedef struct {
    mp_hdr   h;
    char     reason[64];
} pkt_s_kick;

/* LAN discovery: a player in the server's own Wi-Fi who types the public IP
 * often cannot reach it (routers without NAT loopback); the client then asks
 * the LAN and switches to the local address of the same server. */
typedef struct {
    mp_hdr   h;
    uint32_t nonce;
    uint16_t port;
    char     name[32];
    char     public_ip[16];  /* server's internet address if known ("" otherwise) */
} pkt_discover;

#pragma pack(pop)

/* Compile-time layout checks (C11). */
_Static_assert(sizeof(mp_hdr) == 3, "mp_hdr");
_Static_assert(sizeof(mp_state) == 88, "mp_state");
_Static_assert(sizeof(pkt_c_join) == 3 + 4 + GTA3MP_NICK_LEN + 4, "pkt_c_join");
_Static_assert(sizeof(mp_roster_entry) == 4 + GTA3MP_NICK_LEN, "roster entry");

#define ROSTER_PKT_SIZE(n) (sizeof(mp_hdr) + 1 + (n) * sizeof(mp_roster_entry))
#define REL_PKT_SIZE(len)  (sizeof(mp_hdr) + 4 + 2 + (len))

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

/* forbidden words in nicks (also leetspeak: 0=o 1=i 3=e 4=a 5=s 7=t @=a $=s) */
static inline int mp_nick_bad_word(const char *n)
{
    static const char *const BAD[] = {
        "fuck", "shit", "bitch", "cunt", "nigg", "whore", "faggot", "dick", "pussy", "porn",
        "pidor", "pidar", "pidr", "huy", "hui", "xuy", "xyu", "huesos", "blya", "blyat", "blyad",
        "suka", "cyka", "ebat", "eban", "eblan", "ebal", "yeban", "pizd", "pizda", "mudak", "mudil",
        "gandon", "zalup", "dolbaeb", "dolboeb", "shlyuh", "shluh", "gondon", "huila", "xuila",
        "hitler", "nazi", "server", "gta3mp", NULL};
    char low[GTA3MP_NICK_LEN];
    int i = 0;
    for (; n[i] && i < GTA3MP_NICK_LEN - 1; i++) {
        char c = n[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        switch (c) {
        case '0': c = 'o'; break;
        case '1': c = 'i'; break;
        case '3': c = 'e'; break;
        case '4': case '@': c = 'a'; break;
        case '5': case '$': c = 's'; break;
        case '7': c = 't'; break;
        }
        low[i] = c;
    }
    low[i] = 0;
    for (int k = 0; BAD[k]; k++) {
        const char *w = BAD[k];
        for (const char *p = low; *p; p++) {
            int j = 0;
            while (w[j] && p[j] == w[j]) j++;
            if (!w[j]) return 1;
        }
    }
    return 0;
}

#endif
