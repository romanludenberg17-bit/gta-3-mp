/*
 * GTA3MP dedicated server.
 *
 *   cc -O2 -o gta3mp-server server/gta3mp_server.c server/upnp.c server/script.c server/lua/[all].c -lm -lpthread
 *   x86_64-w64-mingw32-gcc -O2 -static -o gta3mp-server.exe server/gta3mp_server.c \
 *       server/upnp.c -lws2_32
 *   ./gta3mp-server [-p port] [-n "Server name"] [-m max_players] [-bot] [-upnp] [-noip]
 *
 * Single-threaded UDP relay: accepts JOIN, relays SYNC to all other players,
 * broadcasts the roster every second, delivers chat reliably, times out
 * silent clients. Console: type a line to send it as a server chat message,
 * "/list" to list players, "/kick <id>" to kick.
 *
 * -bot adds a test player "TestBot" that runs in a circle around the first
 * real player, so the client can be tested with a single phone.
 * -upnp opens the port on the router (UPnP IGD) and closes it on exit.
 * -noip skips the public IP lookup (http://api.ipify.org).
 * -script runs a Lua game mode (default gamemodes/rp/main.lua if present).
 */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "platform.h"
#include "upnp.h"

#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../shared/protocol.h"
#include "../shared/reliable.h"
#include "server.h"

typedef struct {
    int      used;
    int      is_bot;     /* server-side test bot (-bot): no address, never times out */
    struct sockaddr_in addr;
    uint32_t session;
    char     nick[GTA3MP_NICK_LEN];
    uint16_t model;
    uint64_t last_seen;
    uint32_t last_seq;
    int      has_state;
    mp_state st;
    uint8_t  role;       /* MP_ROLE_* */
    int      world;      /* virtual world: SYNC is relayed within the same world only */
    int      need_rejoin;/* RPC queue overflowed: ask the client to rejoin */
    int      death_n;    /* weapons carried at the last death */
    uint8_t  death_weapon[13];
    uint16_t death_ammo[13];
    rel_chan rel;        /* reliable RPCs both ways */
} client_t;

typedef struct {
    int   used;
    float x, y, z, radius;
    uint8_t color, sprite, flags;
} marker_t;

#define MAX_MARKERS 512
/* a phone in a lift or switching networks comes back within this time and
 * keeps its session (the client itself rejoins after GTA3MP_TIMEOUT_MS) */
#define SERVER_TIMEOUT_MS 30000

static client_t g_cl[GTA3MP_MAX_PLAYERS];
static marker_t g_markers[MAX_MARKERS];
static int g_max = GTA3MP_MAX_PLAYERS;
static sock_t g_sock = SOCK_INVALID;
static char g_name[32] = "GTA3MP Server";
static char g_public_ip[16];      /* for LAN discovery answers */
static uint16_t g_port;
static volatile sig_atomic_t g_quit;

void logf_(const char *fmt, ...)
{
    char tbuf[32];
    time_t t = time(NULL);
    strftime(tbuf, sizeof tbuf, "%H:%M:%S", localtime(&t));
    printf("[%s] ", tbuf);
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    fflush(stdout);
}

static int addr_eq(const struct sockaddr_in *a, const struct sockaddr_in *b)
{
    return a->sin_addr.s_addr == b->sin_addr.s_addr && a->sin_port == b->sin_port;
}

static void send_to(const struct sockaddr_in *a, const void *p, size_t n)
{
    if (a->sin_port == 0)
        return;                    /* bot slot */
    sendto(g_sock, (const char *)p, (int)n, 0, (const struct sockaddr *)a, sizeof *a);
}

static int find_client(const struct sockaddr_in *a)
{
    for (int i = 0; i < g_max; i++)
        if (g_cl[i].used && !g_cl[i].is_bot && addr_eq(&g_cl[i].addr, a))
            return i;
    return -1;
}

/* ---- API for script.c -------------------------------------------------- */
uint64_t srv_now(void) { return now_ms(); }
int srv_max_players(void) { return g_max; }
int srv_connected(int id) { return id >= 0 && id < g_max && g_cl[id].used; }
int srv_is_bot(int id) { return srv_connected(id) && g_cl[id].is_bot; }
const char *srv_nick(int id) { return srv_connected(id) ? g_cl[id].nick : ""; }
const mp_state *srv_state(int id)
{
    return srv_connected(id) && g_cl[id].has_state ? &g_cl[id].st : NULL;
}
const char *srv_ip(int id)
{
    static char ip[INET_ADDRSTRLEN];
    if (!srv_connected(id))
        return "";
    inet_ntop(AF_INET, &g_cl[id].addr.sin_addr, ip, sizeof ip);
    return ip;
}

