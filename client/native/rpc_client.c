/* Server RPCs on the client. See rpc_client.h. */
#include "rpc_client.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../../shared/mpnet.h"
#include "../../shared/reliable.h"
#include "crash.h"
#include "game.h"
#include "../../shared/skins.h"

#define MAX_MARKERS     512
#define MAX_BLIPS       20      /* the game has 32 blip slots in total */
#define BLIP_RANGE      450.f
#define UI_QUEUE        8
#define UI_LEN          4200

typedef struct {
    int     used;
    float   x, y, z, radius;
    uint8_t color, sprite, flags;
    int     ground_known;       /* z was given or found */
    int     blip;               /* radar handle or -1 */
    int     inside;
    int     sent;               /* MARKER_IN was sent (global markers: via the action button) */
} marker_t;

static marker_t g_m[MAX_MARKERS];
static int      g_prompt = -1;       /* global marker the player stands in (action button) */
static int      g_blips_dirty;

static int      g_money_set;
static int32_t  g_money;
static int      g_pos_pending;
static float    g_pos[4];
static int      g_health_pending;
static float    g_health[2];
static int      g_wanted_pending;
static int      g_wanted;
static int      g_spawn_set;
static float    g_spawn[4];
static int      g_dead;              /* local player is dead: DEATH sent */
static void    *g_spawn_ped;         /* ped we reported RPC_C_SPAWN for */

static int      g_init;
/* combat RPCs, recorded on the ticking thread, applied on the game thread */
#define HIT_QUEUE 32
static struct { int attacker, weapon, piece; float dmg; } g_hits[HIT_QUEUE];
static int      g_hit_n;
static struct { int weapon, ammo; } g_give[16];
static int      g_give_n;
static int      g_reset_weapons;
static car_req  g_carreq;
static int      g_carreq_pending;
static dealer_req g_dealer;
static int      g_dealer_pending;

int rpcc_take_car_request(car_req *out)
{
    if (!g_carreq_pending)
        return 0;
    g_carreq_pending = 0;
    *out = g_carreq;
    return 1;
}

int rpcc_take_dealer(dealer_req *out)
{
    if (!g_dealer_pending)
        return 0;
    g_dealer_pending = 0;
    *out = g_dealer;
    return 1;
}
static int      g_skin_want = -1;     /* from the server */
static int      g_skin_cur;           /* worn now (0 = the game's own Claude) */
static void    *g_skin_ped;           /* ped g_skin_cur applies to */

static char     g_ui[UI_QUEUE][UI_LEN];
static int      g_ui_head, g_ui_n;

static void ui_push(const char *s)
{
    if (g_ui_n == UI_QUEUE) {                    /* drop the oldest */
        g_ui_head = (g_ui_head + 1) % UI_QUEUE;
        g_ui_n--;
    }
    snprintf(g_ui[(g_ui_head + g_ui_n) % UI_QUEUE], UI_LEN, "%s", s);
    g_ui_n++;
}

int rpcc_poll_ui(char *out, size_t cap)
{
    if (!g_ui_n)
        return 0;
    snprintf(out, cap, "%s", g_ui[g_ui_head]);
    g_ui_head = (g_ui_head + 1) % UI_QUEUE;
    g_ui_n--;
    return 1;
}

void rpcc_dialog_response(int id, int button, int item, const char *text)
{
    rpc_w w;
    rpc_begin(&w, RPC_C_DIALOG);
    rpc_u16(&w, (uint16_t)id);
    rpc_u8(&w, (uint8_t)button);
    rpc_i16(&w, (int16_t)item);
    rpc_str(&w, text ? text : "");
    mpn_send_rpc(w.buf, w.n);
}

#define mp_log_rpc(...) do { if (mpn_log) mpn_log(__VA_ARGS__); } while (0)

static void send_simple(uint8_t rpc)
{
    mpn_send_rpc(&rpc, 1);
}

static void send_marker(uint8_t rpc, int id)
{
    rpc_w w;
    rpc_begin(&w, rpc);
    rpc_u16(&w, (uint16_t)id);
    mpn_send_rpc(w.buf, w.n);
}

