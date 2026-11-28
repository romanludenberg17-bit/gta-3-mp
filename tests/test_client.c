/*
 * Host test of the client glue (client/native/main.c) against a fake game:
 * fake ped pool / vtables / fonts / camera, a real gta3mp-server and a raw
 * UDP bot. Checks the remote-player life cycle and the GOT hook mechanics.
 *
 * Built and run by tests/run_tests.py.
 */
#define _GNU_SOURCE
#include "../client/native/main.c"

#include <arpa/inet.h>
#include <assert.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>

int g_test_verbose;

#define POOL_N 16
#define STRIDE 0x798
static uint8_t pool_entries[POOL_N * STRIDE] __attribute__((aligned(16)));
static int8_t pool_flags[POOL_N];
static struct { uint8_t *entries; int8_t *flags; int size; int alloc; } fake_pool;
static void *fake_pool_ptr = &fake_pool;
static uint8_t local_ped[STRIDE] __attribute__((aligned(16)));
static void *fake_civ_vtbl[2 + PED_VTBL_SLOTS];
static int n_world_add, n_world_remove, n_removeped, n_pc, n_moveanim, n_print, n_teleport;
static char last_print[256];

static void *f_FindPlayerPed(void) { return local_ped; }
static void *f_CPed_new(unsigned long sz)
{
    (void)sz;
    for (int i = 0; i < POOL_N; i++)
        if (pool_flags[i] < 0) {
            pool_flags[i] = 0;
            memset(pool_entries + i * STRIDE, 0, STRIDE);
            return pool_entries + i * STRIDE;
        }
    return NULL;
}
static void f_civ_ctor(void *p, int type, unsigned model)
{
    (void)type;
    *(void **)p = &fake_civ_vtbl[2];
    FLD(p, OFF_ENT_MODEL, int16_t) = (int16_t)model;
    FLD(p, OFF_PED_HEALTH, float) = 100.f;
    FLD(p, OFF_PED_STATE, int) = 1;
}
static void f_world_add(void *e) { if (e != local_ped) n_world_add++; }   /* remote peds only */
static void f_world_remove(void *e) { (void)e; n_world_remove++; }
static void f_removeped(void *p)
{
    n_removeped++;
    pool_flags[((uint8_t *)p - pool_entries) / STRIDE] = (int8_t)0x80;
}
static void f_req(int id, int fl) { (void)id; (void)fl; }
static void f_loadall(int x) { (void)x; }
static void f_pc(void *p) { (void)p; n_pc++; }
static void f_setmovestate(void *p, int s) { FLD(p, OFF_PED_MOVESTATE, int) = s; }
static void f_noop(void *p) { (void)p; }
static void f_teleport(void *p, float x, float y, float z)
{
    float v[3] = {x, y, z};
    ent_set_pos(p, v);
    n_teleport++;
}
static void f_setheading(void *p, float h) { (void)p; (void)h; }
static void f_moveanim(void *p) { (void)p; n_moveanim++; }
static void f_ff(float a, float b) { (void)a; (void)b; }
static uint32_t last_color;
/* dereferences like the real CFont::SetColor: passing a value instead of a
 * pointer (the 0.1.4 bug) crashes this test under ASan */
static void f_color(const uint32_t *c) { last_color = *c; }
static void f_s16(short s) { (void)s; }
static void f_f(float f) { (void)f; }
static void f_v(void) { }
static void f_print(float x, float y, uint16_t *s)
{
    (void)x;
    (void)y;
    int i = 0;
    for (; s[i] && i < 255; i++)
        last_print[i] = (char)s[i];
    last_print[i] = 0;
    n_print++;
}
static _Bool f_calc(const RwV3d *in, RwV3d *out, float *w, float *h, _Bool fc)
{
    (void)in; (void)fc;
    out->x = 100; out->y = 100; out->z = 10;
    *w = *h = 1;
    return 1;
}
/* free-roam fakes */
static int n_scripts, n_cutdel, n_safe, n_fade, n_addhosp, n_addpol, n_scene;
static uint8_t fake_cam[0x10000], fake_pad[0x100], fake_players[4 * 0x178], fake_focus;
static uint8_t fake_cut_running = 1, fake_hud;
static uint16_t fake_nhosp, fake_npol;
static float fake_hosp[24], fake_pol[24];
static void f_scripts(void) { n_scripts++; }
static void f_cutdel(void) { n_cutdel++; fake_cut_running = 0; }
static void f_safe(void *info, _Bool safe) { (void)info; if (!safe) n_safe++; }
static void *f_getpad(int i) { (void)i; return fake_pad; }
static void f_addhosp(const float *p, float h) { (void)h; memcpy(&fake_hosp[fake_nhosp++ * 3], p, 12); n_addhosp++; }
static void f_addpol(const float *p, float h) { (void)h; memcpy(&fake_pol[fake_npol++ * 3], p, 12); n_addpol++; }
static void f_scene(const float *p) { (void)p; n_scene++; }
static float f_groundz(float x, float y) { (void)x; (void)y; return 14.0f; }
static void f_cam(void *c) { assert(c == fake_cam); }
static void f_fadecol(void *c, uint8_t r, uint8_t g, uint8_t b) { (void)c; (void)r; (void)g; (void)b; }
static void f_fade(void *c, float t, short d) { (void)c; (void)t; if (d == 1) n_fade++; }
static void f_clock(uint8_t h, uint8_t m) { (void)h; (void)m; }
static void f_wanted(void *p, int l) { (void)p; (void)l; }