void srv_rpc(int id, const void *data, size_t len)
{
    if (id < 0) {
        for (int i = 0; i < g_max; i++)
            if (g_cl[i].used && !g_cl[i].is_bot && rel_send(&g_cl[i].rel, data, len) != 0)
                g_cl[i].need_rejoin = 1;
        return;
    }
    if (srv_connected(id) && !g_cl[id].is_bot && rel_send(&g_cl[id].rel, data, len) != 0) {
        /* the client has not acked for a long time: rather than silently losing
         * state, make it rejoin (a fresh session gets everything again) */
        logf_("player %d: RPC queue full, asking the client to rejoin", id);
        g_cl[id].need_rejoin = 1;
    }
}

void srv_chat(int to, uint8_t from, uint32_t color, const char *text)
{
    rpc_w w;
    rpc_begin(&w, RPC_S_CHAT);
    rpc_u8(&w, from);
    rpc_u32(&w, color);
    rpc_str(&w, text);
    srv_rpc(to, w.buf, w.n);
}

static void marker_rpc(rpc_w *w, int id)
{
    const marker_t *m = &g_markers[id];
    rpc_begin(w, RPC_S_MARKER);
    rpc_u16(w, (uint16_t)id);
    rpc_f32(w, m->x);
    rpc_f32(w, m->y);
    rpc_f32(w, m->z);
    rpc_f32(w, m->radius);
    rpc_u8(w, m->color);
    rpc_u8(w, m->sprite);
    rpc_u8(w, m->flags);
}

int srv_marker_set(int id, float x, float y, float z, float radius, int color, int sprite, int flags)
{
    if (id < 0 || id >= MAX_MARKERS)
        return -1;
    marker_t *m = &g_markers[id];
    m->used = 1;
    m->x = x; m->y = y; m->z = z; m->radius = radius;
    m->color = (uint8_t)color; m->sprite = (uint8_t)sprite; m->flags = (uint8_t)flags;
    rpc_w w;
    marker_rpc(&w, id);
    srv_rpc(-1, w.buf, w.n);
    return 0;
}

void srv_marker_del(int id)
{
    if (id < 0 || id >= MAX_MARKERS || !g_markers[id].used)
        return;
    g_markers[id].used = 0;
    rpc_w w;
    rpc_begin(&w, RPC_S_MARKER_DEL);
    rpc_u16(&w, (uint16_t)id);
    srv_rpc(-1, w.buf, w.n);
}

void srv_send_markers(int to)
{
    for (int i = 0; i < MAX_MARKERS; i++) {
        if (!g_markers[i].used)
            continue;
        rpc_w w;
        marker_rpc(&w, i);
        srv_rpc(to, w.buf, w.n);
    }
}

/* ------------------------------------------------------------------------ */
static void send_roster_to(int to)
{
    pkt_s_roster r;
    mp_hdr_init(&r.h, PKT_S_ROSTER);
    r.count = 0;
    for (int i = 0; i < g_max; i++) {
        if (!g_cl[i].used)
            continue;
        mp_roster_entry *e = &r.e[r.count++];
        e->id = (uint8_t)i;
        e->model = g_cl[i].model;
        e->role = g_cl[i].role;
        memcpy(e->nick, g_cl[i].nick, GTA3MP_NICK_LEN);
    }
    send_to(&g_cl[to].addr, &r, ROSTER_PKT_SIZE(r.count));
}

static void send_roster_all(void)
{
    for (int i = 0; i < g_max; i++)
        if (g_cl[i].used)
            send_roster_to(i);
}

static void drop_client(int i, const char *why)
{
    if (!g_cl[i].used)
        return;
    logf_("player %d '%s' left (%s)", i, g_cl[i].nick, why);
    script_on_disconnect(i, why);
    memset(&g_cl[i], 0, sizeof g_cl[i]);
    send_roster_all();
}

void srv_set_role(int id, int role)
{
    if (!srv_connected(id) || g_cl[id].role == (uint8_t)role)
        return;
    g_cl[id].role = (uint8_t)role;
    send_roster_all();
}

int srv_death_weapons(int id, uint8_t *weapon, uint16_t *ammo, int max)
{
    if (!srv_connected(id))
        return 0;
    int n = g_cl[id].death_n < max ? g_cl[id].death_n : max;
    memcpy(weapon, g_cl[id].death_weapon, (size_t)n);
    memcpy(ammo, g_cl[id].death_ammo, (size_t)n * 2);
    return n;
}

void srv_set_world(int id, int world)
{
    if (srv_connected(id))
        g_cl[id].world = world;
}

int srv_world(int id)
{
    return srv_connected(id) ? g_cl[id].world : 0;
}

