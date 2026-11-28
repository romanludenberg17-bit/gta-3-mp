/* GTA3MP client networking core. See mpnet.h. */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "mpnet.h"
#include "reliable.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define JOIN_RESEND_MS   500

mpn_remote_t mpn_remote[GTA3MP_MAX_PLAYERS];
int  mpn_my_id = -1;
uint32_t mpn_tx_count, mpn_rx_count;
char mpn_server_name[32];
int  mpn_deny_reason;
char mpn_kick_reason[64];
mpn_chat_line mpn_chat[MPN_CHAT_LINES];
int mpn_chat_head;
int mpn_chat_count;
void (*mpn_log)(const char *fmt, ...);
void (*mpn_rpc_cb)(const uint8_t *data, size_t len);
void (*mpn_session_cb)(int started);

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static int      g_status = MPN_OFF;
static int      g_sock = -1;
static struct sockaddr_in g_srv;
static char     g_nick[GTA3MP_NICK_LEN];
static uint16_t g_model;
static int      g_reconfigured;       /* set by mpn_configure, consumed by tick */
static int      g_leave_pending;
static uint64_t g_last_rx, g_next_join, g_next_sync;
static uint32_t g_sync_seq;
static uint32_t g_session;
static int      g_ever_connected;      /* this configuration has been connected before */
static uint64_t g_sock_opened, g_rx_since_open;
static rel_chan g_rel;                 /* out: under g_mu; in (expected): ticking thread */
static uint64_t g_cfg_time, g_next_discover;
static uint32_t g_discover_nonce;
static int      g_lan_switched;

#define LOG(...) do { if (mpn_log) mpn_log(__VA_ARGS__); } while (0)

static void chat_push(uint8_t from, uint32_t color, const char *text, uint64_t t)
{
    mpn_chat_line *l = &mpn_chat[mpn_chat_head];
    l->color = color;
    if (from == GTA3MP_SERVER_ID)
        snprintf(l->text, sizeof l->text, "%s", text);
    else if (from < GTA3MP_MAX_PLAYERS && mpn_remote[from].nick[0])
        snprintf(l->text, sizeof l->text, "%s: %s", mpn_remote[from].nick, text);
    else
        snprintf(l->text, sizeof l->text, "[%u]: %s", from, text);
    l->t = t;
    l->from = from;
    mpn_chat_head = (mpn_chat_head + 1) % MPN_CHAT_LINES;
    if (mpn_chat_count < MPN_CHAT_LINES)
        mpn_chat_count++;
}

static void sendp(const void *p, size_t n)
{
    if (g_sock >= 0 && sendto(g_sock, p, n, 0, (const struct sockaddr *)&g_srv, sizeof g_srv) > 0)
        mpn_tx_count++;
}

static void close_sock(void)
{
    if (g_sock >= 0)
        close(g_sock);
    g_sock = -1;
}

static int open_sock(void)
{
    close_sock();
    g_sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (g_sock < 0)
        return -1;
    int fl = fcntl(g_sock, F_GETFL, 0);
    fcntl(g_sock, F_SETFL, fl | O_NONBLOCK);
    return 0;
}

int mpn_configure(const char *ip, int port, const char *nick, uint16_t model)
{
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, ip, &a.sin_addr) != 1 || port <= 0 || port > 65535)
        return -1;
    if (!mp_nick_valid(nick))
        return -2;
    pthread_mutex_lock(&g_mu);
    g_srv = a;
    snprintf(g_nick, sizeof g_nick, "%s", nick);
    g_model = model;
    g_reconfigured = 1;
    pthread_mutex_unlock(&g_mu);
    return 0;
}

void mpn_disconnect(void)
{
    pthread_mutex_lock(&g_mu);
    g_leave_pending = 1;
    pthread_mutex_unlock(&g_mu);
}

int mpn_status(void)
{
    return g_status;
}

const char *mpn_status_text(void)
{
    switch (g_status) {
    case MPN_OFF:        return "offline";
    case MPN_CONNECTING:
        return mpn_deny_reason == DENY_NICK_IN_USE ? "nick still online, waiting..." : "connecting...";
    case MPN_CONNECTED:  return "connected";
    case MPN_DENIED:
        switch (mpn_deny_reason) {
        case DENY_VERSION:  return "denied: version mismatch";
        case DENY_FULL:     return "denied: server is full";
        case DENY_BAD_NICK: return "denied: nick invalid or taken";
        case DENY_NICK_WORD: return "denied: forbidden word in the nick";
        }
        return "denied";
    case MPN_KICKED:     return "kicked";
    case MPN_LOST:       return "connection lost, reconnecting...";
    }
    return "?";
}

int mpn_send_rpc(const void *data, size_t len)
{
    int r = -1;
    pthread_mutex_lock(&g_mu);
    if (g_status == MPN_CONNECTED)
        r = rel_send(&g_rel, data, len);
    pthread_mutex_unlock(&g_mu);
    return r;
}

