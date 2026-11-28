/* GTA3MP client networking core. See mpnet.h. */
#include "mpnet.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define JOIN_RESEND_MS   500
#define CHAT_RESEND_MS   250
#define CHAT_MAX_TRIES   20
#define OUT_CHAT_MAX     8
#define IN_DEDUP         64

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

typedef struct {
    uint32_t id;
    int      tries;
    uint64_t next;
    char     text[GTA3MP_CHAT_LEN];
} out_chat_t;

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
static uint32_t g_chat_id;
static out_chat_t g_out[OUT_CHAT_MAX];
static int      g_out_len;
static uint32_t g_in_seen[IN_DEDUP];
static int      g_in_pos;

#define LOG(...) do { if (mpn_log) mpn_log(__VA_ARGS__); } while (0)

static void chat_push(uint8_t from, const char *text, uint64_t t)
{
    mpn_chat_line *l = &mpn_chat[mpn_chat_head];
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
    case MPN_CONNECTING: return "connecting...";
    case MPN_CONNECTED:  return "connected";
    case MPN_DENIED:
        switch (mpn_deny_reason) {
        case DENY_VERSION:  return "denied: version mismatch";
        case DENY_FULL:     return "denied: server is full";
        case DENY_BAD_NICK: return "denied: nick invalid or taken";
        }
        return "denied";
    case MPN_KICKED:     return "kicked";
    case MPN_LOST:       return "connection lost, reconnecting...";
    }
    return "?";
}

int mpn_send_chat(const char *text)
{
    int r = -1;
    pthread_mutex_lock(&g_mu);
    if (g_status == MPN_CONNECTED && text && text[0] && g_out_len < OUT_CHAT_MAX) {
        out_chat_t *m = &g_out[g_out_len++];
        m->id = ++g_chat_id;
        m->tries = 0;
        m->next = 0;
        snprintf(m->text, sizeof m->text, "%s", text);
        r = 0;
    }
    pthread_mutex_unlock(&g_mu);
    return r;
}

static void reset_session(void)
{
    memset(mpn_remote, 0, sizeof mpn_remote);
    mpn_my_id = -1;
    g_out_len = 0;
    memset(g_in_seen, 0, sizeof g_in_seen);
    g_in_pos = 0;
}

static void handle(const uint8_t *buf, size_t n, uint64_t now)
{
    if (n < sizeof(mp_hdr))
        return;
    const mp_hdr *h = (const mp_hdr *)buf;
    if (h->magic != GTA3MP_PROTO_MAGIC)
        return;
    g_last_rx = now;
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
            LOG("connected to '%s' as id %d", mpn_server_name, mpn_my_id);
        }
        break;
    }
    case PKT_S_DENY:
        if (n >= sizeof(pkt_s_deny) && g_status == MPN_CONNECTING) {
            mpn_deny_reason = ((const pkt_s_deny *)buf)->reason;
            g_status = MPN_DENIED;
            LOG("join denied, reason %d", mpn_deny_reason);
        }
        break;
    case PKT_S_KICK:
        if (n >= sizeof(pkt_s_kick)) {
            memcpy(mpn_kick_reason, ((const pkt_s_kick *)buf)->reason, sizeof mpn_kick_reason);
            mpn_kick_reason[sizeof mpn_kick_reason - 1] = 0;
            g_status = MPN_KICKED;
            reset_session();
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
    case PKT_S_CHAT: {
        const pkt_s_chat *c = (const pkt_s_chat *)buf;
        size_t hdr = sizeof(pkt_s_chat) - GTA3MP_CHAT_LEN;
        if (n <= hdr || n > sizeof(pkt_s_chat))
            return;
        pkt_chat_ack a;
        mp_hdr_init(&a.h, PKT_C_CHAT_ACK);
        a.msg_id = c->msg_id;
        sendp(&a, sizeof a);
        for (int i = 0; i < IN_DEDUP; i++)
            if (g_in_seen[i] == c->msg_id)
                return;
        g_in_seen[g_in_pos] = c->msg_id;
        g_in_pos = (g_in_pos + 1) % IN_DEDUP;
        char text[GTA3MP_CHAT_LEN];
        size_t tl = n - hdr;
        if (tl >= GTA3MP_CHAT_LEN)
            tl = GTA3MP_CHAT_LEN - 1;
        memcpy(text, c->text, tl);
        text[tl] = 0;
        chat_push(c->from, text, now);
        LOG("chat [%u] %s", c->from, text);
        break;
    }
    case PKT_S_CHAT_ACK: {
        if (n < sizeof(pkt_chat_ack))
            return;
        uint32_t id = ((const pkt_chat_ack *)buf)->msg_id;
        pthread_mutex_lock(&g_mu);
        for (int i = 0; i < g_out_len; i++) {
            if (g_out[i].id == id) {
                memmove(&g_out[i], &g_out[i + 1], sizeof(out_chat_t) * (g_out_len - i - 1));
                g_out_len--;
                break;
            }
        }
        pthread_mutex_unlock(&g_mu);
        break;
    }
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
    if (g_sock < 0)
        return;

    uint8_t buf[2048];
    for (int i = 0; i < 256; i++) {
        ssize_t n = recv(g_sock, buf, sizeof buf, 0);
        if (n <= 0)
            break;
        handle(buf, (size_t)n, now);
    }

    if (g_status == MPN_DENIED || g_status == MPN_KICKED)
        return;                              /* wait for user to reconfigure */

    if (g_status == MPN_CONNECTED && now - g_last_rx > GTA3MP_TIMEOUT_MS) {
        LOG("connection lost");
        g_status = MPN_LOST;
        reset_session();
    }

    if (g_status == MPN_CONNECTING || g_status == MPN_LOST) {
        if (now >= g_next_join) {
            pkt_c_join j;
            memset(&j, 0, sizeof j);
            mp_hdr_init(&j.h, PKT_C_JOIN);
            j.version = GTA3MP_PROTO_VERSION;
            j.model = g_model;
            memcpy(j.nick, g_nick, sizeof j.nick);
            sendp(&j, sizeof j);
            g_next_join = now + JOIN_RESEND_MS;
        }
        if (g_status == MPN_LOST && now - g_last_rx <= GTA3MP_TIMEOUT_MS)
            g_status = MPN_CONNECTING;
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
        pkt_chat_ack a;
        mp_hdr_init(&a.h, PKT_C_CHAT_ACK);
        a.msg_id = 0;
        sendp(&a, sizeof a);
        g_next_sync = now + 1000;
    }

    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < g_out_len; i++) {
        out_chat_t *m = &g_out[i];
        if (m->next > now)
            continue;
        if (m->tries >= CHAT_MAX_TRIES) {
            memmove(&g_out[i], &g_out[i + 1], sizeof(out_chat_t) * (g_out_len - i - 1));
            g_out_len--;
            i--;
            continue;
        }
        pkt_c_chat c;
        mp_hdr_init(&c.h, PKT_C_CHAT);
        c.msg_id = m->id;
        size_t tl = strlen(m->text);
        memcpy(c.text, m->text, tl + 1);
        sendp(&c, sizeof(pkt_c_chat) - GTA3MP_CHAT_LEN + tl + 1);
        m->tries++;
        m->next = now + CHAT_RESEND_MS;
    }
    pthread_mutex_unlock(&g_mu);
}
