/*
 * GTA3MP dedicated server.
 *
 *   cc -O2 -o gta3mp-server server/gta3mp_server.c server/upnp.c -lm -lpthread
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

#define CHAT_QUEUE   32
#define CHAT_RESEND_MS 250
#define CHAT_MAX_TRIES 20
#define CHAT_DEDUP   64

typedef struct {
    uint32_t msg_id;
    uint8_t  from;
    uint64_t next_send;
    int      tries;
    char     text[GTA3MP_CHAT_LEN];
} out_chat;

typedef struct {
    int      used;
    int      is_bot;     /* server-side test bot (-bot): no address, never times out */
    struct sockaddr_in addr;
    char     nick[GTA3MP_NICK_LEN];
    uint16_t model;
    uint64_t last_seen;
    uint32_t last_seq;
    int      has_state;
    mp_state st;
    /* reliable chat towards this client */
    uint32_t next_chat_id;
    out_chat q[CHAT_QUEUE];
    int      q_len;
    /* dedup of chat ids received from this client */
    uint32_t seen_ids[CHAT_DEDUP];
    int      seen_pos;
} client_t;

static client_t g_cl[GTA3MP_MAX_PLAYERS];
static int g_max = GTA3MP_MAX_PLAYERS;
static sock_t g_sock = SOCK_INVALID;
static char g_name[32] = "GTA3MP Server";
static volatile sig_atomic_t g_quit;

static void logf_(const char *fmt, ...)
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

static void queue_chat(int to, uint8_t from, const char *text)
{
    client_t *c = &g_cl[to];
    if (!c->used)
        return;
    if (c->q_len == CHAT_QUEUE) {            /* drop oldest */
        memmove(&c->q[0], &c->q[1], sizeof(out_chat) * (CHAT_QUEUE - 1));
        c->q_len--;
    }
    out_chat *m = &c->q[c->q_len++];
    m->msg_id = ++c->next_chat_id;
    m->from = from;
    m->next_send = 0;
    m->tries = 0;
    snprintf(m->text, sizeof m->text, "%s", text);
}

static void broadcast_chat(uint8_t from, const char *text)
{
    for (int i = 0; i < g_max; i++)
        if (g_cl[i].used)
            queue_chat(i, from, text);
}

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
    char msg[GTA3MP_CHAT_LEN];
    if (!g_cl[i].used)
        return;
    logf_("player %d '%s' left (%s)", i, g_cl[i].nick, why);
    snprintf(msg, sizeof msg, "%s left the server (%s)", g_cl[i].nick, why);
    memset(&g_cl[i], 0, sizeof g_cl[i]);
    broadcast_chat(GTA3MP_SERVER_ID, msg);
    send_roster_all();
}

static void kick_client(int i, const char *reason)
{
    pkt_s_kick k;
    if (!g_cl[i].used)
        return;
    mp_hdr_init(&k.h, PKT_S_KICK);
    snprintf(k.reason, sizeof k.reason, "%s", reason);
    send_to(&g_cl[i].addr, &k, sizeof k);
    drop_client(i, "kicked");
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

    int id = find_client(from);
    if (id >= 0)
        g_cl[id].last_seen = now_ms();     /* repeated JOIN = WELCOME got lost, still alive */
    if (id < 0) {
        for (int i = 0; i < g_max; i++) {
            if (g_cl[i].used && strcmp(g_cl[i].nick, nick) == 0) {
                d.reason = DENY_BAD_NICK;     /* nick already taken */
                send_to(from, &d, sizeof d);
                return;
            }
        }
        for (int i = 0; i < g_max && id < 0; i++)
            if (!g_cl[i].used)
                id = i;
        if (id < 0) {
            d.reason = DENY_FULL;
            send_to(from, &d, sizeof d);
            return;
        }
        memset(&g_cl[id], 0, sizeof g_cl[id]);
        g_cl[id].used = 1;
        g_cl[id].addr = *from;
        memcpy(g_cl[id].nick, nick, sizeof nick);
        g_cl[id].model = j->model;
        g_cl[id].last_seen = now_ms();
        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &from->sin_addr, ip, sizeof ip);
        logf_("player %d '%s' joined from %s:%u", id, nick, ip, ntohs(from->sin_port));
        char msg[GTA3MP_CHAT_LEN];
        snprintf(msg, sizeof msg, "%s joined the server", nick);
        broadcast_chat(GTA3MP_SERVER_ID, msg);
        send_roster_all();
    }
    /* (re)send WELCOME: the client repeats JOIN until it gets one */
    pkt_s_welcome w;
    mp_hdr_init(&w.h, PKT_S_WELCOME);
    w.your_id = (uint8_t)id;
    w.max_players = (uint8_t)g_max;
    memset(w.server_name, 0, sizeof w.server_name);
    snprintf(w.server_name, sizeof w.server_name, "%s", g_name);
    send_to(from, &w, sizeof w);
    send_roster_to(id);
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
        if (i != id && g_cl[i].used)
            send_to(&g_cl[i].addr, &o, sizeof o);
}

