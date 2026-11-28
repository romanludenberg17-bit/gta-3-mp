/*
 * libgta3mp.so -- GTA3MP client for GTA III Android v1.9 (arm64-v8a).
 *
 * Loaded from GTA3.<clinit> right after libR1.so (System.loadLibrary).
 * JNI_OnLoad resolves game functions by name and installs hooks by patching
 * libR1's GOT (all calls we hook go through the PLT):
 *   CGame::Process  -> network tick + remote player update (game thread)
 *   CHud::Draw      -> overlay: status line, chat, nametags
 * Remote players are CCivilianPed instances with a private copy of the
 * vtable whose ProcessControl skips the civilian AI.
 */
#include <android/log.h>
#include <dlfcn.h>
#include <elf.h>
#include <jni.h>
#include <link.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "crash.h"
#include "game.h"
#include "rpc_client.h"
#include "../../shared/skins.h"
#include "../../shared/mpnet.h"

#ifndef GTA3MP_JUMP_SLOT
#define GTA3MP_JUMP_SLOT R_AARCH64_JUMP_SLOT   /* host tests override this */
#endif

#ifndef GTA3MP_VERSION
#define GTA3MP_VERSION "dev"
#endif

game_fns G;

/* ------------------------------------------------------------------------ */
/* logging                                                                   */
/* ------------------------------------------------------------------------ */
static pthread_mutex_t g_log_mu = PTHREAD_MUTEX_INITIALIZER;
static FILE *g_logf;
static FILE *g_logf2;           /* public copy in Download/ */

static void mp_log(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    __android_log_write(ANDROID_LOG_INFO, "GTA3MP", buf);
    pthread_mutex_lock(&g_log_mu);
    if (g_logf) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        struct tm tm;
        localtime_r(&ts.tv_sec, &tm);
        fprintf(g_logf, "%02d:%02d:%02d.%03ld %s\n", tm.tm_hour, tm.tm_min, tm.tm_sec,
                ts.tv_nsec / 1000000, buf);
        fflush(g_logf);
    }
    if (g_logf2) {
        fprintf(g_logf2, "%s\n", buf);
        fflush(g_logf2);
    }
    pthread_mutex_unlock(&g_log_mu);
}

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

/* ------------------------------------------------------------------------ */
/* symbol resolution + GOT hooks                                             */
/* ------------------------------------------------------------------------ */
static void *g_r1;              /* dlopen handle of libR1.so */
static uintptr_t g_r1_base;
static void **g_ped_pool;       /* &CPools::ms_pPedPool */
static int g_ok;                /* all symbols resolved and hooks installed */
static volatile int g_game_running;  /* CGame::Process has run: player is in the world */
static int g_safe_mode;         /* gta3mp_safemode file present: no hooks */

#define RESOLVE(field, name)                                                  \
    do {                                                                      \
        *(void **)&G.field = dlsym(g_r1, name);                               \
        if (!G.field) { mp_log("missing symbol %s", name); missing++; }       \
    } while (0)

