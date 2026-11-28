/*
 * Reliable, ordered message channel over UDP (header-only, used by both the
 * server and the client).
 *
 * Sender: rel_send() queues an RPC (first byte = RPC id); rel_pump() (re)sends
 * the first REL_WINDOW queued messages every REL_RESEND_MS; rel_on_ack()
 * drops everything up to the cumulative ack.
 * Receiver: rel_accept() delivers only the next expected seq (older = duplicate,
 * newer = dropped and resent later), then the receiver acks `expected - 1`.
 *
 * Also: rpc_w / rpc_r, a tiny little-endian (de)serializer for payloads.
 */
#ifndef GTA3MP_RELIABLE_H
#define GTA3MP_RELIABLE_H

#include <stdint.h>
#include <string.h>

#include "protocol.h"

#define REL_QUEUE      256
#define REL_WINDOW     16
#define REL_RESEND_MS  150

/* Big RPCs are split into fragments of at most GTA3MP_REL_FRAG bytes (mobile
 * networks silently drop UDP packets near 1500 bytes); a fragment's len has
 * REL_MORE set when more fragments of the same RPC follow. */
#define REL_MORE       0x8000

typedef struct {
    uint32_t seq;
    uint16_t len;           /* incl. REL_MORE */
    uint64_t next;          /* next (re)send time */
    uint8_t  data[GTA3MP_REL_FRAG];
} rel_msg;

typedef struct {
    /* sending side */
    uint32_t next_seq;      /* last assigned seq */
    int      n;
    rel_msg  q[REL_QUEUE];
    /* receiving side */
    uint32_t expected;      /* next seq to deliver */
    int      overflow;      /* messages dropped because the queue was full */
    size_t   asm_len;       /* reassembly of a fragmented RPC */
    int      asm_bad;
    uint8_t  asm_buf[GTA3MP_REL_PAYLOAD];
} rel_chan;

static inline void rel_reset(rel_chan *c)
{
    c->next_seq = 0;
    c->n = 0;
    c->expected = 1;
    c->overflow = 0;
    c->asm_len = 0;
    c->asm_bad = 0;
}

/* queue a message; returns 0, or -1 if the queue is full or it is too big */
static inline int rel_send(rel_chan *c, const void *data, size_t len)
{
    if (len == 0 || len > GTA3MP_REL_PAYLOAD)
        return -1;
    int frags = (int)((len + GTA3MP_REL_FRAG - 1) / GTA3MP_REL_FRAG);
    if (c->n + frags > REL_QUEUE) {
        c->overflow++;
        return -1;
    }
    const uint8_t *src = (const uint8_t *)data;
    for (int f = 0; f < frags; f++) {
        size_t part = len - (size_t)f * GTA3MP_REL_FRAG;
        if (part > GTA3MP_REL_FRAG)
            part = GTA3MP_REL_FRAG;
        rel_msg *m = &c->q[c->n++];
        m->seq = ++c->next_seq;
        m->len = (uint16_t)(part | (f + 1 < frags ? REL_MORE : 0));
        m->next = 0;
        memcpy(m->data, src + (size_t)f * GTA3MP_REL_FRAG, part);
    }
    return 0;
}

/* send due messages with `emit(ctx, packet, size)`; `type` is PKT_C_REL or PKT_S_REL */
static inline void rel_pump(rel_chan *c, uint64_t now, uint8_t type,
                            void (*emit)(void *ctx, const void *pkt, size_t n), void *ctx)
{
    for (int i = 0; i < c->n && i < REL_WINDOW; i++) {
        rel_msg *m = &c->q[i];
        if (m->next > now)
            continue;
        pkt_rel p;
        mp_hdr_init(&p.h, type);
        size_t l = m->len & ~REL_MORE;
        p.seq = m->seq;
        p.len = m->len;
        memcpy(p.data, m->data, l);
        emit(ctx, &p, REL_PKT_SIZE(l));
        m->next = now + REL_RESEND_MS;
    }
}

static inline void rel_on_ack(rel_chan *c, uint32_t ack)
{
    int k = 0;
    while (k < c->n && (int32_t)(c->q[k].seq - ack) <= 0)
        k++;
    if (k) {
        memmove(&c->q[0], &c->q[k], sizeof(rel_msg) * (size_t)(c->n - k));
        c->n -= k;
    }
}

/* validate an incoming PKT_*_REL; returns 1 = a complete RPC is ready in
 * data/len, 0 = nothing to deliver (ack anyway) */
