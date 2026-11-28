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
static uint8_t fake_streaminfo[100 * 0x20];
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
    printf("  spawn/sync/nametag: OK\n");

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