static int game_resolve(void)
{
    int missing = 0;
    g_r1 = dlopen("libR1.so", RTLD_NOW | RTLD_NOLOAD);
    if (!g_r1) {
        mp_log("libR1.so is not loaded: %s", dlerror());
        return -1;
    }
    RESOLVE(FindPlayerPed, "_Z13FindPlayerPedv");
    RESOLVE(CGame_Process, "_ZN5CGame7ProcessEv");
    RESOLVE(CHud_Draw, "_ZN4CHud4DrawEv");
    RESOLVE(CPed_new, "_ZN4CPednwEm");
    RESOLVE(CCivilianPed_ctor, "_ZN12CCivilianPedC1E8ePedTypej");
    RESOLVE(CWorld_Add, "_ZN6CWorld3AddEP7CEntity");
    RESOLVE(CWorld_Remove, "_ZN6CWorld6RemoveEP7CEntity");
    RESOLVE(CPopulation_RemovePed, "_ZN11CPopulation9RemovePedEP4CPed");
    RESOLVE(CStreaming_RequestModel, "_ZN10CStreaming12RequestModelEii");
    RESOLVE(CStreaming_LoadAllRequestedModels, "_ZN10CStreaming22LoadAllRequestedModelsEb");
    RESOLVE(CPed_ProcessControl, "_ZN4CPed14ProcessControlEv");
    RESOLVE(CPed_SetMoveState, "_ZN4CPed12SetMoveStateE10eMoveState");
    RESOLVE(CPed_SetIdle, "_ZN4CPed7SetIdleEv");
    RESOLVE(CPed_Teleport, "_ZN4CPed8TeleportE7CVector");
    RESOLVE(CPlaceable_SetHeading, "_ZN10CPlaceable10SetHeadingEf");
    RESOLVE(CPhysical_RemoveAndAdd, "_ZN9CPhysical12RemoveAndAddEv");
    RESOLVE(CEntity_UpdateRwFrame, "_ZN7CEntity13UpdateRwFrameEv");
    RESOLVE(CFont_SetScale, "_ZN5CFont8SetScaleEff");
    RESOLVE(CFont_SetColor, "_ZN5CFont8SetColorE5CRGBA");
    RESOLVE(CFont_SetDropColor, "_ZN5CFont12SetDropColorE5CRGBA");
    RESOLVE(CFont_SetDropShadowPosition, "_ZN5CFont21SetDropShadowPositionEs");
    RESOLVE(CFont_SetFontStyle, "_ZN5CFont12SetFontStyleEs");
    RESOLVE(CFont_PrintString, "_ZN5CFont11PrintStringEffPt");
    RESOLVE(CFont_SetPropOn, "_ZN5CFont9SetPropOnEv");
    RESOLVE(CFont_SetCentreOn, "_ZN5CFont11SetCentreOnEv");
    RESOLVE(CFont_SetCentreOff, "_ZN5CFont12SetCentreOffEv");
    RESOLVE(CFont_SetCentreSize, "_ZN5CFont13SetCentreSizeEf");
    RESOLVE(CFont_SetJustifyOn, "_ZN5CFont12SetJustifyOnEv");
    RESOLVE(CFont_SetJustifyOff, "_ZN5CFont13SetJustifyOffEv");
    RESOLVE(CFont_SetRightJustifyOff, "_ZN5CFont18SetRightJustifyOffEv");
    RESOLVE(CFont_SetBackgroundOff, "_ZN5CFont16SetBackgroundOffEv");
    RESOLVE(CFont_SetWrapx, "_ZN5CFont8SetWrapxEf");
    RESOLVE(CFont_PushState, "_ZN5CFont9PushStateEv");
    RESOLVE(CFont_PopState, "_ZN5CFont8PopStateEv");
    RESOLVE(CSprite_CalcScreenCoors, "_ZN7CSprite15CalcScreenCoorsERK5RwV3dPS0_PfS4_b");
    RESOLVE(AsciiToUnicode, "_Z14AsciiToUnicodePKcPt");
    RESOLVE(OS_ScreenGetWidth, "_Z17OS_ScreenGetWidthv");
    RESOLVE(OS_ScreenGetHeight, "_Z18OS_ScreenGetHeightv");
    RESOLVE(CTheScripts_Process, "_ZN11CTheScripts7ProcessEv");
    RESOLVE(CCutsceneMgr_DeleteCutsceneData, "_ZN12CCutsceneMgr18DeleteCutsceneDataEv");
    RESOLVE(CPlayerInfo_MakePlayerSafe, "_ZN11CPlayerInfo14MakePlayerSafeEb");
    RESOLVE(CPad_GetPad, "_ZN4CPad6GetPadEi");
    RESOLVE(CRestart_AddHospitalRestartPoint, "_ZN8CRestart23AddHospitalRestartPointERK7CVectorf");
    RESOLVE(CRestart_AddPoliceRestartPoint, "_ZN8CRestart21AddPoliceRestartPointERK7CVectorf");
    RESOLVE(CStreaming_LoadScene, "_ZN10CStreaming9LoadSceneERK7CVector");
    RESOLVE(CWorld_FindGroundZForCoord, "_ZN6CWorld19FindGroundZForCoordEff");
    RESOLVE(CCamera_SetWideScreenOff, "_ZN7CCamera16SetWideScreenOffEv");
    RESOLVE(CCamera_Restore, "_ZN7CCamera7RestoreEv");
    RESOLVE(CCamera_SetBehindPlayer, "_ZN7CCamera48SetCameraDirectlyBehindForFollowPed_CamOnAStringEv");
    RESOLVE(CCamera_SetFadeColour, "_ZN7CCamera13SetFadeColourEhhh");
    RESOLVE(CCamera_Fade, "_ZN7CCamera4FadeEfs");
    RESOLVE(CClock_SetGameClock, "_ZN6CClock12SetGameClockEhh");
    RESOLVE(CPlayerPed_SetWantedLevel, "_ZN10CPlayerPed14SetWantedLevelEi");
    RESOLVE(TheCamera, "TheCamera");
    RESOLVE(CCutsceneMgr_ms_running, "_ZN12CCutsceneMgr10ms_runningE");
    RESOLVE(CHud_m_Wants_To_Draw_Hud, "_ZN4CHud19m_Wants_To_Draw_HudE");
    RESOLVE(CRestart_NumberOfHospitalRestarts, "_ZN8CRestart24NumberOfHospitalRestartsE");
    RESOLVE(CRestart_NumberOfPoliceRestarts, "_ZN8CRestart22NumberOfPoliceRestartsE");
    RESOLVE(CRestart_HospitalRestartPoints, "_ZN8CRestart21HospitalRestartPointsE");
    RESOLVE(CRestart_PoliceRestartPoints, "_ZN8CRestart19PoliceRestartPointsE");
    RESOLVE(CWorld_Players, "_ZN6CWorld7PlayersE");
    RESOLVE(CWorld_PlayerInFocus, "_ZN6CWorld13PlayerInFocusE");
    RESOLVE(CRadar_SetCoordBlip, "_ZN6CRadar12SetCoordBlipE9eBlipType7CVectorj12eBlipDisplay");
    RESOLVE(CRadar_ClearBlip, "_ZN6CRadar9ClearBlipEi");
    RESOLVE(CRadar_SetBlipSprite, "_ZN6CRadar13SetBlipSpriteEii");
    RESOLVE(CRestart_OverrideNextRestart, "_ZN8CRestart19OverrideNextRestartERK7CVectorf");
    RESOLVE(C3dMarkers_PlaceMarkerSet, "_ZN10C3dMarkers14PlaceMarkerSetEjtR7CVectorfhhhhtfs");
    RESOLVE(CSprite2d_DrawRect, "_ZN9CSprite2d8DrawRectERK5CRectRK5CRGBA");
    RESOLVE(CStreaming_RequestSpecialModel, "_ZN10CStreaming19RequestSpecialModelEiPKci");
    RESOLVE(CStreaming_ms_aInfoForModel, "_ZN10CStreaming16ms_aInfoForModelE");
    RESOLVE(CDirectory_FindItem, "_ZN10CDirectory8FindItemEPKcRjS2_");
    RESOLVE(CStreaming_ms_pExtraObjectsDir, "_ZN10CStreaming19ms_pExtraObjectsDirE");
    RESOLVE(vtbl_CCivilianPed, "_ZTV12CCivilianPed");
    RESOLVE(CMenuManager_DoSettingsBeforeStartingAGame, "_ZN12CMenuManager29DoSettingsBeforeStartingAGameEv");
    RESOLVE(FrontEndMenuManager, "FrontEndMenuManager");
    RESOLVE(CCamera_m_bUseMouse3rdPerson, "_ZN7CCamera20m_bUseMouse3rdPersonE");
    RESOLVE(CPad_NewMouseControllerState, "_ZN4CPad23NewMouseControllerStateE");
    g_ped_pool = dlsym(g_r1, "_ZN6CPools11ms_pPedPoolE");
    if (!g_ped_pool) {
        mp_log("missing symbol CPools::ms_pPedPool");
        missing++;
    }

    Dl_info di;
    if (dladdr((void *)G.CGame_Process, &di) && di.dli_fbase)
        g_r1_base = (uintptr_t)di.dli_fbase;
    else
        missing++;
    return missing ? -1 : 0;
}

/* Current protection of the page containing `addr` (from /proc/self/maps). */
static int page_prot(uintptr_t addr)
{
    FILE *f = fopen("/proc/self/maps", "r");
    char line[512];
    int prot = PROT_READ;
    if (!f)
        return prot;
    while (fgets(line, sizeof line, f)) {
        unsigned long lo, hi;
        char perms[8];
        if (sscanf(line, "%lx-%lx %7s", &lo, &hi, perms) != 3)
            continue;
        if (addr >= lo && addr < hi) {
            prot = (perms[0] == 'r' ? PROT_READ : 0) | (perms[1] == 'w' ? PROT_WRITE : 0) |
                   (perms[2] == 'x' ? PROT_EXEC : 0);
            break;
        }
    }
    fclose(f);
    return prot;
}