/* ---- network thread: record -------------------------------------------- */
static void field(char *dst, size_t cap, size_t *n, const char *s)
{
    /* '\x1f' separates fields: replace it inside server text */
    if (*n && *n + 1 < cap)
        dst[(*n)++] = '\x1f';
    for (; *s && *n + 1 < cap; s++)
        dst[(*n)++] = *s == '\x1f' ? ' ' : *s;
    dst[*n] = 0;
}

static void init_once(void)
{
    if (g_init)
        return;
    g_init = 1;
    for (int i = 0; i < MAX_MARKERS; i++)
        g_m[i].blip = -1;
}

void rpcc_on_rpc(const uint8_t *d, size_t len)
{
    init_once();
    rpc_r r;
    rpc_rinit(&r, d, len);
    switch (d[0]) {
    case RPC_S_DIALOG: {
        char ev[UI_LEN], num[16];
        size_t n = 0;
        ev[0] = 0;
        int id = rpc_ru16(&r), style = rpc_ru8(&r);
        field(ev, sizeof ev, &n, "D");
        snprintf(num, sizeof num, "%d", id);
        field(ev, sizeof ev, &n, num);
        snprintf(num, sizeof num, "%d", style);
        field(ev, sizeof ev, &n, num);
        for (int i = 0; i < 4; i++)
            field(ev, sizeof ev, &n, rpc_rstr(&r));
        if (!r.err)
            ui_push(ev);
        break;
    }
    case RPC_S_GAMETEXT: {
        char ev[UI_LEN], num[16];
        size_t n = 0;
        ev[0] = 0;
        int ms = rpc_ru16(&r), style = rpc_ru8(&r);
        field(ev, sizeof ev, &n, "T");
        snprintf(num, sizeof num, "%d", ms);
        field(ev, sizeof ev, &n, num);
        snprintf(num, sizeof num, "%d", style);
        field(ev, sizeof ev, &n, num);
        field(ev, sizeof ev, &n, rpc_rstr(&r));
        if (!r.err)
            ui_push(ev);
        break;
    }
    case RPC_S_MONEY:
        g_money = rpc_ri32(&r);
        g_money_set = !r.err;
        break;
    case RPC_S_POS:
        for (int i = 0; i < 4; i++)
            g_pos[i] = rpc_rf32(&r);
        g_pos_pending = !r.err;
        break;
    case RPC_S_HEALTH:
        g_health[0] = rpc_rf32(&r);
        g_health[1] = rpc_rf32(&r);
        g_health_pending = !r.err;
        break;
    case RPC_S_SKIN: {
        int id = rpc_ru16(&r);
        if (!r.err && id < MP_SKIN_COUNT)
            g_skin_want = id;
        break;
    }
    case RPC_S_HIT: {
        int a = rpc_ru8(&r), w = rpc_ru8(&r);
        float dmg = rpc_rf32(&r);
        int piece = rpc_ru8(&r);
        if (!r.err && g_hit_n < HIT_QUEUE && dmg > 0 && dmg < 1000.f) {
            g_hits[g_hit_n].attacker = a;
            g_hits[g_hit_n].weapon = w;
            g_hits[g_hit_n].piece = piece;
            g_hits[g_hit_n].dmg = dmg;
            g_hit_n++;
        }
        break;
    }
    case RPC_S_WEAPON: {
        int w = rpc_ru8(&r), a = rpc_ru16(&r);
        if (!r.err && g_give_n < 16) {
            g_give[g_give_n].weapon = w;
            g_give[g_give_n].ammo = a;
            g_give_n++;
        }
        break;
    }
    case RPC_S_SPAWN_CAR: {
        car_req c;
        c.model = rpc_ru16(&r);
        c.x = rpc_rf32(&r);
        c.y = rpc_rf32(&r);
        c.z = rpc_rf32(&r);
        c.h = rpc_rf32(&r);
        c.c1 = rpc_ru8(&r);
        c.c2 = rpc_ru8(&r);
        c.warp = rpc_ru8(&r);
        if (!r.err) {
            g_carreq = c;
            g_carreq_pending = 1;
        }
        break;
    }
    case RPC_S_DEALER: {
        dealer_req dl;
        char ev[UI_LEN], num[24];
        size_t n = 0;
        ev[0] = 0;
        memset(&dl, 0, sizeof dl);
        dl.dialog = rpc_ru16(&r);
        for (int i = 0; i < 4; i++)
            dl.car[i] = rpc_rf32(&r);
        for (int i = 0; i < 3; i++)
            dl.cam[i] = rpc_rf32(&r);
        int cnt = rpc_ru8(&r);
        field(ev, sizeof ev, &n, "C");
        snprintf(num, sizeof num, "%d", dl.dialog);
        field(ev, sizeof ev, &n, num);
        for (int i = 0; i < cnt && !r.err; i++) {
            int model = rpc_ru16(&r);
            int price = rpc_ri32(&r);
            const char *name = rpc_rstr(&r);
            if (i < DEALER_MAX) {
                dl.model[dl.n++] = model;
                field(ev, sizeof ev, &n, name);
                snprintf(num, sizeof num, "%d", price);
                field(ev, sizeof ev, &n, num);
            }
        }
        if (r.err)
            break;
        g_dealer = dl;
        g_dealer_pending = 1;
        if (dl.n > 0)
            ui_push(ev);                     /* Java: the showroom panel */
        break;
    }
    case RPC_S_RESET_WEAPONS:
        g_reset_weapons = 1;
        g_give_n = 0;
        break;
    case RPC_S_WANTED:
        g_wanted = rpc_ru8(&r);
        g_wanted_pending = !r.err;
        break;
    case RPC_S_SPAWNPOINT:
        for (int i = 0; i < 4; i++)
            g_spawn[i] = rpc_rf32(&r);
        g_spawn_set = !r.err;
        break;
    case RPC_S_MARKER: {
        int id = rpc_ru16(&r);
        marker_t m;
        memset(&m, 0, sizeof m);
        m.x = rpc_rf32(&r);
        m.y = rpc_rf32(&r);
        m.z = rpc_rf32(&r);
        m.radius = rpc_rf32(&r);
        m.color = rpc_ru8(&r);
        m.sprite = rpc_ru8(&r);
        m.flags = rpc_ru8(&r);
        if (r.err || id >= MAX_MARKERS)
            break;
        marker_t *o = &g_m[id];
        int old_blip = o->blip;           /* -1, a live handle, or one waiting to be cleared */
        m.used = 1;
        m.ground_known = m.z > -99.f;
        m.inside = o->used ? o->inside : 0;
        m.blip = old_blip;
        if (old_blip != -1 && (!o->used || o->x != m.x || o->y != m.y || o->color != m.color ||
                               o->sprite != m.sprite))
            m.blip = old_blip | 0x40000000;   /* stale: the game thread clears and re-creates it */
        *o = m;
        g_blips_dirty = 1;
        break;
    }
    case RPC_S_MARKER_DEL: {
        int id = rpc_ru16(&r);
        if (r.err)
            break;
        for (int i = 0; i < MAX_MARKERS; i++) {
            if ((id == 0xFFFF || id == i) && g_m[i].used) {
                g_m[i].used = 0;              /* blip cleared on the game thread */
                g_blips_dirty = 1;
            }
        }
        break;
    }
    }
}