void srv_kick(int i, const char *reason)
{
    pkt_s_kick k;
    if (!srv_connected(i))
        return;
    mp_hdr_init(&k.h, PKT_S_KICK);
    snprintf(k.reason, sizeof k.reason, "%s", reason);
    send_to(&g_cl[i].addr, &k, sizeof k);
    drop_client(i, "kicked");
}

static void send_welcome(int id)
{
    pkt_s_welcome w;
    mp_hdr_init(&w.h, PKT_S_WELCOME);
    w.your_id = (uint8_t)id;
    w.max_players = (uint8_t)g_max;
    memset(w.server_name, 0, sizeof w.server_name);
    snprintf(w.server_name, sizeof w.server_name, "%s", g_name);
    send_to(&g_cl[id].addr, &w, sizeof w);
    send_roster_to(id);
}

static void handle_join(const struct sockaddr_in *from, const pkt_c_join *j)
{
    pkt_s_deny d;
    char nick[GTA3MP_NICK_LEN];
    mp_hdr_init(&d.h, PKT_S_DENY);

    if (j->version != GTA3MP_PROTO_VERSION) {
        d.reason = DENY_VERSION;
        send_to(from, &d, sizeof d);
        return;
    }
    memcpy(nick, j->nick, sizeof nick);
    nick[GTA3MP_NICK_LEN - 1] = 0;
    if (!mp_nick_valid(nick)) {
        d.reason = DENY_BAD_NICK;
        send_to(from, &d, sizeof d);
        return;
    }
    if (mp_nick_bad_word(nick)) {
        d.reason = DENY_NICK_WORD;
        send_to(from, &d, sizeof d);
        return;
    }

    int id = find_client(from);
    if (id >= 0 && g_cl[id].session != j->session)
        drop_client(id, "reconnect");      /* same address, new session */
    else if (id >= 0) {
        g_cl[id].last_seen = now_ms();     /* WELCOME got lost: send it again */
        send_welcome(id);
        return;
    }
    for (int i = 0; i < g_max; i++) {
        if (g_cl[i].used && !g_cl[i].is_bot && strcmp(g_cl[i].nick, nick) == 0) {
            /* the same player reconnecting with a new socket (same phone: same IP)
             * or from a new network while the old session has gone quiet:
             * take it over. Otherwise the client keeps retrying. */
            if (g_cl[i].addr.sin_addr.s_addr == from->sin_addr.s_addr ||
                now_ms() - g_cl[i].last_seen > 2500) {
                drop_client(i, "reconnect");
                break;
            }
            d.reason = DENY_NICK_IN_USE;
            send_to(from, &d, sizeof d);
            return;
        }
    }
    id = -1;
    for (int i = 0; i < g_max && id < 0; i++)
        if (!g_cl[i].used)
            id = i;
    if (id < 0) {
        d.reason = DENY_FULL;
        send_to(from, &d, sizeof d);
        return;
    }
    client_t *c = &g_cl[id];
    memset(c, 0, sizeof *c);
    c->used = 1;
    c->addr = *from;
    c->session = j->session;
    memcpy(c->nick, nick, sizeof nick);
    c->model = j->model;
    c->last_seen = now_ms();
    rel_reset(&c->rel);
    char ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &from->sin_addr, ip, sizeof ip);
    logf_("player %d '%s' joined from %s:%u", id, nick, ip, ntohs(from->sin_port));
    send_welcome(id);
    send_roster_all();
    srv_send_markers(id);
    script_on_connect(id);
}

static void handle_sync(int id, const pkt_c_sync *s)
{
    client_t *c = &g_cl[id];
    /* accept newer sequence numbers (with wrap-around) */
    if (c->has_state && (int32_t)(s->seq - c->last_seq) <= 0)
        return;
    c->last_seq = s->seq;
    c->st = s->st;
    c->has_state = 1;
    c->model = s->st.model;

    pkt_s_sync o;
    mp_hdr_init(&o.h, PKT_S_SYNC);
    o.id = (uint8_t)id;
    o.seq = s->seq;
    o.st = s->st;
    for (int i = 0; i < g_max; i++)
        if (i != id && g_cl[i].used && g_cl[i].world == c->world)
            send_to(&g_cl[i].addr, &o, sizeof o);
}

static void copy_text(char *dst, size_t cap, const char *src)
{
    size_t l = strlen(src);
    if (l >= cap)
        l = cap - 1;
    memcpy(dst, src, l);
    dst[l] = 0;
}

static void clean_text(char *t)
{
    for (unsigned char *p = (unsigned char *)t; *p; p++)
        if (*p < 0x20)
            *p = ' ';
}