int mpn_send_chat(const char *text)
{
    if (!text || !text[0])
        return -1;
    rpc_w w;
    rpc_begin(&w, RPC_C_CHAT);
    rpc_str(&w, text);
    return mpn_send_rpc(w.buf, w.n);
}

static void reset_session(void)
{
    int was = mpn_my_id >= 0;
    memset(mpn_remote, 0, sizeof mpn_remote);
    mpn_my_id = -1;
    pthread_mutex_lock(&g_mu);
    rel_reset(&g_rel);
    pthread_mutex_unlock(&g_mu);
    if (was && mpn_session_cb)
        mpn_session_cb(0);
}

static uint32_t new_session_id(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    uint32_t v = (uint32_t)ts.tv_nsec ^ (uint32_t)ts.tv_sec * 2654435761u ^ (uint32_t)getpid() << 16;
    return v ? v : 1;
}

static void emit(void *ctx, const void *p, size_t n);

static void on_rpc(const uint8_t *d, size_t n, uint64_t now)
{
    if (d[0] == RPC_S_CHAT) {
        rpc_r r;
        rpc_rinit(&r, d, n);
        uint8_t from = rpc_ru8(&r);
        uint32_t color = rpc_ru32(&r);
        const char *text = rpc_rstr(&r);
        if (!r.err) {
            chat_push(from, color, text, now);
            LOG("chat [%u] %s", from, text);
        }
        return;
    }
    if (mpn_rpc_cb)
        mpn_rpc_cb(d, n);
}

static int ip_private(uint32_t a)        /* host order */
{
    return (a >> 24) == 10 || (a >> 24) == 127 || (a >> 20) == 0xAC1 || (a >> 16) == 0xC0A8 ||
           (a >> 22) == (100u << 2 | 1);    /* 100.64/10 */
}

static void on_discover(const pkt_discover *d, const struct sockaddr_in *from)
{
    if (d->nonce != g_discover_nonce || g_lan_switched || g_rx_since_open)
        return;
    if (from->sin_addr.s_addr == g_srv.sin_addr.s_addr)
        return;
    char want[16], pub[17];
    inet_ntop(AF_INET, &g_srv.sin_addr, want, sizeof want);
    memcpy(pub, d->public_ip, 16);
    pub[16] = 0;
    /* the same server: it knows its internet address and it is the one typed in,
     * or it does not know it and the typed address is an internet one */
    int same = pub[0] ? strcmp(pub, want) == 0 : !ip_private(ntohl(g_srv.sin_addr.s_addr));
    if (!same || from->sin_port != g_srv.sin_port)
        return;
    char got[16];
    inet_ntop(AF_INET, &from->sin_addr, got, sizeof got);
    LOG("%s does not answer from inside its network; using the LAN address %s", want, got);
    g_srv.sin_addr = from->sin_addr;
    g_lan_switched = 1;
    g_next_join = 0;
}