void rpcc_on_session(int started)
{
    (void)started;
    /* a new or ended session: forget everything the server told us */
    for (int i = 0; i < MAX_MARKERS; i++)
        g_m[i].used = 0;
    g_blips_dirty = 1;
    g_money_set = g_pos_pending = g_health_pending = g_wanted_pending = g_spawn_set = 0;
    g_dead = 0;
    g_spawn_ped = NULL;
    g_skin_want = -1;
    g_ui_n = 0;
    g_hit_n = g_give_n = g_reset_weapons = 0;
    g_prompt = -1;
    for (int i = 0; i < MAX_MARKERS; i++)
        g_m[i].sent = 0;
}

void rpcc_world_reset(void)
{
    g_init = 1;
    for (int i = 0; i < MAX_MARKERS; i++) {
        g_m[i].blip = -1;
        g_m[i].inside = 0;
        g_m[i].sent = 0;
    }
    g_prompt = -1;
    g_blips_dirty = 1;
}

/* ---- game thread: apply ------------------------------------------------- */
static void clear_blip(marker_t *m)
{
    if (m->blip != -1)
        G.CRadar_ClearBlip(m->blip & ~0x40000000);
    m->blip = -1;
}

static void update_blips(const float *me)
{
    /* nearest MAX_BLIPS markers within range get a blip, the others none */
    int order[MAX_BLIPS], count = 0;
    float best[MAX_BLIPS];
    for (int i = 0; i < MAX_MARKERS; i++) {
        marker_t *m = &g_m[i];
        if (!m->used) {
            if (m->blip != -1)
                clear_blip(m);
            continue;
        }
        if (m->blip & 0x40000000)
            clear_blip(m);
        if (m->flags & MARKER_FLAG_NO_BLIP && m->flags & MARKER_FLAG_NO_3D)
            continue;
        float dx = m->x - me[0], dy = m->y - me[1], d = sqrtf(dx * dx + dy * dy);
        if (d > BLIP_RANGE)
            continue;
        if (count < MAX_BLIPS) {
            order[count] = i;
            best[count++] = d;
        } else {
            int worst = 0;
            for (int k = 1; k < MAX_BLIPS; k++)
                if (best[k] > best[worst])
                    worst = k;
            if (d < best[worst]) {
                order[worst] = i;
                best[worst] = d;
            }
        }
    }
    char want[MAX_MARKERS];
    memset(want, 0, sizeof want);
    for (int k = 0; k < count; k++)
        want[order[k]] = 1;
    for (int i = 0; i < MAX_MARKERS; i++) {
        marker_t *m = &g_m[i];
        if (!m->used)
            continue;
        if (!want[i] && m->blip != -1)
            clear_blip(m);
        if (want[i] && m->blip == -1) {
            int disp = m->flags & MARKER_FLAG_NO_3D ? 2 : m->flags & MARKER_FLAG_NO_BLIP ? 1
                                                                                       : BLIP_DISPLAY_BOTH;
            m->blip = G.CRadar_SetCoordBlip(BLIP_COORD, m->x, m->y, m->ground_known ? m->z : 20.f,
                                            m->color, disp);
            if (m->sprite && m->blip != -1)
                G.CRadar_SetBlipSprite(m->blip, m->sprite);
        }
    }
}