static void handle_rpc(int id, const uint8_t *d, size_t n)
{
    rpc_r r;
    rpc_rinit(&r, d, n);
    switch (d[0]) {
    case RPC_C_CHAT: {
        char text[GTA3MP_CHAT_LEN];
        copy_text(text, sizeof text, rpc_rstr(&r));
        clean_text(text);
        if (r.err || !text[0])
            return;
        if (text[0] == '/') {
            logf_("%s: %s", g_cl[id].nick, text);
            script_on_command(id, text);
        } else if (script_on_text(id, text)) {
            logf_("<%s> %s", g_cl[id].nick, text);
            srv_chat(-1, (uint8_t)id, 0xFFFFFFFFu, text);
        }
        break;
    }
    case RPC_C_DIALOG: {
        int dialog = rpc_ru16(&r);
        int button = rpc_ru8(&r);
        int item = rpc_ri16(&r);
        char input[GTA3MP_CHAT_LEN];
        copy_text(input, sizeof input, rpc_rstr(&r));
        if (!r.err)
            script_on_dialog(id, dialog, button, item, input);
        break;
    }
    case RPC_C_MARKER_IN:
    case RPC_C_MARKER_OUT: {
        int m = rpc_ru16(&r);
        if (!r.err)
            script_on_marker(id, m, d[0] == RPC_C_MARKER_IN);
        break;
    }
    case RPC_C_HIT: {
        int victim = rpc_ru8(&r);
        int weapon = rpc_ru8(&r);
        float dmg = rpc_rf32(&r);
        int piece = rpc_ru8(&r);
        if (r.err || victim == id || !srv_connected(victim) || g_cl[victim].world != g_cl[id].world)
            return;
        if (!(dmg > 0.f && dmg <= 1000.f))
            return;
        /* the attacker reports, the victim's game applies it (anti-cheat: the
         * game mode can veto with OnPlayerDamage returning false) */
        if (!script_on_damage(victim, id, weapon, dmg))
            return;
        if (g_cl[victim].is_bot)
            return;
        rpc_w w;
        rpc_begin(&w, RPC_S_HIT);
        rpc_u8(&w, (uint8_t)id);
        rpc_u8(&w, (uint8_t)weapon);
        rpc_f32(&w, dmg);
        rpc_u8(&w, (uint8_t)piece);
        srv_rpc(victim, w.buf, w.n);
        break;
    }
    case RPC_C_DEATH: {
        int killer = 0xFF, weapon = 0xFF;
        client_t *c = &g_cl[id];
        c->death_n = 0;
        if (n > 1) {
            killer = rpc_ru8(&r);
            weapon = rpc_ru8(&r);
            int cnt = rpc_ru8(&r);
            for (int k = 0; k < cnt && !r.err; k++) {
                int wt = rpc_ru8(&r);
                int am = rpc_ru16(&r);
                if (!r.err && c->death_n < 13 && wt > 0 && wt < 13 && am > 0) {
                    c->death_weapon[c->death_n] = (uint8_t)wt;
                    c->death_ammo[c->death_n] = (uint16_t)am;
                    c->death_n++;
                }
            }
        }
        if (killer == id || !srv_connected(killer))
            killer = -1;
        script_on_death(id, killer, weapon == 0xFF ? -1 : weapon);
        break;
    }
    case RPC_C_SPAWN:
        script_on_spawn(id);
        break;
    }
}

static void handle_packet(const struct sockaddr_in *from, const uint8_t *buf, size_t n)
{
    if (n < sizeof(mp_hdr))
        return;
    const mp_hdr *h = (const mp_hdr *)buf;
    if (h->magic != GTA3MP_PROTO_MAGIC)
        return;

    if (h->type == PKT_C_DISCOVER) {
        if (n >= sizeof(pkt_discover)) {
            pkt_discover r;
            memset(&r, 0, sizeof r);
            mp_hdr_init(&r.h, PKT_S_DISCOVER);
            r.nonce = ((const pkt_discover *)buf)->nonce;
            r.port = g_port;
            snprintf(r.name, sizeof r.name, "%s", g_name);
            snprintf(r.public_ip, sizeof r.public_ip, "%s", g_public_ip);
            send_to(from, &r, sizeof r);
        }
        return;
    }
    if (h->type == PKT_C_JOIN) {
        if (n >= sizeof(pkt_c_join))
            handle_join(from, (const pkt_c_join *)buf);
        else if (n >= sizeof(mp_hdr) + 2) {          /* old client: tell it to update */
            pkt_s_deny d;
            mp_hdr_init(&d.h, PKT_S_DENY);
            d.reason = DENY_VERSION;
            send_to(from, &d, sizeof d);
        }
        return;
    }
    int id = find_client(from);
    if (id < 0)
        return;
    client_t *c = &g_cl[id];
    c->last_seen = now_ms();

    switch (h->type) {
    case PKT_C_SYNC:
        if (n >= sizeof(pkt_c_sync))
            handle_sync(id, (const pkt_c_sync *)buf);
        break;
    case PKT_C_REL: {
        const uint8_t *d = NULL;
        size_t dl = 0;
        int ok = rel_accept(&c->rel, buf, n, &d, &dl);
        pkt_rel_ack a;
        mp_hdr_init(&a.h, PKT_S_REL_ACK);
        a.ack = rel_ack_value(&c->rel);
        send_to(&c->addr, &a, sizeof a);
        if (ok)
            handle_rpc(id, d, dl);           /* may drop the client */
        break;
    }
    case PKT_C_REL_ACK:
        if (n >= sizeof(pkt_rel_ack))
            rel_on_ack(&c->rel, ((const pkt_rel_ack *)buf)->ack);
        break;
    case PKT_C_LEAVE:
        drop_client(id, "quit");
        break;
    }
}