static inline int rel_accept(rel_chan *c, const void *buf, size_t n, const uint8_t **data, size_t *len)
{
    const pkt_rel *p = (const pkt_rel *)buf;
    if (n < REL_PKT_SIZE(1))
        return 0;
    size_t l = p->len & ~REL_MORE;
    if (l == 0 || l > GTA3MP_REL_FRAG || n < REL_PKT_SIZE(l))
        return 0;
    if (p->seq != c->expected)
        return 0;
    c->expected++;
    if (c->asm_len + l > sizeof c->asm_buf)
        c->asm_bad = 1;
    else
        memcpy(c->asm_buf + c->asm_len, p->data, l);
    c->asm_len += l;
    if (p->len & REL_MORE)
        return 0;
    int bad = c->asm_bad;
    *data = c->asm_buf;
    *len = c->asm_len;
    c->asm_len = 0;
    c->asm_bad = 0;
    return !bad;
}

static inline uint32_t rel_ack_value(const rel_chan *c)
{
    return c->expected - 1;
}

/* ---- payload writer / reader --------------------------------------------- */
typedef struct {
    uint8_t buf[GTA3MP_REL_PAYLOAD];
    size_t  n;
    int     err;
} rpc_w;

static inline void rpc_begin(rpc_w *w, uint8_t id) { w->n = 0; w->err = 0; w->buf[w->n++] = id; }
static inline void rpc_put(rpc_w *w, const void *p, size_t n)
{
    if (w->n + n > sizeof w->buf) { w->err = 1; return; }
    memcpy(w->buf + w->n, p, n);
    w->n += n;
}
static inline void rpc_u8(rpc_w *w, uint8_t v) { rpc_put(w, &v, 1); }
static inline void rpc_u16(rpc_w *w, uint16_t v) { rpc_put(w, &v, 2); }
static inline void rpc_i16(rpc_w *w, int16_t v) { rpc_put(w, &v, 2); }
static inline void rpc_u32(rpc_w *w, uint32_t v) { rpc_put(w, &v, 4); }
static inline void rpc_i32(rpc_w *w, int32_t v) { rpc_put(w, &v, 4); }
static inline void rpc_f32(rpc_w *w, float v) { rpc_put(w, &v, 4); }
/* NUL-terminated string, truncated to fit (UTF-8 safe: never splits a sequence) */
static inline void rpc_str(rpc_w *w, const char *s)
{
    size_t room = sizeof w->buf - w->n;
    if (room == 0) { w->err = 1; return; }
    size_t l = strlen(s);
    if (l > room - 1) {
        l = room - 1;
        while (l > 0 && ((unsigned char)s[l] & 0xC0) == 0x80)
            l--;
    }
    rpc_put(w, s, l);
    rpc_u8(w, 0);
}

typedef struct {
    const uint8_t *p;
    size_t n, i;
    int err;
} rpc_r;

static inline void rpc_rinit(rpc_r *r, const uint8_t *p, size_t n) { r->p = p; r->n = n; r->i = 1; r->err = 0; }
static inline int rpc_get(rpc_r *r, void *out, size_t n)
{
    if (r->i + n > r->n) { r->err = 1; memset(out, 0, n); return -1; }
    memcpy(out, r->p + r->i, n);
    r->i += n;
    return 0;
}
static inline uint8_t rpc_ru8(rpc_r *r) { uint8_t v; rpc_get(r, &v, 1); return v; }
static inline uint16_t rpc_ru16(rpc_r *r) { uint16_t v; rpc_get(r, &v, 2); return v; }
static inline int16_t rpc_ri16(rpc_r *r) { int16_t v; rpc_get(r, &v, 2); return v; }
static inline uint32_t rpc_ru32(rpc_r *r) { uint32_t v; rpc_get(r, &v, 4); return v; }
static inline int32_t rpc_ri32(rpc_r *r) { int32_t v; rpc_get(r, &v, 4); return v; }
static inline float rpc_rf32(rpc_r *r) { float v; rpc_get(r, &v, 4); return v; }
/* returns a pointer into the payload (always NUL-terminated within bounds) or "" */
static inline const char *rpc_rstr(rpc_r *r)
{
    const char *s = (const char *)r->p + r->i;
    size_t k = r->i;
    while (k < r->n && r->p[k])
        k++;
    if (k >= r->n) { r->err = 1; r->i = r->n; return ""; }
    r->i = k + 1;
    return s;
}

#endif