/* Replace the GOT slot (R_AARCH64_JUMP_SLOT) of `sym` in libR1.so. */
static int got_hook(const char *sym, void *repl, void **orig)
{
    const ElfW(Ehdr) *eh = (const ElfW(Ehdr) *)g_r1_base;
    const ElfW(Phdr) *ph = (const ElfW(Phdr) *)(g_r1_base + eh->e_phoff);
    const ElfW(Dyn) *dyn = NULL;
    for (int i = 0; i < eh->e_phnum; i++)
        if (ph[i].p_type == PT_DYNAMIC)
            dyn = (const ElfW(Dyn) *)(g_r1_base + ph[i].p_vaddr);
    if (!dyn)
        return -1;

    uintptr_t jmprel = 0, symtab = 0, strtab = 0;
    size_t pltrelsz = 0;
    for (; dyn->d_tag != DT_NULL; dyn++) {
        switch (dyn->d_tag) {
        case DT_JMPREL:   jmprel = dyn->d_un.d_ptr; break;
        case DT_PLTRELSZ: pltrelsz = dyn->d_un.d_val; break;
        case DT_SYMTAB:   symtab = dyn->d_un.d_ptr; break;
        case DT_STRTAB:   strtab = dyn->d_un.d_ptr; break;
        }
    }
    /* bionic does not relocate d_ptr values; glibc does */
    if (jmprel < g_r1_base) jmprel += g_r1_base;
    if (symtab < g_r1_base) symtab += g_r1_base;
    if (strtab < g_r1_base) strtab += g_r1_base;

    const ElfW(Rela) *rel = (const ElfW(Rela) *)jmprel;
    const ElfW(Sym) *st = (const ElfW(Sym) *)symtab;
    const char *str = (const char *)strtab;
    for (size_t i = 0; i < pltrelsz / sizeof(ElfW(Rela)); i++) {
        if (ELF64_R_TYPE(rel[i].r_info) != GTA3MP_JUMP_SLOT)
            continue;
        if (strcmp(str + st[ELF64_R_SYM(rel[i].r_info)].st_name, sym) != 0)
            continue;
        void **slot = (void **)(g_r1_base + rel[i].r_offset);
        long pg = sysconf(_SC_PAGESIZE);
        uintptr_t page = (uintptr_t)slot & ~(uintptr_t)(pg - 1);
        int prot = page_prot((uintptr_t)slot);     /* RELRO: normally read-only */
        if (!(prot & PROT_WRITE) &&
            mprotect((void *)page, (size_t)pg, prot | PROT_READ | PROT_WRITE) != 0) {
            mp_log("mprotect failed for %s", sym);
            return -1;
        }
        if (orig)
            *orig = *slot;
        __atomic_store_n(slot, repl, __ATOMIC_SEQ_CST);
        if (!(prot & PROT_WRITE))
            mprotect((void *)page, (size_t)pg, prot);
        mp_log("hooked %s (slot +0x%lx)", sym, (unsigned long)rel[i].r_offset);
        return 0;
    }
    mp_log("GOT slot for %s not found", sym);
    return -1;
}

/* ------------------------------------------------------------------------ */
/* remote players                                                           */
/* ------------------------------------------------------------------------ */
typedef struct {
    void    *ped;
    uint16_t model;          /* skin id the ped was created with */
    int      slot;           /* special slot it holds, or -1 */
    uint64_t retry_at;
} remote_ped;

static remote_ped g_rp[GTA3MP_MAX_PLAYERS];
static void *g_remote_vtbl[2 + PED_VTBL_SLOTS];
static pthread_mutex_t g_tick_mu = PTHREAD_MUTEX_INITIALIZER;
static volatile uint64_t g_last_game_tick;

static void remote_ProcessControl(void *self)
{
    /* physics + animation only, no CCivilianPed AI */
    G.CPed_ProcessControl(self);
}

static void build_remote_vtable(void)
{
    memcpy(g_remote_vtbl, G.vtbl_CCivilianPed, sizeof g_remote_vtbl);
    g_remote_vtbl[2 + VSLOT_PROCESSCONTROL] = (void *)remote_ProcessControl;
}

/* Is `p` still a live ped of ours in the ped pool? (save loads, restarts
 * and pool clean-ups may delete entities behind our back) */
static int ped_alive(void *p)
{
    uint8_t *pool = *(uint8_t **)g_ped_pool;
    if (!pool || !p)
        return 0;
    uint8_t *entries = *(uint8_t **)(pool + 0x0);
    int8_t *flags = *(int8_t **)(pool + 0x8);
    int size = *(int *)(pool + 0x10);
    const ptrdiff_t stride = 0x798;              /* CPed::operator new */
    ptrdiff_t off = (uint8_t *)p - entries;
    if (off < 0 || off % stride != 0 || off / stride >= size)
        return 0;
    if (flags[off / stride] < 0)                 /* bit7 = free slot */
        return 0;
    return *(void **)p == (void *)&g_remote_vtbl[2];
}

/* ---- remote skins -------------------------------------------------------
 * regular ped skins stream by model index; special characters are loaded by
 * name into the 4 special slots (models 26..29), shared by refcount */
static struct {
    char name[24];
    int  refs;
} g_slot[4];

static int load_model(int mi)
{
    if (!model_loaded(mi)) {
        G.CStreaming_RequestModel(mi, STREAMFLAGS_KEEP);
        G.CStreaming_LoadAllRequestedModels(0);
    }
    return model_loaded(mi);
}

/* model index to show `skin` with; *slot = special slot taken (or -1) */
static int skin_acquire(int skin, int *slot)
{
    *slot = -1;
    if (skin < 0 || skin >= MP_SKIN_COUNT)
        skin = MP_SKIN_FALLBACK;
    const mp_skin *k = &MP_SKINS[skin];
    if (k->model >= 0) {
        if (load_model(k->model))
            return k->model;
    } else {
        for (int i = 0; i < 4; i++) {
            if (g_slot[i].refs > 0 && !strcmp(g_slot[i].name, k->dff)) {
                g_slot[i].refs++;
                *slot = i;
                return MI_SPECIAL01 + i;
            }
        }
        for (int i = 0; i < 4 && special_dff_exists(k->dff); i++) {
            if (g_slot[i].refs == 0) {
                G.CStreaming_RequestSpecialModel(MI_SPECIAL01 + i, k->dff, STREAMFLAGS_KEEP);
                G.CStreaming_LoadAllRequestedModels(0);
                if (!model_loaded(MI_SPECIAL01 + i)) {
                    mp_log("special skin '%s' did not load", k->dff);
                    break;
                }
                snprintf(g_slot[i].name, sizeof g_slot[i].name, "%s", k->dff);
                g_slot[i].refs = 1;
                *slot = i;
                return MI_SPECIAL01 + i;
            }
        }
    }
    int fb = MP_SKINS[MP_SKIN_FALLBACK].model;
    load_model(fb);
    return fb;
}

static void skin_release(int slot)
{
    if (slot >= 0 && slot < 4 && g_slot[slot].refs > 0)
        g_slot[slot].refs--;
}

static void despawn(int id)
{
    remote_ped *r = &g_rp[id];
    if (r->ped && ped_alive(r->ped)) {
        G.CPopulation_RemovePed(r->ped);
        mp_log("despawned remote %d", id);
    }
    if (r->ped)
        skin_release(r->slot);
    r->ped = NULL;
    r->slot = -1;
}