static void emit_to(void *ctx, const void *p, size_t n)
{
    send_to((const struct sockaddr_in *)ctx, p, n);
}

static void pump_rel(uint64_t t)
{
    for (int i = 0; i < g_max; i++)
        if (g_cl[i].used && !g_cl[i].is_bot)
            rel_pump(&g_cl[i].rel, t, PKT_S_REL, emit_to, &g_cl[i].addr);
}

static int g_bot = -1;
static uint32_t g_bot_seq;

static void bot_start(void)
{
    for (int i = g_max - 1; i >= 0; i--) {
        if (!g_cl[i].used) {
            memset(&g_cl[i], 0, sizeof g_cl[i]);
            g_cl[i].used = 1;
            g_cl[i].is_bot = 1;
            snprintf(g_cl[i].nick, sizeof g_cl[i].nick, "TestBot");
            g_bot = i;
            logf_("test bot enabled as player %d", i);
            return;
        }
    }
}

/* run in a circle (radius 6 m, ~5 m/s) around the first real player */
static void bot_tick(uint64_t t)
{
    static uint64_t next;
    if (g_bot < 0 || t < next)
        return;
    next = t + 1000 / GTA3MP_SYNC_HZ;
    const client_t *target = NULL;
    for (int i = 0; i < g_max && !target; i++)
        if (g_cl[i].used && !g_cl[i].is_bot && g_cl[i].has_state)
            target = &g_cl[i];
    if (!target)
        return;
    const float r = 6.0f, w = 0.8f;            /* rad/s */
    float a = (float)(t % 1000000) / 1000.0f * w;
    client_t *b = &g_cl[g_bot];
    pkt_c_sync s;
    memset(&s, 0, sizeof s);
    mp_hdr_init(&s.h, PKT_C_SYNC);
    s.seq = ++g_bot_seq;
    s.st.pos[0] = target->st.pos[0] + r * cosf(a);
    s.st.pos[1] = target->st.pos[1] + r * sinf(a);
    s.st.pos[2] = target->st.pos[2];
    /* velocity in metres per 1/50 s step, tangent to the circle */
    s.st.vel[0] = -r * w * sinf(a) / 50.0f;
    s.st.vel[1] = r * w * cosf(a) / 50.0f;
    /* GTA heading: 0 = facing +Y; atan2(-dx, dy) */
    s.st.heading = atan2f(-s.st.vel[0], s.st.vel[1]);
    s.st.move_state = MP_MOVE_RUN;
    s.st.health = 100;
    b->last_seen = t;
    handle_sync(g_bot, &s);
}

static void console_line(char *line)
{
    size_t l = strlen(line);
    while (l && (line[l - 1] == '\n' || line[l - 1] == '\r'))
        line[--l] = 0;
    if (!l)
        return;
    if (strcmp(line, "/list") == 0) {
        int n = 0;
        for (int i = 0; i < g_max; i++) {
            if (!g_cl[i].used)
                continue;
            n++;
            char ip[INET_ADDRSTRLEN];
            inet_ntop(AF_INET, &g_cl[i].addr.sin_addr, ip, sizeof ip);
            printf("  %2d  %-23s %s:%u  pos=(%.1f, %.1f, %.1f) hp=%u\n", i, g_cl[i].nick, ip,
                   ntohs(g_cl[i].addr.sin_port), g_cl[i].st.pos[0], g_cl[i].st.pos[1],
                   g_cl[i].st.pos[2], g_cl[i].st.health);
        }
        printf("  %d/%d players\n", n, g_max);
        fflush(stdout);
    } else if (strncmp(line, "/kick ", 6) == 0) {
        int id = atoi(line + 6);
        if (id >= 0 && id < g_max) {
            if (id == g_bot)
                g_bot = -1;
            srv_kick(id, "Kicked by server");
        }
    } else if (strcmp(line, "/quit") == 0) {
        g_quit = 1;
    } else if (!script_on_console(line)) {
        logf_("<server> %s", line);
        srv_chat(-1, GTA3MP_SERVER_ID, 0xFFDC78FFu, line);
    }
}