/* RPC fakes */
static int n_blips, n_blip_clear, n_sprite, n_override, blip_counter = 0x10000;
static int f_blip(int type, float x, float y, float z, uint32_t c, int disp)
{
    (void)type; (void)x; (void)y; (void)z; (void)c; (void)disp;
    n_blips++;
    return blip_counter++;
}
static void f_blip_clear(int h) { (void)h; n_blip_clear++; }
static void f_sprite(int h, int s) { (void)h; if (s == 17) n_sprite++; }
static void f_override(const float *p, float h) { (void)p; (void)h; n_override++; }
static int n_place, n_rect, n_special, n_setmodel, n_delrw;
static char last_special[32];
static uint8_t fake_streaminfo[200 * 0x20];
static _Bool f_finditem(void *dir, const char *name, uint32_t *pos, uint32_t *size);
static void f_special(int mi, const char *name, int flags)
{
    (void)flags;
    if (!f_finditem(NULL, name, &(uint32_t){0}, &(uint32_t){0})) { fprintf(stderr, "RequestSpecialModel(%s): not special!\n", name); abort(); }
    n_special++;
    if (mi == 0)                                 /* the local player's slot */
        snprintf(last_special, sizeof last_special, "%s", name);
    fake_streaminfo[mi * 0x20 + 0x10] = strcmp(name, "nosuchdff") ? 1 : 0;
}
static void f_reqmodel(int id, int fl) { (void)fl; fake_streaminfo[id * 0x20 + 0x10] = 1; }
static void f_setmodel(void *p, unsigned mi) { (void)p; (void)mi; n_setmodel++; }
static void f_delrw(void *p) { (void)p; n_delrw++; }
static void *fake_player_vtbl[2 + PED_VTBL_SLOTS];
static int fake_dir = 1;
static void *fake_dir_ptr = &fake_dir;
/* the special-objects directory knows special characters only (the 0.3.0 crash) */
static _Bool f_finditem(void *dir, const char *name, uint32_t *pos, uint32_t *size)
{
    (void)dir; *pos = 1; *size = 1;
    return strcmp(name, "male01") && strcmp(name, "criminal01") && strcmp(name, "nosuchdff");
}
static void f_place(uint32_t id, uint16_t type, float *pos, float size, uint8_t r, uint8_t g, uint8_t b,
                    uint8_t a, uint16_t per, float frac, short rot)
{
    (void)id; (void)pos; (void)size; (void)r; (void)g; (void)b; (void)a; (void)per; (void)frac; (void)rot;
    if (type == MARKERTYPE_CYLINDER) n_place++;
}
/* reads like the real CSprite2d::DrawRect (both arguments by reference) */
static void f_rect(const float *rect, const uint32_t *c) { volatile float x = rect[3]; (void)x; (void)*c; n_rect++; }

static void f_a2u(const char *a, uint16_t *u) { while ((*u++ = (uint8_t)*a++)) ; }
static int f_w(void) { return 2400; }
static int f_h(void) { return 1080; }

static uint8_t fake_menu[0x800], fake_mouse3rd, fake_mouse[0x20] __attribute__((aligned(4)));
static int n_dosettings, n_menu_process;
static void f_dosettings(void *m) { if (m == fake_menu) n_dosettings++; fake_menu[OFF_MENU_ACTIVE] = 0; }
static void f_menu_process(void *m) { (void)m; n_menu_process++; }

/* ---- vehicle / combat fakes (0.5.0) ---- */
#define VPOOL_N 8
static uint8_t vpool_entries[VPOOL_N * VEH_POOL_STRIDE] __attribute__((aligned(16)));
static int8_t vpool_flags[VPOOL_N];
static struct { uint8_t *entries; int8_t *flags; int size; int alloc; } fake_vpool;
static void *fake_vpool_ptr = &fake_vpool;
static void *fake_auto_vtbl[2 + 8], *fake_boat_vtbl[2 + 8];
static int n_veh_new, n_veh_free, n_blowup, n_warp, n_give, n_fire, n_inflict, n_clearw, last_inflict_weapon;
static void *last_inflict_by;
static uint8_t fake_winfo[0x100];
static void *f_veh_new(unsigned long sz)
{
    (void)sz;
    for (int i = 0; i < VPOOL_N; i++)
        if (vpool_flags[i] < 0) {
            vpool_flags[i] = 0;
            memset(vpool_entries + i * VEH_POOL_STRIDE, 0, VEH_POOL_STRIDE);
            n_veh_new++;
            return vpool_entries + i * VEH_POOL_STRIDE;
        }
    return NULL;
}
static void f_veh_delete(void *v)
{
    vpool_flags[((uint8_t *)v - vpool_entries) / VEH_POOL_STRIDE] = (int8_t)0x80;
    n_veh_free++;
}
static void f_auto_ctor(void *v, int model, uint8_t by)
{
    *(void **)v = &fake_auto_vtbl[2];
    FLD(v, OFF_ENT_MODEL, int16_t) = (int16_t)model;
    FLD(v, OFF_VEH_CREATEDBY, uint8_t) = by;
    FLD(v, OFF_VEH_HEALTH, float) = 1000.f;
}
static void f_blowup(void *v, void *c) { (void)c; n_blowup++; ent_set_status(v, STATUS_WRECKED); }
static void f_warp(void *ped, void *v)
{
    n_warp++;
    FLD(ped, OFF_PED_VEHICLE, void *) = v;
    FLD(ped, OFF_PED_INVEHICLE, uint8_t) = 1;
    FLD(ped, OFF_PED_STATE, int) = PED_STATE_DRIVING;
    if (FLD(ped, OFF_PED_OBJECTIVE, int) == OBJ_ENTER_AS_DRIVER)
        FLD(v, OFF_VEH_DRIVER, void *) = ped;
    else
        for (int k = 0; k < VEH_MAX_PASSENGERS; k++)
            if (!FLD(v, OFF_VEH_PASSENGERS + k * 8, void *)) {
                FLD(v, OFF_VEH_PASSENGERS + k * 8, void *) = ped;
                break;
            }
    ent_set_status(v, ped == local_ped ? STATUS_PLAYER : STATUS_PHYSICS);   /* like the game */
}
static void f_prune(void *e) { (void)e; }
static int f_give(void *ped, int type, unsigned ammo)
{
    n_give++;
    FLD(ped, OFF_PED_WEAPONS + type * WEAPON_STRIDE, int) = type;
    FLD(ped, OFF_PED_WEAPONS + type * WEAPON_STRIDE + WEAPON_OFF_AMMO, int) += (int)ammo;
    return type;
}
static void f_setweapon(void *ped, int slot) { FLD(ped, OFF_PED_CURWEAPON, int8_t) = (int8_t)slot; }
static void f_clearw(void *ped) { n_clearw++; memset((uint8_t *)ped + OFF_PED_WEAPONS, 0, 13 * WEAPON_STRIDE); }
static uint8_t *f_winfo(int t) { (void)t; return fake_winfo; }
static uint8_t f_fire(void *w, void *shooter, float *t) { (void)w; (void)shooter; (void)t; n_fire++; return 1; }
static uint8_t f_inflict(void *ped, void *by, int w, float dmg, int piece, uint8_t dir)
{
    (void)piece; (void)dir;
    n_inflict++;
    last_inflict_by = by;
    last_inflict_weapon = w;
    FLD(ped, OFF_PED_HEALTH, float) -= dmg;
    if (FLD(ped, OFF_PED_HEALTH, float) <= 0)
        FLD(ped, OFF_PED_STATE, int) = PED_STATE_DEAD;
    return 1;
}
static int fake_ngen;
static uint8_t fake_gens[160 * 0x48];
static int f_cargen(float x, float y, float z, float a, int m, short c1, short c2, uint8_t f, uint8_t al,
                    uint8_t l, uint16_t mi, uint16_t ma)
{
    (void)x; (void)y; (void)z; (void)a; (void)m; (void)c1; (void)c2; (void)f; (void)al; (void)l; (void)mi; (void)ma;
    return fake_ngen++;
}
static int n_genon, n_entblip, n_blipcol, n_fixedcam, n_takecontrol;
static void f_fixedcam(void *c, const float *p, const float *u) { assert(c == fake_cam); (void)p; (void)u; n_fixedcam++; }
static void f_takecontrol(void *c, const float *t, short sw, int who) { assert(c == fake_cam); (void)t; (void)sw; (void)who; n_takecontrol++; }
static int f_entblip(int type, int handle, unsigned c, int disp)
{
    assert(type == BLIP_CHAR && disp == BLIP_DISPLAY_BLIP_ONLY && handle >= 0 && c <= 4);
    n_entblip++;
    return 0x20000 + n_entblip;
}
static void f_blipcol(int b, unsigned c) { (void)b; (void)c; n_blipcol++; }
static int f_pedref(void *p) { return (int)(((uint8_t *)p - pool_entries) / STRIDE) << 8; }
static void f_genon(void *g) { assert((uint8_t *)g >= fake_gens && (uint8_t *)g < fake_gens + sizeof fake_gens); n_genon++; }