static void check_markers(const float *me)
{
    int best = -1;
    float best_d2 = 0;
    for (int i = 0; i < MAX_MARKERS; i++) {
        marker_t *m = &g_m[i];
        if (!m->used)
            continue;
        float dx = m->x - me[0], dy = m->y - me[1];
        float d2 = dx * dx + dy * dy;
        if (!m->ground_known && d2 < 80.f * 80.f) {
            /* collision is loaded near the player: find the ground once */
            float z = G.CWorld_FindGroundZForCoord(m->x, m->y);
            if (z > -50.f && z < 300.f && fabsf(z) > 0.01f) {
                m->z = z;
                m->ground_known = 1;
                if (m->blip != -1)
                    m->blip |= 0x40000000;   /* re-create at the right height */
            }
        }
        float r = m->radius > 0.5f ? m->radius : 1.5f;
        int in = d2 < r * r && (!m->ground_known || fabsf(m->z - me[2]) < 3.0f);
        int autom = i >= 400 || (m->flags & MARKER_FLAG_AUTO);
        if (in && !autom && (best < 0 || d2 < best_d2)) {
            best = i;
            best_d2 = d2;
        }
        if (in != m->inside) {
            m->inside = in;
            if (in && autom) {
                /* personal markers (job, GPS, house interior) trigger by walking in */
                send_marker(RPC_C_MARKER_IN, i);
                m->sent = 1;
            } else if (!in && m->sent) {
                send_marker(RPC_C_MARKER_OUT, i);
                m->sent = 0;
            }
        }
    }
    g_prompt = best;
}