static void spawn(int id, const mpn_remote_t *m, uint64_t now)
{
    remote_ped *r = &g_rp[id];
    int slot;
    int model = skin_acquire(m->st.model, &slot);
    void *p = G.CPed_new(0x678);
    if (!p) {
        skin_release(slot);
        mp_log("ped pool full, cannot spawn remote %d", id);
        r->retry_at = now + 2000;
        return;
    }
    G.CCivilianPed_ctor(p, PEDTYPE_CIVMALE, model);
    *(void **)p = (void *)&g_remote_vtbl[2];
    FLD(p, OFF_PED_CREATEDBY, uint8_t) = CREATED_BY_MISSION;
    ent_set_pos(p, m->st.pos);
    FLD(p, OFF_PED_ROT_CUR, float) = m->st.heading;
    FLD(p, OFF_PED_ROT_DEST, float) = m->st.heading;
    G.CPlaceable_SetHeading(p, m->st.heading);
    G.CEntity_UpdateRwFrame(p);
    G.CWorld_Add(p);
    r->ped = p;
    r->model = m->st.model;
    r->slot = slot;
    mp_log("spawned remote %d '%s' skin %u model %d at %.1f %.1f %.1f", id, m->nick, m->st.model, model,
           m->st.pos[0], m->st.pos[1], m->st.pos[2]);
}

static void apply_state(remote_ped *r, const mpn_remote_t *m, uint64_t now)
{
    void *p = r->ped;
    const mp_state *s = &m->st;
    float dt = (float)(now - m->t_st);
    if (dt > 300.f)
        dt = 300.f;
    float steps = dt / 20.f;            /* m_vecMoveSpeed is per 1/50 s step */
    float tgt[3], cur[3];
    for (int k = 0; k < 3; k++)
        tgt[k] = s->pos[k] + s->vel[k] * steps;
    ent_get_pos(p, cur);
    float dx = tgt[0] - cur[0], dy = tgt[1] - cur[1], dz = tgt[2] - cur[2];
    float d2 = dx * dx + dy * dy + dz * dz;
    if (d2 > 6.f * 6.f) {
        G.CPed_Teleport(p, tgt[0], tgt[1], tgt[2]);
    } else {
        cur[0] += dx * 0.35f;
        cur[1] += dy * 0.35f;
        cur[2] += dz * 0.35f;
        ent_set_pos(p, cur);
        G.CPhysical_RemoveAndAdd(p);
    }
    memcpy((uint8_t *)p + OFF_PHYS_MOVESPEED, s->vel, 12);
    FLD(p, OFF_PED_ROT_CUR, float) = s->heading;
    FLD(p, OFF_PED_ROT_DEST, float) = s->heading;
    G.CPlaceable_SetHeading(p, s->heading);
    G.CEntity_UpdateRwFrame(p);

    if (FLD(p, OFF_PED_MOVESTATE, int) != s->move_state)
        G.CPed_SetMoveState(p, s->move_state);
    void (*set_move_anim)(void *) = (void (*)(void *))g_remote_vtbl[2 + VSLOT_SETMOVEANIM];
    set_move_anim(p);

    float hp = (float)s->health;
    FLD(p, OFF_PED_HEALTH, float) = hp < 1.f ? 1.f : hp;
    FLD(p, OFF_PED_ARMOUR, float) = (float)s->armour;
}

static int build_local_state(mp_state *st)
{
    void *ped = G.FindPlayerPed();
    if (!ped)
        return 0;
    memset(st, 0, sizeof *st);
    void *src = ped;
    if (FLD(ped, OFF_PED_INVEHICLE, uint8_t) && FLD(ped, OFF_PED_VEHICLE, void *)) {
        src = FLD(ped, OFF_PED_VEHICLE, void *);
        st->flags |= MP_FLAG_IN_VEHICLE;
    }
    ent_get_pos(src, st->pos);
    memcpy(st->vel, (uint8_t *)src + OFF_PHYS_MOVESPEED, 12);
    st->heading = FLD(ped, OFF_PED_ROT_CUR, float);
    int ms = FLD(ped, OFF_PED_MOVESTATE, int);
    st->move_state = (uint8_t)(ms < 0 || ms > 7 ? 0 : ms);
    float hp = FLD(ped, OFF_PED_HEALTH, float), ar = FLD(ped, OFF_PED_ARMOUR, float);
    st->health = (uint8_t)(hp <= 0 ? 0 : hp >= 255 ? 255 : hp);
    st->armour = (uint8_t)(ar <= 0 ? 0 : ar >= 255 ? 255 : ar);
    int8_t slot = FLD(ped, OFF_PED_CURWEAPON, int8_t);
    if (slot >= 0 && slot < 13)
        st->weapon = (uint8_t)FLD(ped, OFF_PED_WEAPONS + slot * WEAPON_STRIDE, int);
    st->model = (uint16_t)rpcc_local_skin();
    int ps = FLD(ped, OFF_PED_STATE, int);
    if (ps == PED_STATE_DIE || ps == PED_STATE_DEAD)
        st->flags |= MP_FLAG_DEAD;
    return 1;
}

/* ---------------------------------------------------------------------- */
/* free-roam mode: no story, spawn at a Portland restart point              */
/* ---------------------------------------------------------------------- */
static volatile int g_freeroam_spawn;    /* 0 = story (off), 1 = hospital, 2 = police */
static void *volatile g_freeroam_ped;    /* player ped the takeover was done for */

static void add_restart(int police, const float *pos, float heading)
{
    uint16_t *count = police ? G.CRestart_NumberOfPoliceRestarts : G.CRestart_NumberOfHospitalRestarts;
    const float *pts = police ? G.CRestart_PoliceRestartPoints : G.CRestart_HospitalRestartPoints;
    if (*count >= MAX_RESTARTS)
        return;
    for (int i = 0; i < *count; i++) {
        float dx = pts[i * 3] - pos[0], dy = pts[i * 3 + 1] - pos[1];
        if (dx * dx + dy * dy < 25.f)
            return;                                  /* already registered */
    }
    if (police)
        G.CRestart_AddPoliceRestartPoint(pos, heading);
    else
        G.CRestart_AddHospitalRestartPoint(pos, heading);
}

/* Freeze the story scripts (hook_CTheScripts_Process) and put the player at the
 * spawn point with a normal camera and controls. Runs once per player ped
 * (new game / loaded save create a new one). */