static void setup_fake_game(void)
{
    for (int i = 0; i < POOL_N; i++)
        pool_flags[i] = (int8_t)0x80;
    fake_pool.entries = pool_entries;
    fake_pool.flags = pool_flags;
    fake_pool.size = POOL_N;
    g_ped_pool = &fake_pool_ptr;
    fake_civ_vtbl[2 + VSLOT_PROCESSCONTROL] = (void *)f_noop;
    fake_civ_vtbl[2 + VSLOT_SETMOVEANIM] = (void *)f_moveanim;
    G.vtbl_CCivilianPed = fake_civ_vtbl;
    G.FindPlayerPed = f_FindPlayerPed;
    G.CPed_new = f_CPed_new;
    G.CCivilianPed_ctor = f_civ_ctor;
    G.CWorld_Add = f_world_add;
    G.CWorld_Remove = f_world_remove;
    G.CPopulation_RemovePed = f_removeped;
    G.CStreaming_RequestModel = f_req;
    G.CStreaming_LoadAllRequestedModels = f_loadall;
    G.CPed_ProcessControl = f_pc;
    G.CPed_SetMoveState = f_setmovestate;
    G.CPed_SetIdle = f_noop;
    G.CPed_Teleport = f_teleport;
    G.CPlaceable_SetHeading = f_setheading;
    G.CPhysical_RemoveAndAdd = f_noop;
    G.CEntity_UpdateRwFrame = f_noop;
    G.CFont_SetScale = f_ff;
    G.CFont_SetColor = f_color;
    G.CFont_SetDropColor = f_color;
    G.CFont_SetDropShadowPosition = f_s16;
    G.CFont_SetFontStyle = f_s16;
    G.CFont_PrintString = f_print;
    G.CFont_SetPropOn = f_v;
    G.CFont_SetCentreOn = f_v;
    G.CFont_SetCentreOff = f_v;
    G.CFont_SetCentreSize = f_f;
    G.CFont_SetJustifyOn = f_v;
    G.CFont_SetJustifyOff = f_v;
    G.CFont_SetRightJustifyOff = f_v;
    G.CFont_SetBackgroundOff = f_v;
    G.CFont_SetWrapx = f_f;
    G.CFont_PushState = f_v;
    G.CFont_PopState = f_v;
    G.CSprite_CalcScreenCoors = f_calc;
    G.AsciiToUnicode = f_a2u;
    G.OS_ScreenGetWidth = f_w;
    G.OS_ScreenGetHeight = f_h;
    G.CTheScripts_Process = f_scripts;
    orig_CTheScripts_Process = f_scripts;
    G.CCutsceneMgr_DeleteCutsceneData = f_cutdel;
    G.CPlayerInfo_MakePlayerSafe = f_safe;
    G.CPad_GetPad = f_getpad;
    G.CRestart_AddHospitalRestartPoint = f_addhosp;
    G.CRestart_AddPoliceRestartPoint = f_addpol;
    G.CStreaming_LoadScene = f_scene;
    G.CWorld_FindGroundZForCoord = f_groundz;
    G.CCamera_SetWideScreenOff = f_cam;
    G.CCamera_Restore = f_cam;
    G.CCamera_SetBehindPlayer = f_cam;
    G.CCamera_SetFadeColour = f_fadecol;
    G.CCamera_Fade = f_fade;
    G.CClock_SetGameClock = f_clock;
    G.CPlayerPed_SetWantedLevel = f_wanted;
    G.TheCamera = fake_cam;
    G.CCutsceneMgr_ms_running = &fake_cut_running;
    G.CHud_m_Wants_To_Draw_Hud = &fake_hud;
    G.CRestart_NumberOfHospitalRestarts = &fake_nhosp;
    G.CRestart_NumberOfPoliceRestarts = &fake_npol;
    G.CRestart_HospitalRestartPoints = fake_hosp;
    G.CRestart_PoliceRestartPoints = fake_pol;
    G.CWorld_Players = fake_players;
    G.CWorld_PlayerInFocus = &fake_focus;
    G.CRadar_SetCoordBlip = f_blip;
    G.CRadar_ClearBlip = f_blip_clear;
    G.CRadar_SetBlipSprite = f_sprite;
    G.CRestart_OverrideNextRestart = f_override;
    G.C3dMarkers_PlaceMarkerSet = f_place;
    G.CSprite2d_DrawRect = f_rect;
    G.CStreaming_RequestSpecialModel = f_special;
    G.CStreaming_ms_aInfoForModel = fake_streaminfo;
    G.CDirectory_FindItem = f_finditem;
    G.CStreaming_ms_pExtraObjectsDir = &fake_dir_ptr;
    for (int i = 0; i < VPOOL_N; i++)
        vpool_flags[i] = (int8_t)0x80;
    fake_vpool.entries = vpool_entries;
    fake_vpool.flags = vpool_flags;
    fake_vpool.size = VPOOL_N;
    G.CPools_ms_pVehiclePool = &fake_vpool_ptr;
    fake_auto_vtbl[2 + 1] = (void *)f_veh_delete;
    fake_boat_vtbl[2 + 1] = (void *)f_veh_delete;
    G.vtbl_CAutomobile = fake_auto_vtbl;
    G.vtbl_CBoat = fake_boat_vtbl;
    G.CVehicle_new = f_veh_new;
    G.CAutomobile_ctor = f_auto_ctor;
    G.CBoat_ctor = f_auto_ctor;
    G.CAutomobile_BlowUpCar = f_blowup;
    G.CBoat_BlowUpCar = f_blowup;
    G.CPed_WarpPedIntoCar = f_warp;
    G.CEntity_PruneReferences = f_prune;
    G.CPed_GiveWeapon = f_give;
    G.CPed_SetCurrentWeapon = f_setweapon;
    G.CPed_ClearWeapons = f_clearw;
    G.CWeaponInfo_GetWeaponInfo = f_winfo;
    G.CWeapon_Fire = f_fire;
    G.CPed_InflictDamage = f_inflict;
    orig_CPed_InflictDamage = f_inflict;
    G.CTheCarGenerators_CreateCarGenerator = f_cargen;
    G.CTheCarGenerators_CarGeneratorArray = fake_gens;
    G.CTheCarGenerators_NumOfCarGenerators = &fake_ngen;
    G.CCarGenerator_SwitchOn = f_genon;
    G.CRadar_SetEntityBlip = f_entblip;
    G.CCamera_SetCamPositionForFixedMode = f_fixedcam;
    G.CCamera_TakeControlNoEntity = f_takecontrol;
    G.CRadar_ChangeBlipColour = f_blipcol;
    G.CPools_GetPedRef = f_pedref;
    G.FrontEndMenuManager = fake_menu;
    G.CMenuManager_DoSettingsBeforeStartingAGame = f_dosettings;
    G.CCamera_m_bUseMouse3rdPerson = &fake_mouse3rd;
    G.CPad_NewMouseControllerState = fake_mouse;
    orig_CMenuManager_Process = f_menu_process;
    orig_CPad_UpdatePads = f_v;
    G.CStreaming_RequestModel = f_reqmodel;
    fake_player_vtbl[2 + VSLOT_SETMODELINDEX] = (void *)f_setmodel;
    fake_player_vtbl[2 + VSLOT_DELETERWOBJECT] = (void *)f_delrw;
    *(void **)local_ped = &fake_player_vtbl[2];
    build_remote_vtable();
    float lp[3] = {10, 20, 30};
    ent_set_pos(local_ped, lp);
    FLD(local_ped, OFF_PED_HEALTH, float) = 77.f;
    FLD(local_ped, OFF_PED_MOVESTATE, int) = MP_MOVE_WALK;
    FLD(local_ped, OFF_ENT_MODEL, int16_t) = 0;
}