static void on_signal(int s)
{
    (void)s;
    g_quit = 1;
}

#ifdef _WIN32
/* closing the console window / Ctrl+C: let the main loop clean up (UPnP) */
static BOOL WINAPI on_console_event(DWORD ev)
{
    (void)ev;
    g_quit = 1;
    Sleep(3000);
    return TRUE;
}
#endif

static upnp_t g_upnp;

static char g_route_ip[46];   /* address the OS uses for the internet (VPN shows here) */
static char g_bind_ip[46];    /* address the server socket is bound to ("" = any) */
static int  g_upnp_ok;
static char g_upnp_err[160];

/* Runs before the socket is bound: UPnP tells which local address the router
 * forwards to; binding to it makes Windows send the replies through the same
 * adapter (a VPN or a second adapter would otherwise get them, and the
 * player's NAT drops replies coming from another address). */
static void net_setup(int port, int use_upnp)
{
    net_lan_ip(g_route_ip, sizeof g_route_ip);
    if (use_upnp) {
        logf_("UPnP: opening UDP port %d on the router...", port);
        g_upnp_ok = upnp_open_port(&g_upnp, port, "GTA3MP Server", g_upnp_err, sizeof g_upnp_err) == 0;
        if (g_upnp_ok && !g_bind_ip[0] && g_upnp.local_ip[0] && strcmp(g_upnp.local_ip, "0.0.0.0"))
            snprintf(g_bind_ip, sizeof g_bind_ip, "%s", g_upnp.local_ip);
    }
}

static void print_banner(int port, int use_upnp, int ask_ip)
{
    char lan[46], pub[46] = "", err[160];
    snprintf(lan, sizeof lan, "%s", g_bind_ip[0] ? g_bind_ip : g_route_ip);
    snprintf(err, sizeof err, "%s", g_upnp_err);
    int upnp_ok = g_upnp_ok;
    /* the router's own address is the reliable one; the web check goes through a VPN */
    if (upnp_ok && g_upnp.external_ip[0] && !net_ip_is_private(g_upnp.external_ip))
        snprintf(pub, sizeof pub, "%s", g_upnp.external_ip);
    else if (ask_ip)
        net_public_ip(pub, sizeof pub);
    if (strlen(pub) < sizeof g_public_ip)
        snprintf(g_public_ip, sizeof g_public_ip, "%s", pub);
    g_port = (uint16_t)port;

    printf("\n==============================================================\n");
    printf("  Сервер GTA3MP \"%s\" запущен (UDP порт %d)\n\n", g_name, port);
    printf("  Игрокам в той же Wi-Fi/сети:  IP %s   порт %d\n", lan[0] ? lan : "?", port);
    if (pub[0])
        printf("  Игрокам из интернета:         IP %s   порт %d\n", pub, port);
    printf("\n");
    if (use_upnp) {
        if (upnp_ok) {
            printf("  UPnP: порт %d открыт на роутере (для %s)\n", port, g_upnp.local_ip);
            if (g_upnp.external_ip[0] && net_ip_is_private(g_upnp.external_ip))
                printf("  ! Внешний адрес роутера %s серый (CGNAT): провайдер не даёт\n"
                       "    белый IP, из интернета к вам НЕ подключатся.\n"
                       "    Используйте playit.gg (см. README.txt).\n",
                       g_upnp.external_ip);
            else
                printf("  Друзья из интернета подключаются по адресу из строки выше.\n");
        } else {
            printf("  UPnP не сработал: %s\n"
                   "  -> В вашей Wi-Fi играть можно. Для игроков из интернета пробросьте\n"
                   "     UDP %d на %s в настройках роутера или используйте playit.gg.\n",
                   err, port, lan[0] ? lan : "этот ПК");
        }
    }
    if (g_bind_ip[0] && g_route_ip[0] && strcmp(g_bind_ip, g_route_ip) != 0)
        printf("\n  ! На ПК включён VPN или второй сетевой адаптер (интернет идёт через %s).\n"
               "    Сервер отвечает игрокам через %s (роутер), так что VPN можно не выключать.\n",
               g_route_ip, g_bind_ip);
    printf("\n  Консоль: текст = сообщение в чат, /list - игроки, /kick <id>, /quit\n");
    printf("==============================================================\n\n");
    fflush(stdout);
}

static sock_t open_server_socket(int port)
{
    sock_t sk = socket(AF_INET, SOCK_DGRAM, 0);
    if (sk == SOCK_INVALID)
        return SOCK_INVALID;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if ((g_bind_ip[0] && inet_pton(AF_INET, g_bind_ip, &a.sin_addr) != 1) ||
        bind(sk, (struct sockaddr *)&a, sizeof a) != 0) {
        sock_close(sk);
        return SOCK_INVALID;
    }
    return sk;
}