static void handle(const uint8_t *buf, size_t n, uint64_t now)
{
    if (n < sizeof(mp_hdr))
        return;
    const mp_hdr *h = (const mp_hdr *)buf;
    if (h->magic != GTA3MP_PROTO_MAGIC)
        return;
    g_last_rx = now;
    g_rx_since_open++;
    if (mpn_rx_count++ == 0)
        LOG("first packet from the server received (type %d)", h->type);

    switch (h->type) {
    case PKT_S_WELCOME: {
        if (n < sizeof(pkt_s_welcome))
            return;
        const pkt_s_welcome *w = (const pkt_s_welcome *)buf;
        if (g_status != MPN_CONNECTED) {
            mpn_my_id = w->your_id;
            memcpy(mpn_server_name, w->server_name, sizeof mpn_server_name);
            mpn_server_name[sizeof mpn_server_name - 1] = 0;
            g_status = MPN_CONNECTED;
            g_ever_connected = 1;
            mpn_deny_reason = 0;
            LOG("connected to '%s' as id %d", mpn_server_name, mpn_my_id);
            if (mpn_session_cb)
                mpn_session_cb(1);
        }
        break;
    }
    case PKT_S_DENY:
        if (n >= sizeof(pkt_s_deny) && (g_status == MPN_CONNECTING || g_status == MPN_LOST)) {
            int reason = ((const pkt_s_deny *)buf)->reason;
            if (reason == DENY_NICK_IN_USE) {
                /* the nick's old session (lost phone connection, second socket)
                 * is still on the server: it is taken over once it goes quiet */
                mpn_deny_reason = reason;
                break;
            }
            if (reason == DENY_BAD_NICK && g_ever_connected) {
                /* our old session (old address) is still on the server: it is
                 * released after a few quiet seconds, keep trying */
                break;
            }
            mpn_deny_reason = reason;
            g_status = MPN_DENIED;
            LOG("join denied, reason %d", mpn_deny_reason);
        }
        break;
    case PKT_S_KICK:
        if (n >= sizeof(pkt_s_kick)) {
            memcpy(mpn_kick_reason, ((const pkt_s_kick *)buf)->reason, sizeof mpn_kick_reason);
            mpn_kick_reason[sizeof mpn_kick_reason - 1] = 0;
            reset_session();
            if (!strcmp(mpn_kick_reason, GTA3MP_KICK_REJOIN)) {
                /* the server lost track of our session: join again right away */
                LOG("server asked to rejoin");
                g_session = new_session_id();
                g_status = MPN_CONNECTING;
                g_next_join = 0;
                break;
            }
            g_status = MPN_KICKED;
            LOG("kicked: %s", mpn_kick_reason);
        }
        break;
    case PKT_S_ROSTER: {
        const pkt_s_roster *r = (const pkt_s_roster *)buf;
        if (n < sizeof(mp_hdr) + 1 || r->count > GTA3MP_MAX_PLAYERS || n < ROSTER_PKT_SIZE(r->count))
            return;
        int present[GTA3MP_MAX_PLAYERS] = {0};
        for (int i = 0; i < r->count; i++) {
            const mp_roster_entry *e = &r->e[i];
            if (e->id >= GTA3MP_MAX_PLAYERS)
                continue;
            present[e->id] = 1;
            mpn_remote_t *p = &mpn_remote[e->id];
            if (!p->used || strncmp(p->nick, e->nick, GTA3MP_NICK_LEN) != 0) {
                memset(p, 0, sizeof *p);
                p->used = 1;
            }
            memcpy(p->nick, e->nick, GTA3MP_NICK_LEN);
            p->nick[GTA3MP_NICK_LEN - 1] = 0;
            p->model = e->model;
            p->role = e->role;
        }
        for (int i = 0; i < GTA3MP_MAX_PLAYERS; i++)
            if (!present[i] && mpn_remote[i].used)
                memset(&mpn_remote[i], 0, sizeof mpn_remote[i]);
        break;
    }
    case PKT_S_SYNC: {
        if (n < sizeof(pkt_s_sync))
            return;
        const pkt_s_sync *s = (const pkt_s_sync *)buf;
        if (s->id >= GTA3MP_MAX_PLAYERS || s->id == mpn_my_id)
            return;
        mpn_remote_t *p = &mpn_remote[s->id];
        if (!p->used)
            return;                       /* wait for the roster */
        if (p->has_state && (int32_t)(s->seq - p->seq) <= 0)
            return;                       /* old / duplicate */
        if (p->has_state) {
            p->prev = p->st;
            p->t_prev = p->t_st;
        } else {
            p->prev = s->st;
            p->t_prev = now;
        }
        p->st = s->st;
        p->t_st = now;
        p->seq = s->seq;
        p->has_state = 1;
        break;
    }
    case PKT_S_REL: {
        if (g_status != MPN_CONNECTED)
            return;
        const uint8_t *d = NULL;
        size_t dl = 0;
        if (rel_accept(&g_rel, buf, n, &d, &dl))
            on_rpc(d, dl, now);
        pkt_rel_ack a;
        mp_hdr_init(&a.h, PKT_C_REL_ACK);
        a.ack = rel_ack_value(&g_rel);
        sendp(&a, sizeof a);
        break;
    }
    case PKT_S_REL_ACK:
        if (n >= sizeof(pkt_rel_ack)) {
            pthread_mutex_lock(&g_mu);
            rel_on_ack(&g_rel, ((const pkt_rel_ack *)buf)->ack);
            pthread_mutex_unlock(&g_mu);
        }
        break;
    }
}