static void freeroam_takeover(void *ped)
{
    STAGE("freeroam");
    int police = g_freeroam_spawn == 2;
    float pos[3] = {SPAWN_HOSPITAL_X, SPAWN_HOSPITAL_Y, SPAWN_HOSPITAL_Z};
    float heading = SPAWN_HOSPITAL_H;
    if (police) {
        pos[0] = SPAWN_POLICE_X;
        pos[1] = SPAWN_POLICE_Y;
        pos[2] = 15.0f;
        heading = SPAWN_POLICE_H;
    }
    mp_log("free roam: takeover, spawn %s", police ? "police" : "hospital");

    if (*G.CCutsceneMgr_ms_running) {
        mp_log("free roam: stopping cutscene");
        G.CCutsceneMgr_DeleteCutsceneData();
    }
    G.CStreaming_LoadScene(pos);
    if (police) {
        float z = G.CWorld_FindGroundZForCoord(pos[0], pos[1]);
        if (z > -50.f && z < 200.f)
            pos[2] = z + 1.0f;
    }
    if (FLD(ped, OFF_PED_INVEHICLE, uint8_t) == 0)
        G.CPed_Teleport(ped, pos[0], pos[1], pos[2]);
    float rad = heading * 3.14159265f / 180.f;
    FLD(ped, OFF_PED_ROT_CUR, float) = rad;
    FLD(ped, OFF_PED_ROT_DEST, float) = rad;
    G.CPlaceable_SetHeading(ped, rad);

    float hosp[3] = {SPAWN_HOSPITAL_X, SPAWN_HOSPITAL_Y, SPAWN_HOSPITAL_Z};
    float pol[3] = {SPAWN_POLICE_X, SPAWN_POLICE_Y, police ? pos[2] : 15.0f};
    add_restart(0, hosp, SPAWN_HOSPITAL_H);
    add_restart(1, pol, SPAWN_POLICE_H);

    void *cam = G.TheCamera;
    G.CCamera_SetWideScreenOff(cam);
    G.CCamera_Restore(cam);
    G.CCamera_SetBehindPlayer(cam);
    G.CCamera_SetFadeColour(cam, 0, 0, 0);
    G.CCamera_Fade(cam, 1.0f, 1);

    uint8_t focus = *G.CWorld_PlayerInFocus;
    G.CPlayerInfo_MakePlayerSafe(G.CWorld_Players + focus * PLAYERINFO_STRIDE, 0);
    FLD(G.CPad_GetPad(0), OFF_PAD_DISABLE_CTL, uint8_t) = 0;
    *G.CHud_m_Wants_To_Draw_Hud = 1;
    G.CPlayerPed_SetWantedLevel(ped, 0);
    G.CClock_SetGameClock(12, 0);
    STAGE("game");
}

static int scripts_frozen(void)
{
    return g_freeroam_spawn && g_freeroam_ped && G.FindPlayerPed() == g_freeroam_ped;
}

static void freeroam_frame(void)
{
    if (!g_freeroam_spawn)
        return;
    void *ped = G.FindPlayerPed();
    if (ped && ped != g_freeroam_ped) {
        g_freeroam_ped = ped;
        freeroam_takeover(ped);
        pthread_mutex_lock(&g_tick_mu);
        rpcc_world_reset();          /* the world was (re)loaded: radar blips are gone */
        pthread_mutex_unlock(&g_tick_mu);
    }
}

static int any_remote_ped(void)
{
    for (int i = 0; i < GTA3MP_MAX_PLAYERS; i++)
        if (g_rp[i].ped)
            return 1;
    return 0;
}

static void mp_frame(void)
{
    uint64_t now = now_ms();
    freeroam_frame();
    /* single player / not configured: do not touch the game at all */
    if (mpn_status() == MPN_OFF && !any_remote_ped()) {
        pthread_mutex_lock(&g_tick_mu);
        g_last_game_tick = now;
        mpn_tick(now, NULL);        /* picks up a pending connect request; no game access */
        pthread_mutex_unlock(&g_tick_mu);
        return;
    }
    STAGE("mp_frame:local");
    mp_state st;
    int have_local = build_local_state(&st);

    pthread_mutex_lock(&g_tick_mu);
    g_last_game_tick = now;
    mpn_tick(now, have_local ? &st : NULL);

    int connected = mpn_status() == MPN_CONNECTED;
    if (connected) {
        STAGE("mp_frame:rpc");
        rpcc_frame(G.FindPlayerPed(), now);
    }
    for (int id = 0; id < GTA3MP_MAX_PLAYERS; id++) {
        remote_ped *r = &g_rp[id];
        const mpn_remote_t *m = &mpn_remote[id];
        if (r->ped && !ped_alive(r->ped)) {
            mp_log("remote %d ped vanished (deleted by game)", id);
            r->ped = NULL;
        }
        int want = connected && have_local && id != mpn_my_id && m->used && m->has_state &&
                   now - m->t_st < 5000;
        if (r->ped && (!want || m->st.model != r->model)) {
            despawn(id);
            continue;
        }
        if (want && !r->ped && now >= r->retry_at) {
            STAGE("mp_frame:spawn");
            spawn(id, m, now);
            continue;
        }
        if (r->ped) {
            int ps = FLD(r->ped, OFF_PED_STATE, int);
            if (ps == PED_STATE_DIE || ps == PED_STATE_DEAD) {
                /* killed locally: respawn from the network state */
                despawn(id);
                r->retry_at = now + 1000;
                continue;
            }
            STAGE("mp_frame:apply");
            apply_state(r, m, now);
        }
    }
    STAGE("game");
    pthread_mutex_unlock(&g_tick_mu);
}

/* keeps the connection alive while the game loop does not run (menu,
 * app in background); never touches game objects */
static void *keepalive_thread(void *arg)
{
    (void)arg;
    for (;;) {
        usleep(200 * 1000);
        uint64_t now = now_ms();
        if (now - g_last_game_tick < 500)
            continue;
        pthread_mutex_lock(&g_tick_mu);
        mpn_tick(now, NULL);
        pthread_mutex_unlock(&g_tick_mu);
    }
    return NULL;
}

/* ------------------------------------------------------------------------ */
/* overlay                                                                  */
/* ------------------------------------------------------------------------ */
static float g_text_scale = 1.0f;     /* user multiplier (nativeSetTextScale) */

static void to_u16(const char *s, uint16_t *out, size_t cap)
{
    size_t n = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p && n + 1 < cap) {
        if (*p < 0x80) {
            out[n++] = *p++;
        } else {
            /* the stock font has no glyphs outside ASCII; skip the UTF-8 sequence */
            p++;
            while ((*p & 0xC0) == 0x80)
                p++;
            out[n++] = '?';
        }
    }
    out[n] = 0;
}

static void font_color(uint32_t c)
{
    G.CFont_SetColor(&c);            /* CRGBA is passed by reference, see game.h */
}

static void font_begin(float scale, uint32_t color)
{
    float H = (float)G.OS_ScreenGetHeight();
    float base = H / 448.f * g_text_scale * scale;
    G.CFont_SetBackgroundOff();
    G.CFont_SetPropOn();
    G.CFont_SetFontStyle(0);
    G.CFont_SetScale(base * 0.45f, base * 0.8f);
    font_color(color);
    G.CFont_SetDropShadowPosition(1);
    uint32_t drop = rgba(0, 0, 0, 255);
    G.CFont_SetDropColor(&drop);
    G.CFont_SetRightJustifyOff();
}

static void draw_text(float x, float y, const char *s)
{
    uint16_t w[256];
    to_u16(s, w, 256);
    G.CFont_PrintString(x, y, w);
}

/* a small gold crown, bottom centre at (cx, yb), height h */
static void draw_crown(float cx, float yb, float h)
{
    uint32_t gold = rgba(255, 200, 40, 255), dark = rgba(120, 80, 0, 220);
    float w = h * 1.7f, sw = w * 0.22f;
    float l = cx - w / 2, r = cx + w / 2, band = yb - h * 0.38f;
    float o[4] = RECT(l - 1, band - 1, r + 1, yb + 1);
    G.CSprite2d_DrawRect(o, &dark);
    float b[4] = RECT(l, band, r, yb);
    G.CSprite2d_DrawRect(b, &gold);
    float s1[4] = RECT(l, yb - h * 0.8f, l + sw, band);
    float s2[4] = RECT(cx - sw / 2, yb - h, cx + sw / 2, band);
    float s3[4] = RECT(r - sw, yb - h * 0.8f, r, band);
    G.CSprite2d_DrawRect(s1, &gold);
    G.CSprite2d_DrawRect(s2, &gold);
    G.CSprite2d_DrawRect(s3, &gold);
}