static void handle_chat(int id, const pkt_c_chat *m, size_t len)
{
    client_t *c = &g_cl[id];
    pkt_chat_ack a;
    mp_hdr_init(&a.h, PKT_S_CHAT_ACK);
    a.msg_id = m->msg_id;
    send_to(&c->addr, &a, sizeof a);

    for (int i = 0; i < CHAT_DEDUP; i++)
        if (c->seen_ids[i] == m->msg_id)
            return;                                 /* duplicate */
    c->seen_ids[c->seen_pos] = m->msg_id;
    c->seen_pos = (c->seen_pos + 1) % CHAT_DEDUP;

    char text[GTA3MP_CHAT_LEN];
    size_t tl = len - (sizeof(pkt_c_chat) - GTA3MP_CHAT_LEN);
    if (tl >= GTA3MP_CHAT_LEN)
        tl = GTA3MP_CHAT_LEN - 1;
    memcpy(text, m->text, tl);
    text[tl] = 0;
    for (char *p = text; *p; p++)
        if ((unsigned char)*p < 0x20)
            *p = ' ';
    if (!text[0])
        return;
    logf_("<%s> %s", c->nick, text);
    broadcast_chat((uint8_t)id, text);
}

static void handle_packet(const struct sockaddr_in *from, const uint8_t *buf, size_t n)
{
    if (n < sizeof(mp_hdr))
        return;
    const mp_hdr *h = (const mp_hdr *)buf;
    if (h->magic != GTA3MP_PROTO_MAGIC)
        return;

    if (h->type == PKT_C_JOIN) {
        if (n >= sizeof(pkt_c_join))
            handle_join(from, (const pkt_c_join *)buf);
        return;
    }
    int id = find_client(from);
    if (id < 0)
        return;
    g_cl[id].last_seen = now_ms();

    switch (h->type) {
    case PKT_C_SYNC:
        if (n >= sizeof(pkt_c_sync))
            handle_sync(id, (const pkt_c_sync *)buf);
        break;
    case PKT_C_CHAT:
        if (n > sizeof(pkt_c_chat) - GTA3MP_CHAT_LEN && n <= sizeof(pkt_c_chat))
            handle_chat(id, (const pkt_c_chat *)buf, n);
        break;
    case PKT_C_CHAT_ACK:
        if (n >= sizeof(pkt_chat_ack)) {
            const pkt_chat_ack *a = (const pkt_chat_ack *)buf;
            client_t *c = &g_cl[id];
            for (int i = 0; i < c->q_len; i++) {
                if (c->q[i].msg_id == a->msg_id) {
                    memmove(&c->q[i], &c->q[i + 1], sizeof(out_chat) * (c->q_len - i - 1));
                    c->q_len--;
                    break;
                }
            }
        }
        break;
    case PKT_C_LEAVE:
        drop_client(id, "quit");
        break;
    }
}

static void pump_chat(uint64_t t)
{
    for (int i = 0; i < g_max; i++) {
        client_t *c = &g_cl[i];
        if (!c->used)
            continue;
        for (int k = 0; k < c->q_len; k++) {
            out_chat *m = &c->q[k];
            if (m->next_send > t)
                continue;
            if (m->tries >= CHAT_MAX_TRIES) {
                memmove(&c->q[k], &c->q[k + 1], sizeof(out_chat) * (c->q_len - k - 1));
                c->q_len--;
                k--;
                continue;
            }
            pkt_s_chat p;
            mp_hdr_init(&p.h, PKT_S_CHAT);
            p.msg_id = m->msg_id;
            p.from = m->from;
            size_t tl = strlen(m->text);
            memcpy(p.text, m->text, tl + 1);
            send_to(&c->addr, &p, CHAT_PKT_SIZE(tl));
            m->tries++;
            m->next_send = t + CHAT_RESEND_MS;
        }
    }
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
            kick_client(id, "Kicked by server");
        }
    } else if (strcmp(line, "/quit") == 0) {
        g_quit = 1;
    } else {
        logf_("<server> %s", line);
        broadcast_chat(GTA3MP_SERVER_ID, line);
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

int main(int argc, char **argv)
{
    int port = GTA3MP_DEFAULT_PORT, want_bot = 0, use_upnp = 0, ask_ip = 1;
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
        } else if (!strcmp(argv[i], "-bind") && i + 1 < argc) {
            snprintf(g_bind_ip, sizeof g_bind_ip, "%s", argv[++i]);
        } else {
            fprintf(stderr, "usage: %s [-p port] [-n name] [-m max_players] [-bot] [-upnp] [-noip] [-bind ip]\n",
                    argv[0]);
            return 1;
        }
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
#ifdef _WIN32
    SetConsoleCtrlHandler(on_console_event, TRUE);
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
    if (want_bot)
        bot_start();
    console_start();
    uint64_t next_roster = now_ms() + GTA3MP_ROSTER_MS;
    while (!g_quit) {
        int r = sock_wait(g_sock, 20);
        if (r > 0) {
            uint8_t buf[2048];
            for (int k = 0; k < 1024; k++) {
                struct sockaddr_in from;
                socklen_t_ fl = sizeof from;
                int n = (int)recvfrom(g_sock, (char *)buf, sizeof buf, 0, (struct sockaddr *)&from, &fl);
                if (n <= 0)
                    break;
                handle_packet(&from, buf, (size_t)n);
            }
        }
        char line[256];
        if (console_poll(line, sizeof line))
            console_line(line);
        uint64_t t = now_ms();
        for (int i = 0; i < g_max; i++)
            if (g_cl[i].used && !g_cl[i].is_bot && t - g_cl[i].last_seen > GTA3MP_TIMEOUT_MS)
                drop_client(i, "timeout");
        if (t >= next_roster) {
            send_roster_all();
            next_roster = t + GTA3MP_ROSTER_MS;
        }
        pump_chat(t);
        bot_tick(t);
    }
    for (int i = 0; i < g_max; i++)
        if (g_cl[i].used && !g_cl[i].is_bot)
            kick_client(i, "Server shutting down");
    if (g_upnp.mapped_port) {
        upnp_close_port(&g_upnp);
        logf_("UPnP: port mapping removed");
    }
    logf_("server stopped");
    return 0;
}