static void sleep_ms(int ms)
{
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

/* frames for `ms` milliseconds at ~50 fps */
static void run_frames(int ms)
{
    uint64_t t0 = now_ms();
    while (now_ms() - t0 < (uint64_t)ms) {
        mp_frame();
        draw_overlay();
        sleep_ms(20);
    }
}

/* raw protocol bot (child process) */
static void bot(int port, int run_ms, float x)
{
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    pkt_c_join j = {0};
    mp_hdr_init(&j.h, PKT_C_JOIN);
    j.version = GTA3MP_PROTO_VERSION;
    strcpy(j.nick, "RawBot");
    sendto(s, &j, sizeof j, 0, (struct sockaddr *)&a, sizeof a);
    pkt_c_sync sy = {0};
    mp_hdr_init(&sy.h, PKT_C_SYNC);
    sy.st.pos[0] = x;
    sy.st.pos[1] = 5;
    sy.st.pos[2] = 7;
    sy.st.health = 90;
    sy.st.move_state = MP_MOVE_RUN;
    uint64_t t0 = now_ms();
    while (now_ms() - t0 < (uint64_t)run_ms) {
        sy.seq++;
        sendto(s, &sy, sizeof sy, 0, (struct sockaddr *)&a, sizeof a);
        char buf[2048];
        while (recv(s, buf, sizeof buf, MSG_DONTWAIT) > 0) { }
        sleep_ms(50);
    }
    pkt_c_leave l;
    mp_hdr_init(&l.h, PKT_C_LEAVE);
    sendto(s, &l, sizeof l, 0, (struct sockaddr *)&a, sizeof a);
    _exit(0);
}

/* a bot that drives a car, shoots the Tester (RPC_C_HIT), blows the car up,
 * gets out and fires a pistol */
static void bot_driver(int port, int run_ms)
{
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    pkt_c_join j = {0};
    mp_hdr_init(&j.h, PKT_C_JOIN);
    j.version = GTA3MP_PROTO_VERSION;
    j.session = 77;
    strcpy(j.nick, "Driver");
    sendto(s, &j, sizeof j, 0, (struct sockaddr *)&a, sizeof a);
    pkt_c_sync sy = {0};
    mp_hdr_init(&sy.h, PKT_C_SYNC);
    sy.st.pos[0] = 60; sy.st.pos[1] = 5; sy.st.pos[2] = 7;
    sy.st.health = 100;
    sy.st.veh_right[0] = 1; sy.st.veh_fwd[1] = 1;
    int tester = -1, hit_sent = 0;
    uint64_t t0 = now_ms(), next_rel = 0;
    while (now_ms() - t0 < (uint64_t)run_ms) {
        uint64_t t = now_ms() - t0;
        if (t < 3000) {
            sy.st.flags = MP_FLAG_IN_VEHICLE | (t > 2000 ? MP_FLAG_WRECKED : 0);
            sy.st.veh_model = 111;
            sy.st.veh_type = MP_VEH_CAR;
            sy.st.veh_health = 900;
            sy.st.weapon = 0;
        } else {
            sy.st.flags = MP_FLAG_FIRING;
            sy.st.veh_model = 0;
            sy.st.veh_type = 0;
            sy.st.weapon = 2;
            sy.st.pos[0] = 64;
        }
        sy.seq++;
        sendto(s, &sy, sizeof sy, 0, (struct sockaddr *)&a, sizeof a);
        uint8_t buf[2048];
        ssize_t n;
        while ((n = recv(s, buf, sizeof buf, MSG_DONTWAIT)) > 0) {
            const mp_hdr *h = (const mp_hdr *)buf;
            if (h->type == PKT_S_ROSTER) {
                const pkt_s_roster *r = (const pkt_s_roster *)buf;
                for (int i = 0; i < r->count; i++)
                    if (!strcmp(r->e[i].nick, "Tester"))
                        tester = r->e[i].id;
            } else if (h->type == PKT_S_REL) {          /* ack everything */
                pkt_rel_ack ack;
                mp_hdr_init(&ack.h, PKT_C_REL_ACK);
                ack.ack = ((const pkt_rel *)buf)->seq;
                sendto(s, &ack, sizeof ack, 0, (struct sockaddr *)&a, sizeof a);
            } else if (h->type == PKT_S_REL_ACK && ((const pkt_rel_ack *)buf)->ack >= 1) {
                hit_sent = 2;
            }
        }
        if (tester >= 0 && hit_sent < 2 && now_ms() >= next_rel && t > 800) {
            pkt_rel p;
            mp_hdr_init(&p.h, PKT_C_REL);
            p.seq = 1;
            uint8_t d[8] = {RPC_C_HIT, (uint8_t)tester, 2};
            float dmg = 25.f;
            memcpy(d + 3, &dmg, 4);
            d[7] = 3;
            p.len = 8;
            memcpy(p.data, d, 8);
            sendto(s, &p, REL_PKT_SIZE(8), 0, (struct sockaddr *)&a, sizeof a);
            next_rel = now_ms() + 150;
            hit_sent = 1;
        }
        sleep_ms(50);
    }
    pkt_c_leave l;
    mp_hdr_init(&l.h, PKT_C_LEAVE);
    sendto(s, &l, sizeof l, 0, (struct sockaddr *)&a, sizeof a);
    _exit(0);
}

static int find_remote(void)
{
    for (int i = 0; i < GTA3MP_MAX_PLAYERS; i++)
        if (g_rp[i].ped)
            return i;
    return -1;
}

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "CHECK failed line %d: %s\n", __LINE__, #c); return 1; } } while (0)

static int test_got_hook(const char *fake_lib)
{
    void *h = dlopen(fake_lib, RTLD_NOW);
    CHECK(h);
    int (*caller)(void) = (int (*)(void))dlsym(h, "caller");
    CHECK(caller && caller() == 10);
    Dl_info di;
    CHECK(dladdr((void *)caller, &di));
    uintptr_t saved = g_r1_base;
    g_r1_base = (uintptr_t)di.dli_fbase;
    int (*orig)(void) = NULL;
    int repl(void);
    CHECK(got_hook("target", (void *)repl, (void **)&orig) == 0);
    CHECK(orig && orig() == 1);
    CHECK(caller() == 20);
    CHECK(got_hook("no_such_symbol", (void *)repl, NULL) != 0);
    g_r1_base = saved;
    printf("  got_hook: OK\n");
    return 0;
}
int repl(void) { return 2; }

static int test_freeroam(void)
{
    /* story mode: scripts run, nothing happens */
    hook_CTheScripts_Process();
    CHECK(n_scripts == 1);
    float before[3];
    ent_get_pos(local_ped, before);
    Java_com_gta3mp_MP_nativeSetFreeroam(NULL, NULL, 1);
    fake_pad[OFF_PAD_DISABLE_CTL] = 0x20;
    mp_frame();
    float p[3];
    ent_get_pos(local_ped, p);
    CHECK(p[0] == SPAWN_HOSPITAL_X && p[1] == SPAWN_HOSPITAL_Y);
    CHECK(n_cutdel == 1 && n_scene == 1 && n_fade == 1 && n_safe == 1 && fake_hud == 1);
    CHECK(fake_pad[OFF_PAD_DISABLE_CTL] == 0);
    CHECK(n_addhosp == 1 && n_addpol == 1);
    hook_CTheScripts_Process();
    CHECK(n_scripts == 1);                    /* frozen */
    mp_frame();                               /* no second takeover for the same ped */
    CHECK(n_scene == 1);
    /* switching the spawn re-runs the takeover; restart points are not duplicated */
    Java_com_gta3mp_MP_nativeSetFreeroam(NULL, NULL, 2);
    mp_frame();
    ent_get_pos(local_ped, p);
    CHECK(p[0] == SPAWN_POLICE_X && p[2] == 15.0f && n_scene == 2);
    CHECK(n_addhosp == 1 && n_addpol == 1);
    /* back to story: scripts run again */
    Java_com_gta3mp_MP_nativeSetFreeroam(NULL, NULL, 0);
    hook_CTheScripts_Process();
    CHECK(n_scripts == 2);
    ent_set_pos(local_ped, before);
    printf("  free roam: OK\n");
    return 0;
}

/* the crash reporter must write gta3mp_crash.txt and still let the process die */
static int test_crash_report(void)
{
    char dir[] = "/tmp/gta3mp_crash_XXXXXX";
    CHECK(mkdtemp(dir));
    pid_t p = fork();
    if (p == 0) {
        signal(SIGSEGV, SIG_DFL);     /* previous handler = default (not ASan's) */
        crash_init(dir);
        STAGE("unit-test");
        volatile int *np = NULL;
        *np = 1;
        _exit(0);
    }
    int st;
    waitpid(p, &st, 0);
    CHECK(WIFSIGNALED(st) && WTERMSIG(st) == SIGSEGV);
    char path[256], buf[2048] = {0};
    snprintf(path, sizeof path, "%s/gta3mp_crash.txt", dir);
    FILE *f = fopen(path, "r");
    CHECK(f);
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    CHECK(strstr(buf, "signal 11 (SIGSEGV)") && strstr(buf, "stage: unit-test"));
    unlink(path);
    rmdir(dir);
    printf("  crash report: OK\n");
    return 0;
}

/* autostart from the main menu + modern camera (pad hook) */
static int test_menu_camera(void)
{
    int was = g_game_running;
    g_game_running = 0;
    fake_menu[OFF_MENU_ACTIVE] = 1;
    hook_CMenuManager_Process(fake_menu);
    CHECK(n_menu_process == 1 && n_dosettings == 0);       /* not armed */
    g_autostart = 1;
    for (int i = 0; i < 40; i++) {
        hook_CMenuManager_Process(fake_menu);
        sleep_ms(50);
    }
    CHECK(n_dosettings == 1 && fake_menu[OFF_MENU_ACTIVE] == 0);
    fake_menu[OFF_MENU_ACTIVE] = 1;                         /* pause menu later: never again */
    for (int i = 0; i < 40; i++) {
        hook_CMenuManager_Process(fake_menu);
        sleep_ms(50);
    }
    CHECK(n_dosettings == 1);
    fake_menu[OFF_MENU_ACTIVE] = 0;
    g_game_running = 1;
    float *ms = (float *)(fake_mouse + 8);
    ms[0] = 33.f;                                           /* the touch screen's fake mouse */
    hook_CPad_UpdatePads();
    CHECK(fake_mouse3rd == 0 && ms[0] == 33.f);             /* classic camera: untouched */
    g_cam_modern = 1;
    Java_com_gta3mp_MP_nativeLook(NULL, NULL, 4.f, -2.f);
    Java_com_gta3mp_MP_nativeLook(NULL, NULL, 1.f, 0.f);
    hook_CPad_UpdatePads();
    CHECK(fake_mouse3rd == 1 && ms[0] == 5.f && ms[1] == -2.f);
    hook_CPad_UpdatePads();
    CHECK(ms[0] == 0.f && ms[1] == 0.f);                    /* deltas are consumed */
    g_cam_modern = 0;
    hook_CPad_UpdatePads();
    CHECK(fake_mouse3rd == 0);
    g_game_running = was;
    printf("  autostart from the menu, swipe camera: OK\n");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: %s gta3mp-server libfake_r1.so rpc_test.lua\n", argv[0]);
        return 2;
    }
    g_test_verbose = getenv("VERBOSE") != NULL;
    mpn_log = mp_log;
    mpn_rpc_cb = rpcc_on_rpc;
    mpn_session_cb = rpcc_on_session;
    setup_fake_game();
    if (test_got_hook(argv[2]) || test_crash_report() || test_freeroam() || test_menu_camera())
        return 1;

    srand((unsigned)getpid());
    int port = 20000 + rand() % 20000;
    char ports[16];
    snprintf(ports, sizeof ports, "%d", port);
    pid_t srv = fork();
    if (srv == 0) {
        int fd = open("/dev/null", O_RDWR);
        dup2(fd, 0);
        if (!g_test_verbose)
            dup2(fd, 1);
        execl(argv[1], argv[1], "-p", ports, "-n", "GlueTest", "-script", argv[3], (char *)NULL);
        _exit(127);
    }
    sleep_ms(300);
    pid_t b = fork();
    if (b == 0)
        bot(port, 6000, 50.f);

    CHECK(mpn_configure("127.0.0.1", port, "Tester", 0) == 0);
    run_frames(1500);
    CHECK(mpn_status() == MPN_CONNECTED);
    int id = find_remote();
    CHECK(id >= 0);
    CHECK(strcmp(mpn_remote[id].nick, "RawBot") == 0);
    CHECK(ped_alive(g_rp[id].ped));
    float pos[3];
    ent_get_pos(g_rp[id].ped, pos);
    CHECK(fabsf(pos[0] - 50.f) < 0.5f && fabsf(pos[1] - 5.f) < 0.5f);
    CHECK(FLD(g_rp[id].ped, OFF_PED_MOVESTATE, int) == MP_MOVE_RUN);
    CHECK(FLD(g_rp[id].ped, OFF_PED_HEALTH, float) == 90.f);
    CHECK(FLD(g_rp[id].ped, OFF_PED_CREATEDBY, uint8_t) == CREATED_BY_MISSION);
    CHECK(n_world_add == 1 && n_moveanim > 0);
    /* the private vtable routes ProcessControl to CPed::ProcessControl */
    void (*pc)(void *) = (void (*)(void *))(*(void ***)g_rp[id].ped)[VSLOT_PROCESSCONTROL];
    pc(g_rp[id].ped);
    CHECK(n_pc == 1);
    CHECK(strstr(last_print, "RawBot (") != NULL && n_rect >= 2);   /* nametag + health bar */
    CHECK(n_entblip == 1 && g_rp[id].blip_ped == g_rp[id].ped);   /* on the radar and the map */
    printf("  spawn/sync/nametag/radar blip: OK\n");

    /* game deletes the ped behind our back (e.g. save load) */
    pool_flags[((uint8_t *)g_rp[id].ped - pool_entries) / STRIDE] = (int8_t)0x80;
    int removed_before = n_removeped;
    run_frames(200);
    CHECK(n_removeped == removed_before);           /* must not double-free */
    CHECK(g_rp[id].ped != NULL && n_world_add == 2);  /* respawned */
    printf("  vanished ped handled: OK\n");

    /* killed locally -> despawn, respawn after 1 s */
    FLD(g_rp[id].ped, OFF_PED_STATE, int) = PED_STATE_DEAD;
    run_frames(100);
    CHECK(g_rp[id].ped == NULL && n_removeped == removed_before + 1);
    run_frames(1200);
    CHECK(g_rp[id].ped != NULL && n_world_add == 3);
    printf("  local death respawn: OK\n");

    /* big jump -> teleport */
    int tp = n_teleport;
    float far[3] = {1000, 1000, 0};
    ent_set_pos(g_rp[id].ped, far);
    run_frames(100);
    CHECK(n_teleport > tp);
    printf("  teleport on desync: OK\n");

    /* bot leaves -> despawned */
    waitpid(b, NULL, 0);
    run_frames(1500);
    CHECK(find_remote() < 0);
    CHECK(n_removeped == removed_before + 2);
    printf("  leave -> despawn: OK\n");

    /* server RPCs (tests/rpc_test.lua) */
    {
        uint8_t *pi = fake_players;
        CHECK(FLD(pi, OFF_PI_MONEY, int32_t) == 1234 && FLD(pi, OFF_PI_MONEY_SHOWN, int32_t) == 1234);
        CHECK(n_blips >= 1 && n_sprite >= 1 && n_place >= 1);
        if (strcmp(last_special, "asuka") || n_setmodel != 1 || n_delrw != 1 || rpcc_local_skin() != 47)
            fprintf(stderr, "skin: '%s' set=%d del=%d cur=%d\n", last_special, n_setmodel, n_delrw, rpcc_local_skin());
        CHECK(!strcmp(last_special, "asuka") && n_setmodel == 1 && n_delrw == 1 && rpcc_local_skin() == 47);
        char ev[1400];
        int got_d = 0, got_t = 0;
        while (rpcc_poll_ui(ev, sizeof ev)) {
            if (!strcmp(ev, "D\x1f" "7\x1f" "2\x1fСписок\x1fодин\nдва\x1fOK\x1fНет"))
                got_d = 1;
            if (!strcmp(ev, "T\x1f" "1500\x1f" "0\x1fПривет"))
                got_t = 1;
        }
        CHECK(got_d && got_t);
        /* the local ped stands at (10, 20, 30) = global marker 5 and personal 401:
         * the personal one triggers by itself, the global one waits for "Действие" */
        int found = 0, found401 = 0;
        for (int k = 0; k < mpn_chat_count; k++) {
            if (strstr(mpn_chat[k].text, "entered 5")) found = 1;
            if (strstr(mpn_chat[k].text, "entered 401")) found401 = 1;
        }
        CHECK(!found && found401);
        CHECK(rpcc_marker_prompt() == 5);
        rpcc_marker_action();
        run_frames(300);
        for (int k = 0; k < mpn_chat_count; k++)
            if (strstr(mpn_chat[k].text, "entered 5")) found = 1;
        CHECK(found);
        printf("  action button for global markers, personal ones automatic: OK\n");
        rpcc_dialog_response(7, 1, 1, "два");
        mpn_send_chat("/regular");
        run_frames(300);
        CHECK(rpcc_local_skin() == 1 && n_setmodel == 2);   /* male01 by model index, no special load */
        mpn_send_chat("/myskin");
        mpn_send_chat("/tp");
        mpn_send_chat("/hp");
        run_frames(600);
        found = 0;
        for (int k = 0; k < mpn_chat_count; k++)
            if (strstr(mpn_chat[k].text, "dlg 7 true 1 два")) found = 1;
        CHECK(found);
        found = 0;
        for (int k = 0; k < mpn_chat_count; k++)
            if (strstr(mpn_chat[k].text, "skin 1")) found = 1;
        CHECK(found);                              /* SYNC carries the skin id */
        float p[3];
        ent_get_pos(local_ped, p);
        CHECK(p[0] == 100.f && p[1] == 200.f && p[2] == 15.f);
        CHECK(FLD(local_ped, OFF_PED_HEALTH, float) == 55.f && FLD(local_ped, OFF_PED_ARMOUR, float) == 40.f);
        /* death -> RPC_C_DEATH, respawn -> RPC_C_SPAWN */
        FLD(local_ped, OFF_PED_STATE, int) = PED_STATE_DEAD;
        run_frames(400);
        FLD(local_ped, OFF_PED_STATE, int) = 1;
        run_frames(400);
        int died = 0, spawned = 0;
        for (int k = 0; k < mpn_chat_count; k++) {
            if (strstr(mpn_chat[k].text, "you died")) died = 1;
            if (strstr(mpn_chat[k].text, "spawned")) spawned = 1;
        }
        CHECK(died && spawned);
        ent_set_pos(local_ped, (float[3]){10, 20, 30});
        printf("  server RPCs (money, marker, dialog, gametext, pos, health, death): OK\n");
    }

    /* 0.5.0: vehicles, hits, kill credit, weapons */
    {
        pid_t d = fork();
        if (d == 0)
            bot_driver(port, 5500);
        FLD(local_ped, OFF_PED_HEALTH, float) = 100.f;
        run_frames(1800);
        int id = -1;
        for (int i = 0; i < GTA3MP_MAX_PLAYERS; i++)
            if (mpn_remote[i].used && !strcmp(mpn_remote[i].nick, "Driver")) id = i;
        CHECK(id >= 0 && g_rp[id].ped && g_rp[id].veh);
        void *v = g_rp[id].veh;
        CHECK(FLD(g_rp[id].ped, OFF_PED_VEHICLE, void *) == v && FLD(v, OFF_VEH_DRIVER, void *) == g_rp[id].ped);
        CHECK(FLD(v, OFF_VEH_DOORLOCK, int) == CARLOCK_LOCKED && ent_status(v) == STATUS_PHYSICS);
        float vp[3];
        ent_get_pos(v, vp);
        CHECK(fabsf(vp[0] - 60.f) < 1.f && FLD(v, OFF_ENT_MODEL, int16_t) == 111);
        /* the Driver's hit arrived and was applied by our game, credited to the Driver */
        CHECK(n_inflict >= 1 && last_inflict_weapon == 2 && FLD(local_ped, OFF_PED_HEALTH, float) == 75.f);
        CHECK(last_inflict_by == g_rp[id].ped);
        /* passenger: the local player gets into the Driver's car */
        CHECK(Java_com_gta3mp_MP_nativePassengerPrompt(NULL, NULL) < 0);     /* too far */
        ent_set_pos(local_ped, (float[3]){61, 5, 7});
        run_frames(60);
        CHECK(Java_com_gta3mp_MP_nativePassengerPrompt(NULL, NULL) == id);
        Java_com_gta3mp_MP_nativeEnterPassenger(NULL, NULL);
        run_frames(60);
        CHECK(FLD(local_ped, OFF_PED_VEHICLE, void *) == v && ent_status(v) == STATUS_PHYSICS);
        mp_state me;
        CHECK(build_local_state(&me) && (me.flags & MP_FLAG_PASSENGER) && me.veh_owner == id);
        FLD(local_ped, OFF_PED_VEHICLE, void *) = NULL;                   /* got out */
        FLD(local_ped, OFF_PED_INVEHICLE, uint8_t) = 0;
        FLD(v, OFF_VEH_PASSENGERS, void *) = NULL;
        ent_set_pos(local_ped, (float[3]){10, 20, 30});
        /* we shoot the Driver: our game's damage goes to the server, not to the copy */
        float hp = FLD(g_rp[id].ped, OFF_PED_HEALTH, float);
        CHECK(hook_CPed_InflictDamage(g_rp[id].ped, local_ped, 3, 30.f, 0, 0) == 0);
        CHECK(FLD(g_rp[id].ped, OFF_PED_HEALTH, float) == hp);
        /* a remote copy's drawn shots never hurt us directly */
        int ni = n_inflict;
        CHECK(hook_CPed_InflictDamage(local_ped, g_rp[id].ped, 2, 10.f, 0, 0) == 0 && n_inflict == ni);
        run_frames(1600);
        CHECK(n_blowup == 1);                       /* WRECKED once */
        /* out of the car with a pistol, firing */
        CHECK(g_rp[id].ped && !FLD(g_rp[id].ped, OFF_PED_INVEHICLE, uint8_t));
        CHECK(g_rp[id].weapon == 2 && n_fire > 0);
        CHECK(g_rp[id].veh == v && puppet_veh(v));  /* the wreck stays where it was left */
        int found = 0;
        for (int k = 0; k < mpn_chat_count; k++)
            if (strstr(mpn_chat[k].text, "dmg Driver<-Tester w3 30")) found = 1;
        CHECK(found);
        /* killed now: the death names the Driver (last attacker) and lists our weapons */
        mpn_send_chat("/gun");
        run_frames(400);
        CHECK(FLD(local_ped, OFF_PED_WEAPONS + 2 * WEAPON_STRIDE, int) == 2);
        FLD(local_ped, OFF_PED_STATE, int) = PED_STATE_DEAD;
        run_frames(400);
        FLD(local_ped, OFF_PED_STATE, int) = 1;
        char want[64];
        snprintf(want, sizeof want, "you died killer=%d weapon=2", id);
        found = 0;
        int carried = 0;
        for (int k = 0; k < mpn_chat_count; k++) {
            if (strstr(mpn_chat[k].text, want)) found = 1;
            if (strstr(mpn_chat[k].text, "carried 2 45")) carried = 1;
        }
        if (!found || !carried)
            for (int k = 0; k < mpn_chat_count; k++) fprintf(stderr, "chat: %s\n", mpn_chat[k].text);
        CHECK(found && carried);
        waitpid(d, NULL, 0);
        run_frames(1500);
        CHECK(n_veh_free >= 1 && !g_rp[id].veh);    /* the Driver left: its car is removed */
        CHECK(n_genon >= 10);                       /* parked cars registered at the free-roam start */
        printf("  vehicles, passenger seat, hits, kill credit, weapons, parked cars: OK\n");

        /* own car from the server, then the showroom preview */
        {
            uint8_t b[64];
            rpc_w w;
            rpc_begin(&w, RPC_S_SPAWN_CAR);
            rpc_u16(&w, 111);
            rpc_f32(&w, 12); rpc_f32(&w, 20); rpc_f32(&w, 30); rpc_f32(&w, 90);
            rpc_u8(&w, 3); rpc_u8(&w, 4); rpc_u8(&w, 1);
            memcpy(b, w.buf, w.n);
            rpcc_on_rpc(b, w.n);
            int nv = n_veh_new;
            run_frames(60);
            CHECK(n_veh_new == nv + 1 && g_my_car && FLD(local_ped, OFF_PED_VEHICLE, void *) == g_my_car);
            CHECK(FLD(g_my_car, OFF_VEH_DOORLOCK, int) == 1 && FLD(g_my_car, OFF_VEH_COLOUR, uint8_t) == 3);
            FLD(local_ped, OFF_PED_VEHICLE, void *) = NULL;            /* got out */
            FLD(local_ped, OFF_PED_INVEHICLE, uint8_t) = 0;
            FLD(g_my_car, OFF_VEH_DRIVER, void *) = NULL;
            rpcc_on_rpc(b, w.n);                                     /* called again: old one goes */
            int nf = n_veh_free;
            run_frames(60);
            CHECK(n_veh_free == nf + 1 && g_my_car);

            rpc_begin(&w, RPC_S_DEALER);
            rpc_u16(&w, 90);
            for (int i = 0; i < 7; i++) rpc_f32(&w, i == 2 ? 15.f : 5.f);
            rpc_u8(&w, 2);
            rpc_u16(&w, 100); rpc_i32(&w, 8000); rpc_str(&w, "Manana");
            rpc_u16(&w, 119); rpc_i32(&w, 75000); rpc_str(&w, "Banshee");
            rpcc_on_rpc(w.buf, w.n);
            char ev[256];
            int got = 0;
            while (rpcc_poll_ui(ev, sizeof ev))
                if (!strcmp(ev, "C\x1f" "90\x1fManana\x1f" "8000\x1f" "Banshee\x1f" "75000")) got = 1;
            CHECK(got);
            run_frames(60);
            CHECK(g_dl.active && g_dl.veh && FLD(g_dl.veh, OFF_ENT_MODEL, int16_t) == 100 && n_fixedcam >= 1);
            Java_com_gta3mp_MP_nativeDealerShow(NULL, NULL, 1);
            Java_com_gta3mp_MP_nativeDealerZoom(NULL, NULL, 1);
            run_frames(60);
            CHECK(FLD(g_dl.veh, OFF_ENT_MODEL, int16_t) == 119 && n_fixedcam >= 2);
            nf = n_veh_free;
            Java_com_gta3mp_MP_nativeDealerClose(NULL, NULL);
            run_frames(60);
            CHECK(!g_dl.active && !g_dl.veh && n_veh_free == nf + 1);
            printf("  own car + showroom preview: OK\n");
        }
    }

    /* chat round trip through the server */
    CHECK(mpn_send_chat("hello world") == 0);
    run_frames(500);
    int found = 0;
    for (int k = 0; k < mpn_chat_count; k++)
        if (strstr(mpn_chat[k].text, "Tester: hello world"))
            found = 1;
    CHECK(found);
    printf("  chat: OK\n");

    kill(srv, SIGTERM);
    waitpid(srv, NULL, 0);
    printf("test_client: PASS\n");
    return 0;
}