static void draw_overlay(void)
{
    if (mpn_status() == MPN_OFF)
        return;                     /* single player: draw nothing */
    STAGE("overlay");
    float W = (float)G.OS_ScreenGetWidth(), H = (float)G.OS_ScreenGetHeight();
    uint64_t now = now_ms();
    char line[200];

    G.CFont_PushState();

    /* status line */
    int players = 0;
    for (int i = 0; i < GTA3MP_MAX_PLAYERS; i++)
        players += mpn_remote[i].used;
    /* small, at the bottom centre: out of the way of the radar and the HUD */
    font_begin(0.62f, rgba(230, 230, 230, 200));
    G.CFont_SetCentreOn();
    G.CFont_SetCentreSize(W);
    if (mpn_status() == MPN_CONNECTED)
        snprintf(line, sizeof line, "GTA3MP %s  -  %s  -  %d online", GTA3MP_VERSION,
                 mpn_server_name, players);
    else if (mpn_status() == MPN_KICKED)
        snprintf(line, sizeof line, "GTA3MP %s  -  kicked: %s", GTA3MP_VERSION, mpn_kick_reason);
    else
        snprintf(line, sizeof line, "GTA3MP %s  -  %s", GTA3MP_VERSION, mpn_status_text());
    draw_text(W * 0.5f, H * 0.962f, line);

    /* the server does not answer: most often the external IP is used from the same Wi-Fi */
    static int last_status = -1;
    static uint64_t status_since;
    if (mpn_status() != last_status) {
        last_status = mpn_status();
        status_since = now;
    }
    if ((last_status == MPN_CONNECTING || last_status == MPN_LOST) && now - status_since > 8000) {
        font_begin(0.62f, rgba(255, 140, 140, 255));
        G.CFont_SetCentreOn();
        G.CFont_SetCentreSize(W);
        snprintf(line, sizeof line,
                 mpn_rx_count == 0
                     ? "No answer from the server (sent %u, received %u). Same Wi-Fi as the server "
                       "PC? Use its LAN IP 192.168.x.x"
                     : "Server packets arrive but no welcome (sent %u, received %u): update the server",
                 mpn_tx_count, mpn_rx_count);
        draw_text(W * 0.5f, H * 0.962f - H / 448.f * g_text_scale * 10.f, line);
    }

    /* nametags: "Nick (id)" with health / armour bars underneath */
    font_begin(0.75f, rgba(255, 255, 255, 255));
    G.CFont_SetCentreOn();
    G.CFont_SetCentreSize(W);
    for (int id = 0; id < GTA3MP_MAX_PLAYERS; id++) {
        void *p = g_rp[id].ped;
        if (!p)
            continue;
        float pos[3];
        ent_get_pos(p, pos);
        RwV3d in = {pos[0], pos[1], pos[2] + 1.15f}, out;
        float sw, sh;
        if (!G.CSprite_CalcScreenCoors(&in, &out, &sw, &sh, 1))
            continue;
        if (out.z <= 0.5f || out.z > 80.f)
            continue;
        const mpn_remote_t *m = &mpn_remote[id];
        snprintf(line, sizeof line, "%s (%d)", m->nick, id);
        if (m->role == MP_ROLE_OWNER) {
            font_color(rgba(255, 200, 40, 255));        /* server owner: gold + crown */
            draw_crown(out.x, out.y - H * 0.006f, H * 0.022f);
        } else if (m->role == MP_ROLE_ADMIN) {
            font_color(rgba(255, 80, 80, 255));         /* admins: red */
        } else {
            font_color(rgba(255, 255, 255, 255));
        }
        draw_text(out.x, out.y, line);
        float bw = W * 0.045f, bh = H * 0.007f, bx = out.x - bw / 2;
        float by = out.y + H / 448.f * g_text_scale * 9.5f;
        float hp = m->st.health > 100 ? 1.f : m->st.health / 100.f;
        uint32_t back = rgba(0, 0, 0, 170), fill = rgba(200, 40, 40, 230);
        float r1[4] = RECT(bx - 1, by - 1, bx + bw + 1, by + bh + 1);
        float r2[4] = RECT(bx, by, bx + bw * hp, by + bh);
        G.CSprite2d_DrawRect(r1, &back);
        G.CSprite2d_DrawRect(r2, &fill);
        if (m->st.armour > 0) {
            float ar = m->st.armour > 100 ? 1.f : m->st.armour / 100.f;
            uint32_t grey = rgba(220, 220, 220, 230);
            float ay = by + bh + 2;
            float r3[4] = RECT(bx - 1, ay - 1, bx + bw + 1, ay + bh + 1);
            float r4[4] = RECT(bx, ay, bx + bw * ar, ay + bh);
            G.CSprite2d_DrawRect(r3, &back);
            G.CSprite2d_DrawRect(r4, &grey);
        }
    }
    G.CFont_PopState();
    STAGE("game");
}

/* ------------------------------------------------------------------------ */
/* hooks                                                                    */
/* ------------------------------------------------------------------------ */
static void (*orig_CGame_Process)(void);
static void (*orig_CHud_Draw)(void);
static void (*orig_CTheScripts_Process)(void);
static void (*orig_CMenuManager_Process)(void *self);
static void (*orig_CPad_UpdatePads)(void);

/* ---- "straight into multiplayer": start a new game from the main menu ---- */
static volatile int g_autostart;      /* armed by Java (online mode) */
static int g_autostart_done;
static uint64_t g_menu_since;

static void hook_CMenuManager_Process(void *self)
{
    orig_CMenuManager_Process(self);
    if (!g_autostart || g_autostart_done || g_game_running || !G.FrontEndMenuManager) {
        g_menu_since = 0;
        return;
    }
    /* CMenuManager::DoSettingsBeforeStartingAGame: strb wzr,[x9,#0x115] = m_bMenuActive */
    if (!G.FrontEndMenuManager[OFF_MENU_ACTIVE]) {
        g_menu_since = 0;
        return;
    }
    uint64_t now = now_ms();
    if (!g_menu_since)
        g_menu_since = now;
    if (now - g_menu_since < 1500)    /* let the main menu settle first */
        return;
    g_autostart_done = 1;
    mp_log("autostart: starting a new game from the main menu");
    STAGE("autostart");              /* a crash here disables autostart (Java) */
    /* what "New game" in the main menu calls (ProcessButtonPresses) */
    G.CMenuManager_DoSettingsBeforeStartingAGame(G.FrontEndMenuManager);
}

/* ---- modern camera: swipe to look, the player runs where the camera looks ---- */
static volatile int g_cam_modern;
static volatile int g_on_foot;         /* player ped exists and is not in a vehicle */
static pthread_mutex_t g_look_mu = PTHREAD_MUTEX_INITIALIZER;
static float g_look_dx, g_look_dy;
static int g_mouse_cam_set;