void mpn_tick(uint64_t now, const mp_state *local)
{
    pthread_mutex_lock(&g_mu);
    int reconf = g_reconfigured, leave = g_leave_pending;
    g_reconfigured = g_leave_pending = 0;
    pthread_mutex_unlock(&g_mu);

    if (leave && g_sock >= 0) {
        pkt_c_leave l;
        mp_hdr_init(&l.h, PKT_C_LEAVE);
        sendp(&l, sizeof l);
        close_sock();
        reset_session();
        g_status = MPN_OFF;
    }
    if (reconf) {
        if (g_sock >= 0) {
            pkt_c_leave l;
            mp_hdr_init(&l.h, PKT_C_LEAVE);
            sendp(&l, sizeof l);
        }
        reset_session();
        mpn_tx_count = mpn_rx_count = 0;
        g_session = new_session_id();
        g_ever_connected = 0;
        g_sock_opened = now;
        g_rx_since_open = 0;
        g_cfg_time = now;
        g_lan_switched = 0;
        g_discover_nonce = 0;
        if (open_sock() == 0) {
            g_status = MPN_CONNECTING;
            g_next_join = 0;
            g_last_rx = now;
            LOG("connecting as '%s'", g_nick);
        } else {
            g_status = MPN_OFF;
            LOG("socket() failed: %d", errno);
        }
    }
    if (g_sock < 0 && (g_status == MPN_LOST || g_status == MPN_CONNECTING) &&
        now - g_sock_opened > 2000) {
        g_sock_opened = now;                 /* no network a moment ago: try again */
        if (open_sock() == 0)
            g_next_join = 0;
    }
    if (g_sock < 0)
        return;

    uint8_t buf[2048];
    for (int i = 0; i < 256; i++) {
        struct sockaddr_in from;
        socklen_t fl = sizeof from;
        ssize_t n = recvfrom(g_sock, buf, sizeof buf, 0, (struct sockaddr *)&from, &fl);
        if (n <= 0)
            break;
        if ((size_t)n >= sizeof(pkt_discover) && ((const mp_hdr *)buf)->magic == GTA3MP_PROTO_MAGIC &&
            ((const mp_hdr *)buf)->type == PKT_S_DISCOVER) {
            on_discover((const pkt_discover *)buf, &from);
            continue;
        }
        handle(buf, (size_t)n, now);
    }
    /* the configured address does not answer: maybe it is our own router's
     * public IP (no NAT loopback). Ask the LAN for the same server. */
    if ((g_status == MPN_CONNECTING || g_status == MPN_LOST) && !g_lan_switched &&
        now - g_cfg_time > 2000 && now >= g_next_discover && !g_rx_since_open) {
        g_next_discover = now + 2000;
        if (!g_discover_nonce)
            g_discover_nonce = (uint32_t)now ^ 0x9e3779b9u;
        pkt_discover d;
        memset(&d, 0, sizeof d);
        mp_hdr_init(&d.h, PKT_C_DISCOVER);
        d.nonce = g_discover_nonce;
        d.port = ntohs(g_srv.sin_port);
        int one = 1;
        setsockopt(g_sock, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
        struct sockaddr_in b = g_srv;
        b.sin_addr.s_addr = htonl(INADDR_BROADCAST);
        sendto(g_sock, &d, sizeof d, 0, (const struct sockaddr *)&b, sizeof b);
    }

    if (g_status == MPN_DENIED || g_status == MPN_KICKED)
        return;                              /* wait for user to reconfigure */

    if (g_status == MPN_CONNECTED && now - g_last_rx > GTA3MP_TIMEOUT_MS) {
        LOG("connection lost");
        g_status = MPN_LOST;
        g_sock_opened = now;
        g_rx_since_open = 0;
        reset_session();
        g_session = new_session_id();     /* the server must start a fresh session */
    }

    if (g_status == MPN_CONNECTING || g_status == MPN_LOST) {
        if (now >= g_next_join) {
            pkt_c_join j;
            memset(&j, 0, sizeof j);
            mp_hdr_init(&j.h, PKT_C_JOIN);
            j.version = GTA3MP_PROTO_VERSION;
            j.model = g_model;
            memcpy(j.nick, g_nick, sizeof j.nick);
            j.session = g_session;
            sendp(&j, sizeof j);
            g_next_join = now + JOIN_RESEND_MS;
        }
        if (g_status == MPN_LOST && now - g_last_rx <= GTA3MP_TIMEOUT_MS)
            g_status = MPN_CONNECTING;
        /* nothing comes back on this socket: the network or the NAT mapping
         * changed (Wi-Fi <-> mobile, phone sleep). A fresh socket = a fresh mapping. */
        if (g_ever_connected && !g_rx_since_open && now - g_sock_opened > 4000) {
            LOG("no answer on the current socket, opening a new one");
            g_sock_opened = now;
            if (open_sock() == 0)
                g_next_join = 0;
        }
        return;
    }

    /* connected */
    if (local && now >= g_next_sync) {
        pkt_c_sync s;
        mp_hdr_init(&s.h, PKT_C_SYNC);
        s.seq = ++g_sync_seq;
        s.st = *local;
        sendp(&s, sizeof s);
        g_next_sync = now + 1000 / GTA3MP_SYNC_HZ;
    } else if (!local && now >= g_next_sync) {
        /* keep-alive while there is no ped (menu, loading) */
        mp_hdr ping;
        mp_hdr_init(&ping, PKT_C_PING);
        sendp(&ping, sizeof ping);
        g_next_sync = now + 1000;
    }

    pthread_mutex_lock(&g_mu);
    rel_pump(&g_rel, now, PKT_C_REL, emit, NULL);
    pthread_mutex_unlock(&g_mu);
}

static void emit(void *ctx, const void *p, size_t n)
{
    (void)ctx;
    sendp(p, n);
}
