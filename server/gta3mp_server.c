/*
 * GTA3MP dedicated server.
 *
 *   cc -O2 -o gta3mp-server server/gta3mp_server.c
 *   ./gta3mp-server [-p port] [-n "Server name"] [-m max_players]
 *
 * Single-threaded UDP relay: accepts JOIN, relays SYNC to all other players,
 * broadcasts the roster every second, delivers chat reliably, times out
 * silent clients. Console: type a line to send it as a server chat message,
 * "/list" to list players, "/kick <id>" to kick.
 *
 * -bot adds a test player "TestBot" that runs in a circle around the first
 * real player, so the client can be tested with a single phone.
 */
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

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
static int g_sock = -1;
static char g_name[32] = "GTA3MP Server";
static volatile sig_atomic_t g_quit;

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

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
    sendto(g_sock, p, n, 0, (const struct sockaddr *)a, sizeof *a);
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

int main(int argc, char **argv)
{
    int port = GTA3MP_DEFAULT_PORT, want_bot = 0;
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
        } else {
            fprintf(stderr, "usage: %s [-p port] [-n name] [-m max_players] [-bot]\n", argv[0]);
            return 1;
        }
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    g_sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (g_sock < 0) {
        perror("socket");
        return 1;
    }
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons((uint16_t)port);
    if (bind(g_sock, (struct sockaddr *)&a, sizeof a) < 0) {
        perror("bind");
        return 1;
    }
    logf_("GTA3MP server '%s' listening on UDP %d (protocol v%d, max %d players)", g_name, port,
          GTA3MP_PROTO_VERSION, g_max);

    if (want_bot)
        bot_start();
    int console = isatty(0);
    uint64_t next_roster = now_ms() + GTA3MP_ROSTER_MS;
    while (!g_quit) {
        struct pollfd pf[2] = {{g_sock, POLLIN, 0}, {0, POLLIN, 0}};
        int r = poll(pf, console ? 2 : 1, 20);
        if (r < 0 && errno != EINTR)
            break;
        if (r > 0 && (pf[0].revents & POLLIN)) {
            uint8_t buf[2048];
            for (;;) {
                struct sockaddr_in from;
                socklen_t fl = sizeof from;
                ssize_t n = recvfrom(g_sock, buf, sizeof buf, MSG_DONTWAIT,
                                     (struct sockaddr *)&from, &fl);
                if (n <= 0)
                    break;
                handle_packet(&from, buf, (size_t)n);
            }
        }
        if (console && r > 0 && (pf[1].revents & POLLIN)) {
            char line[256];
            if (fgets(line, sizeof line, stdin))
                console_line(line);
            else
                console = 0;
        }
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
    logf_("server stopped");
    return 0;
}