static void hook_CPad_UpdatePads(void)
{
    orig_CPad_UpdatePads();
    if (!g_game_running || !G.CCamera_m_bUseMouse3rdPerson)
        return;
    if (!g_cam_modern) {
        if (g_mouse_cam_set) {           /* switched off: back to the classic camera */
            *G.CCamera_m_bUseMouse3rdPerson = 0;
            g_mouse_cam_set = 0;
        }
        return;
    }
    if (G.FrontEndMenuManager && G.FrontEndMenuManager[OFF_MENU_ACTIVE])
        return;                          /* pause menu uses the pointer itself */
    /* CCam::Using3rdPersonMouseCam: ldrb w8,[m_bUseMouse3rdPerson]; mode == FOLLOWPED */
    *G.CCamera_m_bUseMouse3rdPerson = 1;
    if (!g_mouse_cam_set && G.TheCamera) {
        /* Process_FollowPedWithMouse: dBeta = -2.5 * x * [TheCamera+0x1a0] * fov/k,
         * dAlpha = 4 * y * [TheCamera+0x1a4]; a touch-only build may leave them 0 */
        float *acc = (float *)((uint8_t *)G.TheCamera + OFF_CAM_MOUSE_ACCEL);
        if (!(acc[0] > 0.0001f && acc[0] < 0.1f))
            acc[0] = 0.0025f;
        if (!(acc[1] > 0.0001f && acc[1] < 0.1f))
            acc[1] = 0.003f;
        mp_log("modern camera on (mouse accel %.4f %.4f)", acc[0], acc[1]);
    }
    g_mouse_cam_set = 1;
    float dx, dy;
    pthread_mutex_lock(&g_look_mu);
    dx = g_look_dx;
    dy = g_look_dy;
    g_look_dx = g_look_dy = 0;
    pthread_mutex_unlock(&g_look_mu);
    /* CCam::Process_FollowPedWithMouse: ldp s9,s8,[NewMouseControllerState,#8] (x, y).
     * Always written: the touch screen also feeds a fake mouse, which must not
     * turn the camera when the player only touches the stick or a button. */
    float *ms = (float *)(G.CPad_NewMouseControllerState + 8);
    ms[0] = dx;
    ms[1] = dy;
}

static void hook_CTheScripts_Process(void)
{
    if (scripts_frozen())
        return;                      /* free roam: story scripts stay paused */
    orig_CTheScripts_Process();
}

static void hook_CGame_Process(void)
{
    static int first = 1;
    if (first) {
        first = 0;
        g_game_running = 1;
        mp_log("first CGame::Process (game loop running)");
    }
    STAGE("game");
    orig_CGame_Process();
    mp_frame();
    void *me = G.FindPlayerPed();
    g_on_foot = me && !FLD(me, OFF_PED_INVEHICLE, uint8_t);
}

static void hook_CHud_Draw(void)
{
    static int first = 1;
    if (first) {
        first = 0;
        mp_log("first CHud::Draw");
    }
    orig_CHud_Draw();
    pthread_mutex_lock(&g_tick_mu);
    draw_overlay();
    pthread_mutex_unlock(&g_tick_mu);
}

/* ------------------------------------------------------------------------ */
/* JNI                                                                      */
/* ------------------------------------------------------------------------ */
static void jstr(JNIEnv *env, jstring s, char *out, size_t cap)
{
    out[0] = 0;
    if (!s)
        return;
    const char *c = (*env)->GetStringUTFChars(env, s, NULL);
    if (c) {
        snprintf(out, cap, "%s", c);
        (*env)->ReleaseStringUTFChars(env, s, c);
    }
}

JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeInit(JNIEnv *env, jclass cls, jstring dir)
{
    (void)cls;
    char path[512], d[480];
    jstr(env, dir, d, sizeof d);
    snprintf(path, sizeof path, "%s/gta3mp.log", d);
    crash_set_dir(d);
    pthread_mutex_lock(&g_log_mu);
    if (!g_logf)
        g_logf = fopen(path, "w");
    pthread_mutex_unlock(&g_log_mu);
    mp_log("GTA3MP %s, log file %s, hooks %s%s", GTA3MP_VERSION, path, g_ok ? "OK" : "OFF",
           g_safe_mode ? " (safe mode)" : "");
}

JNIEXPORT jint JNICALL Java_com_gta3mp_MP_nativeConnect(JNIEnv *env, jclass cls, jstring ip,
                                                       jint port, jstring nick)
{
    (void)cls;
    char sip[64], snick[64];
    jstr(env, ip, sip, sizeof sip);
    jstr(env, nick, snick, sizeof snick);
    if (!g_ok)
        return -10;
    int r = mpn_configure(sip, port, snick, 0);
    mp_log("connect %s:%d as '%s' -> %d", sip, port, snick, r);
    return r;
}

JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeDisconnect(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    mpn_disconnect();
}

JNIEXPORT jint JNICALL Java_com_gta3mp_MP_nativeChat(JNIEnv *env, jclass cls, jstring text)
{
    (void)cls;
    char t[GTA3MP_CHAT_LEN];
    jstr(env, text, t, sizeof t);
    return mpn_send_chat(t);
}

JNIEXPORT jstring JNICALL Java_com_gta3mp_MP_nativeStatus(JNIEnv *env, jclass cls)
{
    (void)cls;
    char s[160];
    if (!g_ok)
        snprintf(s, sizeof s, "hooks failed - see gta3mp.log");
    else if (mpn_status() == MPN_CONNECTED)
        snprintf(s, sizeof s, "connected to %s (id %d)", mpn_server_name, mpn_my_id);
    else
        snprintf(s, sizeof s, "%s", mpn_status_text());
    return (*env)->NewStringUTF(env, s);
}

JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeSetFreeroam(JNIEnv *env, jclass cls, jint spawn)
{
    (void)env;
    (void)cls;
    if (spawn < 0 || spawn > 2)
        spawn = 1;
    if (spawn != g_freeroam_spawn) {
        mp_log("free roam: %s", spawn ? (spawn == 2 ? "on (police)" : "on (hospital)") : "off (story)");
        g_freeroam_ped = NULL;       /* re-run the takeover with the new point */
    }
    g_freeroam_spawn = spawn;
}

JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeSetTextScale(JNIEnv *env, jclass cls, jfloat s)
{
    (void)env;
    (void)cls;
    if (s > 0.2f && s < 5.f)
        g_text_scale = s;
}

/* <external storage>/Android/data/<package>/files, from /proc/self/cmdline */
static void default_files_dir(char *out, size_t cap)
{
    char pkg[128] = "com.rockstar.gta3";
    FILE *f = fopen("/proc/self/cmdline", "r");
    if (f) {
        size_t n = fread(pkg, 1, sizeof pkg - 1, f);
        pkg[n] = 0;
        fclose(f);
        char *colon = strchr(pkg, ':');      /* "pkg:service" processes */
        if (colon)
            *colon = 0;
        if (!pkg[0])
            snprintf(pkg, sizeof pkg, "com.rockstar.gta3");
    }
    snprintf(out, cap, "/storage/emulated/0/Android/data/%s/files", pkg);
}