int rpcc_marker_prompt(void)
{
    return g_prompt;
}

void rpcc_marker_action(void)
{
    /* houses, shops, gang HQs open only when the player presses "Действие":
     * no dialogs popping up while driving or walking past */
    int i = g_prompt;
    if (i >= 0 && i < MAX_MARKERS && g_m[i].used && g_m[i].inside) {
        send_marker(RPC_C_MARKER_IN, i);
        g_m[i].sent = 1;
    }
}

/* 3D cylinders: the game only draws them for contact-point blips, so place them
 * ourselves every frame (before the render, from the CGame::Process hook) */
static void place_3d_markers(const float *me)
{
    static const uint8_t COLORS[5][3] = {
        {255, 60, 60}, {60, 220, 90}, {60, 140, 255}, {240, 240, 240}, {255, 200, 40}};
    for (int i = 0; i < MAX_MARKERS; i++) {
        marker_t *m = &g_m[i];
        if (!m->used || !m->ground_known || (m->flags & MARKER_FLAG_NO_3D))
            continue;
        float dx = m->x - me[0], dy = m->y - me[1];
        if (dx * dx + dy * dy > 150.f * 150.f)
            continue;
        const uint8_t *c = COLORS[m->color < 5 ? m->color : 4];
        float pos[3] = {m->x, m->y, m->z};
        float size = m->radius > 0.5f ? m->radius * 1.3f : 2.0f;
        G.C3dMarkers_PlaceMarkerSet(0x4D500000u | (uint32_t)i, MARKERTYPE_CYLINDER, pos, size,
                                    c[0], c[1], c[2], 160, 0x400, 0.2f, 0);
    }
}

int rpcc_local_skin(void)
{
    return g_skin_cur >= 0 ? g_skin_cur : 0;
}

/* what CPed::Undress + Dress do in the game, for the local player:
 *  - regular ped skins: stream the model by index and switch the ped to it;
 *  - special characters: load the dff by name into the player slot (MI_PLAYER),
 *    only if the name exists in the special-objects directory. */
static void apply_local_skin(void *ped, int id)
{
    const mp_skin *k = &MP_SKINS[id];
    int mi;
    STAGE("skin");
    if (k->model >= 0) {
        mi = k->model;
        if (!model_loaded(mi)) {
            G.CStreaming_RequestModel(mi, STREAMFLAGS_KEEP);
            G.CStreaming_LoadAllRequestedModels(0);
        }
        if (!model_loaded(mi)) {
            mp_log_rpc("skin %d: model %d did not load", id, mi);
            g_skin_cur = id;              /* do not retry every frame */
            STAGE("game");
            return;
        }
    } else {
        if (!special_dff_exists(k->dff)) {
            mp_log_rpc("skin %d: '%s' is not a special model, keeping the current one", id, k->dff);
            g_skin_cur = id;
            STAGE("game");
            return;
        }
        mi = MI_PLAYER;
    }
    void **vt = *(void ***)ped;      /* the vptr points past offset-to-top and typeinfo */
    void (*delete_rw)(void *) = (void (*)(void *))vt[VSLOT_DELETERWOBJECT];
    void (*set_model)(void *, unsigned) = (void (*)(void *, unsigned))vt[VSLOT_SETMODELINDEX];
    G.CWorld_Remove(ped);
    delete_rw(ped);
    if (mi == MI_PLAYER) {
        G.CStreaming_RequestSpecialModel(MI_PLAYER, k->dff, STREAMFLAGS_KEEP);
        G.CStreaming_LoadAllRequestedModels(0);
        if (!model_loaded(MI_PLAYER)) {
            G.CStreaming_RequestSpecialModel(MI_PLAYER, "player", STREAMFLAGS_KEEP);
            G.CStreaming_LoadAllRequestedModels(0);
            id = 0;
        }
    }
    set_model(ped, (unsigned)mi);
    G.CWorld_Add(ped);
    g_skin_cur = id;
    g_skin_ped = ped;
    STAGE("game");
}