/* The server must run for days without a restart:
 *  - the address it is bound to can vanish (Wi-Fi reconnect, DHCP, sleep):
 *    reopen the socket, on any address if needed;
 *  - routers forget UPnP mappings (reboot, lease): renew it every 10 minutes;
 *  - a socket that keeps failing is replaced. */
static int g_sock_errors;
static char g_ddns_url[400];       /* -ddns: dynamic DNS update URL (e.g. DuckDNS), plain http */

/* keep the server's name pointing at the current internet address */
static void ddns_update(void)
{
    char body[256];
    int st = net_http_get(g_ddns_url, body, sizeof body);
    for (char *p = body; *p; p++)
        if (*p == '\r' || *p == '\n')
            *p = ' ';
    logf_("DDNS update: HTTP %d %.60s", st, body);
}

static void net_maintain(uint64_t t, int port, int use_upnp)
{
    static uint64_t next_check, next_upnp, next_ddns;
    if (!next_check) {
        next_check = t + 30000;
        next_upnp = t + 600000;
        next_ddns = t;
    }
    if (g_ddns_url[0] && t >= next_ddns) {
        next_ddns = t + 300000;
        ddns_update();
    }
    int reopen = g_sock_errors > 200;
    if (t >= next_check) {
        next_check = t + 30000;
        if (g_bind_ip[0]) {
            /* is the bound address still ours? (a test bind to port 0) */
            sock_t probe = socket(AF_INET, SOCK_DGRAM, 0);
            struct sockaddr_in a;
            memset(&a, 0, sizeof a);
            a.sin_family = AF_INET;
            if (probe != SOCK_INVALID && inet_pton(AF_INET, g_bind_ip, &a.sin_addr) == 1 &&
                bind(probe, (struct sockaddr *)&a, sizeof a) != 0) {
                logf_("address %s is gone (network changed): listening on all addresses", g_bind_ip);
                g_bind_ip[0] = 0;
                reopen = 1;
            }
            if (probe != SOCK_INVALID)
                sock_close(probe);
        }
    }
    if (reopen) {
        sock_t ns = open_server_socket(port);
        if (ns == SOCK_INVALID && g_bind_ip[0]) {
            g_bind_ip[0] = 0;
            ns = open_server_socket(port);
        }
        if (ns == SOCK_INVALID) {
            sock_close(g_sock);           /* free the port, then bind again */
            g_sock = open_server_socket(port);
        } else {
            sock_close(g_sock);
            g_sock = ns;
        }
        if (g_sock != SOCK_INVALID)
            sock_nonblock(g_sock);
        logf_("server socket reopened (%s)", g_sock != SOCK_INVALID ? "ok" : "FAILED, retrying");
        g_sock_errors = g_sock == SOCK_INVALID ? 201 : 0;
    }
    if (use_upnp && t >= next_upnp) {
        next_upnp = t + 600000;
        char err[160];
        if (upnp_open_port(&g_upnp, port, "GTA3MP Server", err, sizeof err) != 0)
            logf_("UPnP: renewing the port mapping failed: %s", err);
    }
}