/* next UI event for Java (dialog / game text), or null */
JNIEXPORT jstring JNICALL Java_com_gta3mp_MP_nativePollUi(JNIEnv *env, jclass cls)
{
    (void)cls;
    static char ev[1600];
    pthread_mutex_lock(&g_tick_mu);
    int have = rpcc_poll_ui(ev, sizeof ev);
    pthread_mutex_unlock(&g_tick_mu);
    return have ? (*env)->NewStringUTF(env, ev) : NULL;
}

JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeDialogResponse(JNIEnv *env, jclass cls, jint id,
                                                               jint button, jint item, jstring text)
{
    (void)cls;
    char t[GTA3MP_CHAT_LEN];
    jstr(env, text, t, sizeof t);
    rpcc_dialog_response(id, button, item, t);
}

/* recent chat lines for the Java overlay: "RRGGBBAA\x1ftext" joined by '\n', oldest first */
JNIEXPORT jstring JNICALL Java_com_gta3mp_MP_nativeChatLines(JNIEnv *env, jclass cls)
{
    (void)cls;
    static char out[MPN_CHAT_LINES * (sizeof(mpn_chat[0].text) + 12)];
    size_t n = 0;
    uint64_t now = now_ms();
    out[0] = 0;
    pthread_mutex_lock(&g_tick_mu);
    for (int k = mpn_chat_count; k >= 1; k--) {
        const mpn_chat_line *l = &mpn_chat[(mpn_chat_head - k + MPN_CHAT_LINES) % MPN_CHAT_LINES];
        if (now - l->t > 60000)
            continue;
        int w = snprintf(out + n, sizeof out - n, "%s%08X\x1f%s", n ? "\n" : "",
                         (unsigned)l->color, l->text);
        if (w < 0 || (size_t)w >= sizeof out - n)
            break;
        n += (size_t)w;
    }
    pthread_mutex_unlock(&g_tick_mu);
    return (*env)->NewStringUTF(env, out);
}

JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeSetAutostart(JNIEnv *env, jclass cls, jint on)
{
    (void)env;
    (void)cls;
    g_autostart = on;
}

JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeSetCamera(JNIEnv *env, jclass cls, jint modern)
{
    (void)env;
    (void)cls;
    g_cam_modern = modern;
}

/* 1 if a swipe should turn the camera now (on foot, in the game, not paused) */
JNIEXPORT jint JNICALL Java_com_gta3mp_MP_nativeLookActive(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    return g_ok && g_cam_modern && g_game_running && g_on_foot && G.CCamera_m_bUseMouse3rdPerson &&
           !(G.FrontEndMenuManager && G.FrontEndMenuManager[OFF_MENU_ACTIVE]);
}

JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeLook(JNIEnv *env, jclass cls, jfloat dx, jfloat dy)
{
    (void)env;
    (void)cls;
    pthread_mutex_lock(&g_look_mu);
    g_look_dx += dx;
    g_look_dy += dy;
    pthread_mutex_unlock(&g_look_mu);
}

JNIEXPORT jint JNICALL Java_com_gta3mp_MP_nativeMarkerPrompt(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    return rpcc_marker_prompt();
}

JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeMarkerAction(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    pthread_mutex_lock(&g_tick_mu);
    rpcc_marker_action();
    pthread_mutex_unlock(&g_tick_mu);
}

JNIEXPORT jint JNICALL Java_com_gta3mp_MP_nativeGameRunning(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    return g_game_running;
}

JNIEXPORT jint JNICALL Java_com_gta3mp_MP_nativeIsSafeMode(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    return g_safe_mode;
}

JNIEXPORT jint JNI_OnLoad(JavaVM *vm, void *reserved)
{
    (void)vm;
    (void)reserved;
    char dir[256], path[320];
    STAGE("JNI_OnLoad");
    default_files_dir(dir, sizeof dir);
    crash_init(dir);
    snprintf(path, sizeof path, "%s/gta3mp.log", dir);
    g_logf = fopen(path, "w");
    g_logf2 = fopen("/storage/emulated/0/Download/gta3mp.log", "w");
    mpn_log = mp_log;
    mpn_rpc_cb = rpcc_on_rpc;
    mpn_session_cb = rpcc_on_session;
    mp_log("GTA3MP %s loading (dir %s)", GTA3MP_VERSION, dir);
    snprintf(path, sizeof path, "%s/gta3mp_safemode", dir);
    char crashed[320];
    snprintf(crashed, sizeof crashed, "%s/gta3mp_crash.txt", dir);
    if (access(path, F_OK) == 0 || access(crashed, F_OK) == 0) {
        /* user-selected safe mode, or the previous run crashed and its report
         * has not been shown yet: start without hooks so the game can come up
         * and show the report (if it still crashes, the game itself crashes) */
        g_safe_mode = access(path, F_OK) == 0 ? 1 : 2;
        mp_log("safe mode (%s): no hooks installed",
               g_safe_mode == 1 ? "selected by user" : "previous run crashed");
        STAGE("game");
        return JNI_VERSION_1_6;
    }
#ifdef GTA3MP_NO_HOOKS
    g_safe_mode = 3;                 /* diagnostic build: library + Java only */
    mp_log("diagnostic build: hooks disabled at compile time");
    STAGE("game");
    return JNI_VERSION_1_6;
#endif
    STAGE("JNI_OnLoad:resolve");
    if (game_resolve() == 0) {
        STAGE("JNI_OnLoad:hooks");
        build_remote_vtable();
        int e = 0;
        e |= got_hook("_ZN5CGame7ProcessEv", (void *)hook_CGame_Process, (void **)&orig_CGame_Process);
        e |= got_hook("_ZN4CHud4DrawEv", (void *)hook_CHud_Draw, (void **)&orig_CHud_Draw);
        e |= got_hook("_ZN11CTheScripts7ProcessEv", (void *)hook_CTheScripts_Process,
                      (void **)&orig_CTheScripts_Process);
        /* optional: the multiplayer works without them */
        if (got_hook("_ZN12CMenuManager7ProcessEv", (void *)hook_CMenuManager_Process,
                     (void **)&orig_CMenuManager_Process) != 0)
            G.FrontEndMenuManager = NULL;
        if (got_hook("_ZN4CPad10UpdatePadsEv", (void *)hook_CPad_UpdatePads,
                     (void **)&orig_CPad_UpdatePads) != 0)
            G.CCamera_m_bUseMouse3rdPerson = NULL;
        g_ok = e == 0;
        if (g_ok) {
            pthread_t th;
            pthread_create(&th, NULL, keepalive_thread, NULL);
            pthread_detach(th);
        }
    }
    mp_log("init %s (libR1 base %p)", g_ok ? "OK" : "FAILED - multiplayer disabled",
           (void *)g_r1_base);
    STAGE("game");
    return JNI_VERSION_1_6;
}