void rpcc_frame(void *ped, uint64_t now)
{
    static uint64_t next_blips;
    init_once();
    if (!ped)
        return;
    float me[3];
    ent_get_pos(ped, me);

    /* death / spawn notifications */
    int ps = FLD(ped, OFF_PED_STATE, int);
    int dead = ps == PED_STATE_DIE || ps == PED_STATE_DEAD;
    if (dead && !g_dead) {
        g_dead = 1;
        rpc_w w;
        rpc_begin(&w, RPC_C_DEATH);
        mp_death_info(ped, &w);              /* killer, weapon, carried weapons */
        mpn_send_rpc(w.buf, w.n);
        if (g_spawn_set)
            G.CRestart_OverrideNextRestart(g_spawn, g_spawn[3]);
    } else if (!dead && (g_dead || g_spawn_ped != ped)) {
        g_dead = 0;
        g_spawn_ped = ped;
        send_simple(RPC_C_SPAWN);
    }
    if (dead) {
        g_hit_n = 0;                         /* hits on a dead body do nothing */
        return;
    }
    for (int i = 0; i < g_hit_n; i++)
        mp_apply_hit(ped, g_hits[i].attacker, g_hits[i].weapon, g_hits[i].dmg, g_hits[i].piece);
    g_hit_n = 0;
    if (g_reset_weapons) {
        g_reset_weapons = 0;
        G.CPed_ClearWeapons(ped);
    }
    for (int i = 0; i < g_give_n; i++) {
        int8_t cur = FLD(ped, OFF_PED_CURWEAPON, int8_t);
        game_give_weapon(ped, g_give[i].weapon, (unsigned)g_give[i].ammo, cur <= 0);
    }
    g_give_n = 0;

    if (g_skin_ped != ped) {                 /* new player ped: re-apply whatever we want */
        g_skin_ped = ped;
        g_skin_cur = -2;
    }
    if (g_skin_want >= 0 && g_skin_want != g_skin_cur && !FLD(ped, OFF_PED_INVEHICLE, uint8_t))
        apply_local_skin(ped, g_skin_want);

    if (g_money_set) {
        uint8_t *pi = G.CWorld_Players + *G.CWorld_PlayerInFocus * PLAYERINFO_STRIDE;
        FLD(pi, OFF_PI_MONEY, int32_t) = g_money;      /* the server owns the money */
        FLD(pi, OFF_PI_MONEY_SHOWN, int32_t) = g_money;
    }
    if (g_pos_pending) {
        g_pos_pending = 0;
        float p[3] = {g_pos[0], g_pos[1], g_pos[2]};
        G.CStreaming_LoadScene(p);
        if (p[2] <= -99.f) {
            float z = G.CWorld_FindGroundZForCoord(p[0], p[1]);
            p[2] = (z > -50.f && z < 300.f) ? z + 1.0f : 20.f;
        }
        if (!FLD(ped, OFF_PED_INVEHICLE, uint8_t)) {
            G.CPed_Teleport(ped, p[0], p[1], p[2]);
            float rad = g_pos[3] * 3.14159265f / 180.f;
            FLD(ped, OFF_PED_ROT_CUR, float) = rad;
            FLD(ped, OFF_PED_ROT_DEST, float) = rad;
            G.CPlaceable_SetHeading(ped, rad);
        }
    }
    if (g_health_pending) {
        g_health_pending = 0;
        FLD(ped, OFF_PED_HEALTH, float) = g_health[0];
        if (g_health[1] >= 0)
            FLD(ped, OFF_PED_ARMOUR, float) = g_health[1];
    }
    if (g_wanted_pending) {
        g_wanted_pending = 0;
        G.CPlayerPed_SetWantedLevel(ped, g_wanted);
    }
    check_markers(me);
    place_3d_markers(me);
    if (g_blips_dirty || now >= next_blips) {
        g_blips_dirty = 0;
        next_blips = now + 1000;
        update_blips(me);
    }
}