int main(int argc, char **argv)
{
    int port = GTA3MP_DEFAULT_PORT, want_bot = 0, use_upnp = 0, ask_ip = 1;
    const char *script = "gamemodes/rp/main.lua";
    int script_given = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-p") && i + 1 < argc)
            port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-n") && i + 1 < argc)
            snprintf(g_name, sizeof g_name, "%s", argv[++i]);
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) {
            g_max = atoi(argv[++i]);
            if (g_max < 1 || g_max > GTA3MP_MAX_PLAYERS)
                g_max = GTA3MP_MAX_PLAYERS;
        } else if (!strcmp(argv[i], "-bot")) {
            want_bot = 1;
        } else if (!strcmp(argv[i], "-upnp")) {
            use_upnp = 1;
        } else if (!strcmp(argv[i], "-noip")) {
            ask_ip = 0;
        } else if (!strcmp(argv[i], "-script") && i + 1 < argc) {
            script = argv[++i];
            script_given = 1;
        } else if (!strcmp(argv[i], "-noscript")) {
            script = NULL;
        } else if (!strcmp(argv[i], "-ddns") && i + 1 < argc) {
            snprintf(g_ddns_url, sizeof g_ddns_url, "%s", argv[++i]);
            if (!strncmp(g_ddns_url, "https://", 8))      /* our HTTP client is plain http */
                memmove(g_ddns_url + 4, g_ddns_url + 5, strlen(g_ddns_url + 5) + 1);
        } else if (!strcmp(argv[i], "-bind") && i + 1 < argc) {
            snprintf(g_bind_ip, sizeof g_bind_ip, "%s", argv[++i]);
        } else {
            fprintf(stderr, "usage: %s [-p port] [-n name] [-m max_players] [-bot] [-upnp] [-noip] [-bind ip] [-ddns url]\n"
                    "          [-script path/main.lua | -noscript]\n",
                    argv[0]);
            return 1;
        }
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
#ifdef _WIN32
    SetConsoleCtrlHandler(on_console_event, TRUE);
    {
        /* QuickEdit: a click into the console window freezes the whole server
         * until a key is pressed ("the server hangs, restart it") - turn it off */
        HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
        DWORD mode;
        if (GetConsoleMode(in, &mode))
            SetConsoleMode(in, (mode & ~(DWORD)ENABLE_QUICK_EDIT_MODE) | ENABLE_EXTENDED_FLAGS);
    }
    /* no idle sleep while the server runs (players would lose it) */
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
#endif
    if (net_init() != 0) {
        fprintf(stderr, "network init failed\n");
        return 1;
    }
    if (port <= 0 || port > 65535) {
        fprintf(stderr, "bad port\n");
        return 1;
    }

    net_setup(port, use_upnp);
    g_sock = open_server_socket(port);
    if (g_sock == SOCK_INVALID && g_bind_ip[0]) {
        /* the address vanished (DHCP change?): fall back to all addresses */
        logf_("cannot bind to %s, listening on all addresses", g_bind_ip);
        g_bind_ip[0] = 0;
        g_sock = open_server_socket(port);
    }
    if (g_sock == SOCK_INVALID) {
        fprintf(stderr, "cannot bind UDP port %d (already in use? another server running?)\n", port);
        return 1;
    }
    sock_nonblock(g_sock);
    logf_("GTA3MP server '%s' listening on UDP %s:%d (protocol v%d, max %d players)", g_name,
          g_bind_ip[0] ? g_bind_ip : "*", port,
          GTA3MP_PROTO_VERSION, g_max);

    print_banner(port, use_upnp, ask_ip);
    if (script) {
        FILE *f = fopen(script, "r");
        if (f) {
            fclose(f);
            if (script_load(script) != 0 && script_given)
                return 1;
        } else if (script_given) {
            fprintf(stderr, "script %s not found\n", script);
            return 1;
        } else {
            logf_("no game mode (%s not found): plain free roam", script);
        }
    }
    if (want_bot)
        bot_start();
    console_start();
    uint64_t next_roster = now_ms() + GTA3MP_ROSTER_MS;
    while (!g_quit) {
        int r = g_sock != SOCK_INVALID ? sock_wait(g_sock, 20) : -1;
        if (g_sock == SOCK_INVALID) {
            sleep_ms_(20);
            g_sock_errors = 201;
        } else if (r < 0) {
            g_sock_errors++;
            sleep_ms_(5);
        } else if (r > 0) {
            uint8_t buf[2048];
            for (int k = 0; k < 1024; k++) {
                struct sockaddr_in from;
                socklen_t_ fl = sizeof from;
                int n = (int)recvfrom(g_sock, (char *)buf, sizeof buf, 0, (struct sockaddr *)&from, &fl);
                if (n < 0) {
                    if (!sock_would_block())
                        g_sock_errors++;
                    break;
                }
                if (n == 0)
                    break;
                g_sock_errors = 0;
                handle_packet(&from, buf, (size_t)n);
            }
        }
        char line[256];
        if (console_poll(line, sizeof line))
            console_line(line);
        uint64_t t = now_ms();
        for (int i = 0; i < g_max; i++)
            if (g_cl[i].used && !g_cl[i].is_bot && t - g_cl[i].last_seen > SERVER_TIMEOUT_MS)
                drop_client(i, "timeout");
        if (t >= next_roster) {
            send_roster_all();
            next_roster = t + GTA3MP_ROSTER_MS;
        }
        for (int i = 0; i < g_max; i++)
            if (g_cl[i].used && g_cl[i].need_rejoin) {
                pkt_s_kick k;
                mp_hdr_init(&k.h, PKT_S_KICK);
                snprintf(k.reason, sizeof k.reason, "%s", GTA3MP_KICK_REJOIN);
                send_to(&g_cl[i].addr, &k, sizeof k);
                drop_client(i, "resync");
            }
        bot_tick(t);
        script_tick(t);
        pump_rel(t);
        net_maintain(t, port, use_upnp);
    }
    for (int i = 0; i < g_max; i++)
        if (g_cl[i].used && !g_cl[i].is_bot)
            srv_kick(i, "Server shutting down");
    script_shutdown();
    if (g_upnp.mapped_port) {
        upnp_close_port(&g_upnp);
        logf_("UPnP: port mapping removed");
    }
    logf_("server stopped");
    return 0;
}
