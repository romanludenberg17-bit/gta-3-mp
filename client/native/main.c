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
    RESOLVE(CVehicle_new, "_ZN8CVehiclenwEm");
    RESOLVE(CCamera_SetCamPositionForFixedMode, "_ZN7CCamera26SetCamPositionForFixedModeERK7CVectorS2_");
    RESOLVE(CCamera_TakeControlNoEntity, "_ZN7CCamera19TakeControlNoEntityERK7CVectorsi");
    RESOLVE(CRadar_SetEntityBlip, "_ZN6CRadar13SetEntityBlipE9eBlipTypeij12eBlipDisplay");
    RESOLVE(CRadar_ChangeBlipColour, "_ZN6CRadar16ChangeBlipColourEij");
    RESOLVE(CPools_GetPedRef, "_ZN6CPools9GetPedRefEP4CPed");
    RESOLVE(CAutomobile_ctor, "_ZN11CAutomobileC1Eih");
    RESOLVE(CBoat_ctor, "_ZN5CBoatC1Eih");
    RESOLVE(CAutomobile_BlowUpCar, "_ZN11CAutomobile9BlowUpCarEP7CEntity");
    RESOLVE(CBoat_BlowUpCar, "_ZN5CBoat9BlowUpCarEP7CEntity");
    RESOLVE(CPed_WarpPedIntoCar, "_ZN4CPed14WarpPedIntoCarEP8CVehicle");
    RESOLVE(CEntity_PruneReferences, "_ZN7CEntity15PruneReferencesEv");
    RESOLVE(CPed_GiveWeapon, "_ZN4CPed10GiveWeaponE11eWeaponTypej");
    RESOLVE(CPed_SetCurrentWeapon, "_ZN4CPed16SetCurrentWeaponEi");
    RESOLVE(CPed_ClearWeapons, "_ZN4CPed12ClearWeaponsEv");
    RESOLVE(CWeaponInfo_GetWeaponInfo, "_ZN11CWeaponInfo13GetWeaponInfoE11eWeaponType");
    RESOLVE(CWeapon_Fire, "_ZN7CWeapon4FireEP7CEntityP7CVector");
    RESOLVE(CPed_InflictDamage, "_ZN4CPed13InflictDamageEPv11eWeaponTypef14ePedPieceTypesh");
    RESOLVE(CTheCarGenerators_CreateCarGenerator, "_ZN17CTheCarGenerators18CreateCarGeneratorEffffisshhhtt");
    RESOLVE(CTheCarGenerators_CarGeneratorArray, "_ZN17CTheCarGenerators17CarGeneratorArrayE");
    RESOLVE(CTheCarGenerators_NumOfCarGenerators, "_ZN17CTheCarGenerators18NumOfCarGeneratorsE");
    RESOLVE(CCarGenerator_SwitchOn, "_ZN13CCarGenerator8SwitchOnEv");
    RESOLVE(vtbl_CAutomobile, "_ZTV11CAutomobile");
    RESOLVE(vtbl_CBoat, "_ZTV5CBoat");
    RESOLVE(CPools_ms_pVehiclePool, "_ZN6CPools15ms_pVehiclePoolE");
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
    /* 0.5.0 */
    void    *veh;            /* the player's car, driven by the network state */
    int      veh_model;
    int      veh_type;       /* MP_VEH_* */
    int      wrecked;        /* BlowUpCar done for the current car */
    int      weapon;         /* weapon the puppet holds */
    int      dead_shown;     /* death animation played for MP_FLAG_DEAD */
    uint64_t veh_retry_at;
    int      blip;           /* radar/map blip that follows the ped (-1 = none) */
    void    *blip_ped;
    int      blip_color;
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

static void unseat(void *ped);

static void despawn(int id)
{
    remote_ped *r = &g_rp[id];
    if (r->blip_ped) {
        if (G.CRadar_ClearBlip)
            G.CRadar_ClearBlip(r->blip);         /* stale handles are ignored by the game */
        r->blip_ped = NULL;
    }
    if (r->ped && ped_alive(r->ped)) {
        if (FLD(r->ped, OFF_PED_INVEHICLE, uint8_t) || FLD(r->ped, OFF_PED_VEHICLE, void *))
            unseat(r->ped);
        G.CPopulation_RemovePed(r->ped);
        mp_log("despawned remote %d", id);
    }
    if (r->ped)
        skin_release(r->slot);
    r->ped = NULL;
    r->slot = -1;
    r->weapon = 0;
    r->dead_shown = 0;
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

static void remote_weapon(remote_ped *r, const mp_state *s, uint64_t now);

/* players on the radar and the map: an entity blip follows the ped (in a car the
 * seated ped moves with it). Colours: radar trace colours (0 red .. 4 yellow) */
static void remote_blip(remote_ped *r, const mpn_remote_t *m)
{
    if (!G.CRadar_SetEntityBlip || !G.CPools_GetPedRef)
        return;
    int color = m->role == MP_ROLE_OWNER ? 4 : m->role == MP_ROLE_ADMIN ? 0 : 2;
    if (r->blip_ped != r->ped) {
        if (r->blip_ped)
            G.CRadar_ClearBlip(r->blip);
        r->blip = G.CRadar_SetEntityBlip(BLIP_CHAR, G.CPools_GetPedRef(r->ped), (unsigned)color,
                                          BLIP_DISPLAY_BLIP_ONLY);
        r->blip_ped = r->ped;
        r->blip_color = color;
    } else if (r->blip_color != color) {
        G.CRadar_ChangeBlipColour(r->blip, (unsigned)color);
        r->blip_color = color;
    }
}

static void apply_state(remote_ped *r, const mpn_remote_t *m, uint64_t now)
{
    void *p = r->ped;
    const mp_state *s = &m->st;
    if (FLD(p, OFF_PED_INVEHICLE, uint8_t))
        return;                          /* seated: the car carries it */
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
    remote_weapon(r, s, now);
}

static int remote_of_vehicle(void *v);

static int veh_kind(void *v)
{
    void *vp = *(void **)v;
    if (G.vtbl_CAutomobile && vp == (void *)(G.vtbl_CAutomobile + 2))
        return MP_VEH_CAR;
    if (G.vtbl_CBoat && vp == (void *)(G.vtbl_CBoat + 2))
        return MP_VEH_BOAT;
    return MP_VEH_OTHER;
}

static uint8_t clamp_u8(float v) { return (uint8_t)(v <= 0 ? 0 : v >= 255 ? 255 : v); }

static void *active_cam(void)
{
    uint8_t *cam = (uint8_t *)G.TheCamera;
    if (!cam)
        return NULL;
    uint8_t act = cam[OFF_CAMERA_ACTIVE];
    return cam + OFF_CAMERA_CAMS + (act > 1 ? 0 : act) * CCAM_STRIDE;
}

static int build_local_state(mp_state *st)
{
    void *ped = G.FindPlayerPed();
    if (!ped)
        return 0;
    memset(st, 0, sizeof *st);
    st->veh_owner = 0xFF;
    void *src = ped;
    void *v = FLD(ped, OFF_PED_INVEHICLE, uint8_t) ? FLD(ped, OFF_PED_VEHICLE, void *) : NULL;
    if (v) {
        src = v;
        st->flags |= MP_FLAG_IN_VEHICLE;
        st->veh_model = (uint16_t)FLD(v, OFF_ENT_MODEL, int16_t);
        st->veh_type = (uint8_t)veh_kind(v);
        memcpy(st->veh_right, (uint8_t *)v + OFF_MAT_RIGHT, 12);
        memcpy(st->veh_fwd, (uint8_t *)v + OFF_MAT_FORWARD, 12);
        memcpy(st->veh_turn, (uint8_t *)v + OFF_PHYS_TURNSPEED, 12);
        st->veh_health = FLD(v, OFF_VEH_HEALTH, float);
        st->veh_col[0] = FLD(v, OFF_VEH_COLOUR, uint8_t);
        st->veh_col[1] = FLD(v, OFF_VEH_COLOUR + 1, uint8_t);
        if (ent_status(v) == STATUS_WRECKED)
            st->flags |= MP_FLAG_WRECKED;
        if (FLD(v, OFF_VEH_DRIVER, void *) != ped) {
            st->flags |= MP_FLAG_PASSENGER;
            int o = remote_of_vehicle(v);
            st->veh_owner = (uint8_t)(o >= 0 ? o : 0xFF);
        }
    }
    ent_get_pos(src, st->pos);
    memcpy(st->vel, (uint8_t *)src + OFF_PHYS_MOVESPEED, 12);
    st->heading = FLD(ped, OFF_PED_ROT_CUR, float);
    int ms = FLD(ped, OFF_PED_MOVESTATE, int);
    st->move_state = (uint8_t)(ms < 0 || ms > 7 ? 0 : ms);
    st->health = clamp_u8(FLD(ped, OFF_PED_HEALTH, float));
    st->armour = clamp_u8(FLD(ped, OFF_PED_ARMOUR, float));
    int8_t slot = FLD(ped, OFF_PED_CURWEAPON, int8_t);
    if (slot >= 0 && slot < 13) {
        uint8_t *w = (uint8_t *)ped + OFF_PED_WEAPONS + slot * WEAPON_STRIDE;
        st->weapon = (uint8_t)FLD(w, 0, int);
        int ammo = FLD(w, WEAPON_OFF_AMMO, int);
        st->ammo = (uint16_t)(ammo < 0 ? 0 : ammo > 65535 ? 65535 : ammo);
        if (FLD(w, WEAPON_OFF_STATE, int) == 1 && !v)
            st->flags |= MP_FLAG_FIRING;
    }
    uint8_t *wanted = FLD(ped, OFF_PLAYER_WANTED, uint8_t *);
    if (wanted) {
        int lvl = FLD(wanted, OFF_WANTED_LEVEL, int);
        st->wanted = (uint8_t)(lvl < 0 ? 0 : lvl > 6 ? 6 : lvl);
    }
    uint8_t *cam = active_cam();
    if (cam) {
        const float *f = (const float *)(cam + OFF_CCAM_FRONT);
        for (int k = 0; k < 3; k++) {
            float c = f[k] * 127.f;
            st->aim[k] = (int8_t)(c > 127 ? 127 : c < -127 ? -127 : c);
        }
    }
    st->model = (uint16_t)rpcc_local_skin();
    int ps = FLD(ped, OFF_PED_STATE, int);
    if (ps == PED_STATE_DIE || ps == PED_STATE_DEAD)
        st->flags |= MP_FLAG_DEAD;
    return 1;
}

/* ---------------------------------------------------------------------- */
/* vehicles: every remote driver gets a local copy of the car, posed from   */
/* the network state every frame; doors locked, created as mission cars     */
/* ---------------------------------------------------------------------- */
static void *g_orphan[8];          /* puppet cars kept because the local player sits in one */
static uint8_t (*orig_CPed_InflictDamage)(void *, void *, int, float, int, uint8_t);
static volatile int g_remote_fire = 1;
static volatile int g_veh_sync = 1;        /* off after a crash in vehicle code (Java pref) */

static int veh_alive(void *v)
{
    if (!v || !G.CPools_ms_pVehiclePool)
        return 0;
    uint8_t *pool = *(uint8_t **)G.CPools_ms_pVehiclePool;
    if (!pool)
        return 0;
    uint8_t *entries = *(uint8_t **)(pool + 0x0);
    int8_t *flags = *(int8_t **)(pool + 0x8);
    int size = *(int *)(pool + 0x10);
    ptrdiff_t off = (uint8_t *)v - entries;
    if (off < 0 || off % VEH_POOL_STRIDE != 0 || off / VEH_POOL_STRIDE >= size)
        return 0;
    return flags[off / VEH_POOL_STRIDE] >= 0;
}

static int puppet_veh(void *v)
{
    return veh_alive(v) && veh_kind(v) != MP_VEH_OTHER &&
           FLD(v, OFF_VEH_CREATEDBY, uint8_t) == CREATED_BY_MISSION_VEH;
}

static int remote_of_vehicle(void *v)
{
    if (!v)
        return -1;
    for (int i = 0; i < GTA3MP_MAX_PLAYERS; i++)
        if (g_rp[i].veh == v)
            return i;
    return -1;
}

static int remote_of_ped(void *p)
{
    if (!p)
        return -1;
    for (int i = 0; i < GTA3MP_MAX_PLAYERS; i++)
        if (g_rp[i].ped == p)
            return i;
    return -1;
}

/* take a ped out of its vehicle without any animation (it is deleted next) */
static void unseat(void *ped)
{
    void *v = FLD(ped, OFF_PED_VEHICLE, void *);
    if (v && veh_alive(v)) {
        if (FLD(v, OFF_VEH_DRIVER, void *) == ped)
            FLD(v, OFF_VEH_DRIVER, void *) = NULL;
        for (int k = 0; k < VEH_MAX_PASSENGERS; k++)
            if (FLD(v, OFF_VEH_PASSENGERS + k * 8, void *) == ped)
                FLD(v, OFF_VEH_PASSENGERS + k * 8, void *) = NULL;
    }
    FLD(ped, OFF_PED_VEHICLE, void *) = NULL;
    FLD(ped, OFF_PED_VEHICLE2, void *) = NULL;
    FLD(ped, OFF_PED_INVEHICLE, uint8_t) = 0;
    /* the vehicle registered references to the ped's fields and vice versa */
    if (v && veh_alive(v))
        G.CEntity_PruneReferences(v);
    G.CEntity_PruneReferences(ped);
}

/* warp `ped` into `v` as driver or passenger, keeping the car's status
 * (WarpPedIntoCar makes it PLAYER or PHYSICS by the ped type) */
static void warp_into(void *ped, void *v, int driver, int status)
{
    STAGE("warp");
    FLD(ped, OFF_PED_OBJECTIVE, int) = driver ? OBJ_ENTER_AS_DRIVER : OBJ_ENTER_AS_PASSENGER;
    G.CPed_WarpPedIntoCar(ped, v);
    ent_set_status(v, status);
    STAGE("game");
}

static void veh_set_pose(void *v, const mp_state *s, const float pos[3])
{
    float *r = (float *)((uint8_t *)v + OFF_MAT_RIGHT);
    float *f = (float *)((uint8_t *)v + OFF_MAT_FORWARD);
    float *u = (float *)((uint8_t *)v + OFF_MAT_UP);
    memcpy(r, s->veh_right, 12);
    memcpy(f, s->veh_fwd, 12);
    u[0] = r[1] * f[2] - r[2] * f[1];
    u[1] = r[2] * f[0] - r[0] * f[2];
    u[2] = r[0] * f[1] - r[1] * f[0];
    ent_set_pos(v, pos);
}

static void veh_destroy(void *v)
{
    if (!puppet_veh(v))
        return;
    for (int i = 0; i < GTA3MP_MAX_PLAYERS; i++) {
        void *p = g_rp[i].ped;
        if (p && ped_alive(p) && FLD(p, OFF_PED_VEHICLE, void *) == v)
            despawn(i);
    }
    void *me = G.FindPlayerPed();
    if (me && FLD(me, OFF_PED_INVEHICLE, uint8_t) && FLD(me, OFF_PED_VEHICLE, void *) == v) {
        for (int k = 0; k < 8; k++)          /* the local player rides in it: keep it */
            if (!g_orphan[k]) {
                g_orphan[k] = v;
                return;
            }
    }
    /* remove passengers that are not ours (nobody else should be inside) */
    if (FLD(v, OFF_VEH_DRIVER, void *))
        FLD(v, OFF_VEH_DRIVER, void *) = NULL;
    STAGE("veh_destroy");
    G.CWorld_Remove(v);
    void **vt = *(void ***)v;
    ((void (*)(void *))vt[1])(v);           /* deleting destructor -> pool */
    STAGE("game");
}

static void *veh_create(const mp_state *s)
{
    int model = s->veh_model;
    if (model < 90 || model > 160 || !game_load_model(model))
        return NULL;
    STAGE("veh_create");
    void *v = G.CVehicle_new(VEH_POOL_STRIDE);
    if (!v) {
        STAGE("game");
        return NULL;
    }
    if (s->veh_type == MP_VEH_BOAT)
        G.CBoat_ctor(v, model, CREATED_BY_MISSION_VEH);
    else
        G.CAutomobile_ctor(v, model, CREATED_BY_MISSION_VEH);
    veh_set_pose(v, s, s->pos);
    FLD(v, OFF_VEH_COLOUR, uint8_t) = s->veh_col[0];
    FLD(v, OFF_VEH_COLOUR + 1, uint8_t) = s->veh_col[1];
    FLD(v, OFF_VEH_DOORLOCK, int) = CARLOCK_LOCKED;      /* nobody hijacks a player's car */
    ent_set_status(v, STATUS_ABANDONED);
    G.CEntity_UpdateRwFrame(v);
    G.CWorld_Add(v);
    STAGE("game");
    return v;
}

static void veh_apply(remote_ped *r, const mpn_remote_t *m, uint64_t now)
{
    void *v = r->veh;
    const mp_state *s = &m->st;
    float dt = (float)(now - m->t_st);
    if (dt > 300.f)
        dt = 300.f;
    float steps = dt / 20.f;
    float tgt[3], cur[3];
    for (int k = 0; k < 3; k++)
        tgt[k] = s->pos[k] + s->vel[k] * steps;
    ent_get_pos(v, cur);
    float dx = tgt[0] - cur[0], dy = tgt[1] - cur[1], dz = tgt[2] - cur[2];
    if (dx * dx + dy * dy + dz * dz < 10.f * 10.f) {
        cur[0] += dx * 0.5f;
        cur[1] += dy * 0.5f;
        cur[2] += dz * 0.5f;
    } else {
        memcpy(cur, tgt, sizeof cur);
    }
    veh_set_pose(v, s, cur);
    memcpy((uint8_t *)v + OFF_PHYS_MOVESPEED, s->vel, 12);
    memcpy((uint8_t *)v + OFF_PHYS_TURNSPEED, s->veh_turn, 12);
    if (s->flags & MP_FLAG_WRECKED) {
        if (!r->wrecked) {
            r->wrecked = 1;
            STAGE("veh_blowup");
            if (r->veh_type == MP_VEH_BOAT)
                G.CBoat_BlowUpCar(v, NULL);
            else
                G.CAutomobile_BlowUpCar(v, NULL);
            STAGE("game");
        }
    } else {
        /* never let a copy burn out on its own: the owner decides when it explodes */
        float h = s->veh_health;
        FLD(v, OFF_VEH_HEALTH, float) = h < 300.f ? 300.f : h;
    }
    G.CPhysical_RemoveAndAdd(v);
    G.CEntity_UpdateRwFrame(v);
}

/* the remote player's car and seat; called after the ped exists */
static void remote_vehicle(int id, remote_ped *r, const mpn_remote_t *m, uint64_t now)
{
    const mp_state *s = &m->st;
    int in = (s->flags & MP_FLAG_IN_VEHICLE) && !(s->flags & MP_FLAG_DEAD);
    int driver = in && !(s->flags & MP_FLAG_PASSENGER) && s->veh_type != MP_VEH_OTHER;
    if (r->veh && !puppet_veh(r->veh)) {
        r->veh = NULL;                       /* deleted by the game (new game, load) */
    }
    if (driver) {
        if (r->veh && (r->veh_model != s->veh_model || r->veh_type != s->veh_type)) {
            veh_destroy(r->veh);             /* got into another car */
            r->veh = NULL;
        }
        if (!r->veh && now >= r->veh_retry_at) {
            r->veh = veh_create(s);
            r->veh_model = s->veh_model;
            r->veh_type = s->veh_type;
            r->wrecked = 0;
            if (!r->veh)
                r->veh_retry_at = now + 3000;
            else
                mp_log("remote %d: car %d created", id, s->veh_model);
        }
        if (r->veh) {
            veh_apply(r, m, now);
            void *p = r->ped;
            if (p && FLD(p, OFF_PED_VEHICLE, void *) != r->veh) {
                if (FLD(p, OFF_PED_INVEHICLE, uint8_t)) {
                    despawn(id);             /* sits elsewhere: respawn and seat again */
                    return;
                }
                warp_into(p, r->veh, 1, STATUS_PHYSICS);
            }
        }
        return;
    }
    /* not driving: the car stays parked where it was left */
    if (r->veh && FLD(r->veh, OFF_VEH_DRIVER, void *) == r->ped && r->ped) {
        despawn(id);                         /* got out: a fresh ped on foot */
        ent_set_status(r->veh, STATUS_ABANDONED);
        return;
    }
    if (in && (s->flags & MP_FLAG_PASSENGER) && r->ped && !FLD(r->ped, OFF_PED_INVEHICLE, uint8_t)) {
        void *target = NULL;
        int st = STATUS_PHYSICS;
        if (s->veh_owner == mpn_my_id) {
            void *me = G.FindPlayerPed();
            if (me && FLD(me, OFF_PED_INVEHICLE, uint8_t)) {
                target = FLD(me, OFF_PED_VEHICLE, void *);
                st = ent_status(target);
            }
        } else if (s->veh_owner < GTA3MP_MAX_PLAYERS && g_rp[s->veh_owner].veh) {
            target = g_rp[s->veh_owner].veh;
            st = ent_status(target);
        }
        if (target && veh_alive(target))
            warp_into(r->ped, target, 0, st);
    } else if (!in && r->ped && FLD(r->ped, OFF_PED_INVEHICLE, uint8_t)) {
        despawn(id);                         /* left the passenger seat */
    }
}

static void orphans_frame(void)
{
    void *me = G.FindPlayerPed();
    for (int k = 0; k < 8; k++) {
        void *v = g_orphan[k];
        if (!v)
            continue;
        if (!puppet_veh(v)) {
            g_orphan[k] = NULL;
            continue;
        }
        if (!(me && FLD(me, OFF_PED_INVEHICLE, uint8_t) && FLD(me, OFF_PED_VEHICLE, void *) == v)) {
            g_orphan[k] = NULL;
            veh_destroy(v);
        }
    }
}

/* ---- passenger seat in a friend's car ---------------------------------- */
static volatile int g_passenger_prompt = -1;
static volatile int g_enter_req;

static int free_passenger_seat(void *v)
{
    for (int k = 0; k < VEH_MAX_PASSENGERS; k++)
        if (!FLD(v, OFF_VEH_PASSENGERS + k * 8, void *))
            return 1;
    return 0;
}

static void passenger_frame(void)
{
    void *me = G.FindPlayerPed();
    int best = -1;
    float best_d2 = 4.5f * 4.5f;
    if (me && !FLD(me, OFF_PED_INVEHICLE, uint8_t)) {
        float p[3];
        ent_get_pos(me, p);
        for (int i = 0; i < GTA3MP_MAX_PLAYERS; i++) {
            void *v = g_rp[i].veh;
            if (!v || !puppet_veh(v) || FLD(v, OFF_VEH_DRIVER, void *) == NULL ||
                ent_status(v) == STATUS_WRECKED || !free_passenger_seat(v))
                continue;
            float q[3];
            ent_get_pos(v, q);
            float d2 = (p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) +
                       (p[2] - q[2]) * (p[2] - q[2]);
            if (d2 < best_d2) {
                best_d2 = d2;
                best = i;
            }
        }
    }
    g_passenger_prompt = best;
    if (g_enter_req) {
        g_enter_req = 0;
        if (best >= 0) {
            mp_log("entering the car of %d as passenger", best);
            warp_into(me, g_rp[best].veh, 0, STATUS_PHYSICS);
        }
    }
}

/* ---- weapons and shots of remote players --------------------------------- */
static void remote_weapon(remote_ped *r, const mp_state *s, uint64_t now)
{
    (void)now;
    void *p = r->ped;
    int w = s->weapon;
    if (w != r->weapon) {
        r->weapon = w;
        STAGE("remote_weapon");
        if (w > 0 && w <= 12)
            game_give_weapon(p, w, 30000, 1);
        else
            G.CPed_SetCurrentWeapon(p, 0);
        STAGE("game");
    }
    /* guns only: the shots are drawn (sound, flash, tracers); the damage they do
     * to the local player is blocked, the shooter's game reports real hits */
    if (g_remote_fire && (s->flags & MP_FLAG_FIRING) && w >= 2 && w <= 8) {
        uint8_t *wp = (uint8_t *)p + OFF_PED_WEAPONS + w * WEAPON_STRIDE;
        if (FLD(wp, 0, int) != w)
            return;
        FLD(wp, WEAPON_OFF_AMMO, int) = 30000;
        float pos[3];
        ent_get_pos(p, pos);
        float t[3];
        for (int k = 0; k < 3; k++)
            t[k] = pos[k] + s->aim[k] / 127.f * 60.f;
        t[2] += 0.5f;
        STAGE("remote_fire");
        G.CWeapon_Fire(wp, p, t);
        STAGE("game");
    }
}

/* ---- damage --------------------------------------------------------------
 * The attacker's game decides what hit: hits on remote players are sent to
 * the server (RPC_C_HIT) and applied by the victim's game. Remote copies never
 * take local damage. */
static int g_last_attacker = -1, g_last_attacker_weapon = -1;
static uint64_t g_last_attacker_t;

static void send_hit(int victim, int weapon, float dmg, int piece)
{
    rpc_w w;
    rpc_begin(&w, RPC_C_HIT);
    rpc_u8(&w, (uint8_t)victim);
    rpc_u8(&w, (uint8_t)weapon);
    rpc_f32(&w, dmg);
    rpc_u8(&w, (uint8_t)piece);
    mpn_send_rpc(w.buf, w.n);
}

static uint8_t hook_CPed_InflictDamage(void *ped, void *by, int weapon, float dmg, int piece, uint8_t dir)
{
    int rid = remote_of_ped(ped);
    if (rid >= 0) {
        void *me = G.FindPlayerPed();
        void *myveh = me && FLD(me, OFF_PED_INVEHICLE, uint8_t) ? FLD(me, OFF_PED_VEHICLE, void *) : NULL;
        int mine = me && (by == me || (myveh && by == myveh));
        /* car hits are done by the victim's own physics (our car is there too) */
        if (mine && weapon != WEAPON_RAMMEDBYCAR && weapon != WEAPON_RUNOVERBYCAR && dmg > 0 &&
            mpn_status() == MPN_CONNECTED && !(mpn_remote[rid].st.flags & MP_FLAG_DEAD))
            send_hit(rid, weapon, dmg, piece);
        return 0;
    }
    void *me = G.FindPlayerPed();
    if (ped && ped == me && by) {
        int att = remote_of_ped(by);
        if (att >= 0)
            return 0;                        /* drawn shots: the real hit comes as RPC_S_HIT */
        att = remote_of_vehicle(by);
        if (att >= 0) {                      /* run over by a player's car */
            g_last_attacker = att;
            g_last_attacker_weapon = weapon;
            g_last_attacker_t = now_ms();
        }
    }
    return orig_CPed_InflictDamage(ped, by, weapon, dmg, piece, dir);
}

/* RPC_S_HIT on the game thread (rpc_client.c) */
void mp_apply_hit(void *ped, int attacker, int weapon, float dmg, int piece)
{
    void *by = NULL;
    if (attacker >= 0 && attacker < GTA3MP_MAX_PLAYERS) {
        by = g_rp[attacker].ped ? g_rp[attacker].ped : g_rp[attacker].veh;
        g_last_attacker = attacker;
        g_last_attacker_weapon = weapon;
        g_last_attacker_t = now_ms();
    }
    if (orig_CPed_InflictDamage)
        orig_CPed_InflictDamage(ped, by, weapon, dmg, piece, 0);
}

/* RPC_C_DEATH payload: killer, weapon and what we carried */
void mp_death_info(void *ped, rpc_w *w)
{
    int killer = 0xFF, weapon = 0xFF;
    if (g_last_attacker >= 0 && now_ms() - g_last_attacker_t < 15000) {
        killer = g_last_attacker;
        weapon = g_last_attacker_weapon;
    }
    g_last_attacker = -1;
    rpc_u8(w, (uint8_t)killer);
    rpc_u8(w, (uint8_t)weapon);
    uint8_t n = 0;
    size_t at = w->n;
    rpc_u8(w, 0);
    for (int t = 1; t <= 11; t++) {
        uint8_t *wp = (uint8_t *)ped + OFF_PED_WEAPONS + t * WEAPON_STRIDE;
        int ammo = FLD(wp, WEAPON_OFF_AMMO, int);
        if (FLD(wp, 0, int) == t && (ammo > 0 || t == 1)) {
            rpc_u8(w, (uint8_t)t);
            rpc_u16(w, (uint16_t)(t == 1 ? 1 : ammo > 65535 ? 65535 : ammo));
            n++;
        }
    }
    if (!w->err)
        w->buf[at] = n;
}

/* ---- own car and the showroom ------------------------------------------- */
static void *g_my_car;                    /* the car the server gave us (RPC_S_SPAWN_CAR) */

static void set_heading_matrix(void *v, float deg)
{
    float h = deg * 3.14159265f / 180.f, c = cosf(h), sn = sinf(h);
    float *r = (float *)((uint8_t *)v + OFF_MAT_RIGHT);
    float *f = (float *)((uint8_t *)v + OFF_MAT_FORWARD);
    float *u = (float *)((uint8_t *)v + OFF_MAT_UP);
    r[0] = c;   r[1] = sn; r[2] = 0;
    f[0] = -sn; f[1] = c;  f[2] = 0;
    u[0] = 0;   u[1] = 0;  u[2] = 1;
}

static float ground_z(float x, float y, float z)
{
    if (z > -99.f)
        return z;
    float p[3] = {x, y, 20.f};
    G.CStreaming_LoadScene(p);
    float gz = G.CWorld_FindGroundZForCoord(x, y);
    return (gz > -50.f && gz < 300.f) ? gz : 15.f;
}

/* a mission-owned car (never removed by the population code) */
static void *make_car(int model, float x, float y, float z, float hdeg, int c1, int c2, int lock)
{
    if (model < 90 || model > 160 || !game_load_model(model))
        return NULL;
    STAGE("make_car");
    void *v = G.CVehicle_new(VEH_POOL_STRIDE);
    if (!v) {
        STAGE("game");
        return NULL;
    }
    G.CAutomobile_ctor(v, model, CREATED_BY_MISSION_VEH);
    set_heading_matrix(v, hdeg);
    float pos[3] = {x, y, ground_z(x, y, z) + 1.0f};
    ent_set_pos(v, pos);
    if (c1 < 255)
        FLD(v, OFF_VEH_COLOUR, uint8_t) = (uint8_t)c1;
    if (c2 < 255)
        FLD(v, OFF_VEH_COLOUR + 1, uint8_t) = (uint8_t)c2;
    FLD(v, OFF_VEH_DOORLOCK, int) = lock;
    ent_set_status(v, STATUS_ABANDONED);
    G.CEntity_UpdateRwFrame(v);
    G.CWorld_Add(v);
    STAGE("game");
    return v;
}

static void own_car_frame(void)
{
    car_req c;
    if (!rpcc_take_car_request(&c))
        return;
    void *me = G.FindPlayerPed();
    if (g_my_car && puppet_veh(g_my_car) && veh_kind(g_my_car) == MP_VEH_CAR &&
        remote_of_vehicle(g_my_car) < 0)
        veh_destroy(g_my_car);              /* kept (orphaned) if we sit in it */
    g_my_car = make_car(c.model, c.x, c.y, c.z, c.h, c.c1, c.c2, 1 /* unlocked */);
    mp_log("own car %d %s", c.model, g_my_car ? "created" : "FAILED");
    if (g_my_car && c.warp && me && !FLD(me, OFF_PED_INVEHICLE, uint8_t))
        warp_into(me, g_my_car, 1, STATUS_PLAYER);
}

static struct {
    int   active;
    dealer_req req;
    int   idx;
    void *veh;
    float rot, dist;
    float pos[3];
} g_dl;
static volatile int g_dl_want = -1, g_dl_zoom, g_dl_close;

static void dealer_camera(void)
{
    float dx = g_dl.req.cam[0] - g_dl.pos[0], dy = g_dl.req.cam[1] - g_dl.pos[1];
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 0.1f) {
        dx = 1;
        dy = 0;
        len = 1;
    }
    float cam[3] = {g_dl.pos[0] + dx / len * g_dl.dist, g_dl.pos[1] + dy / len * g_dl.dist,
                    g_dl.pos[2] + 0.6f + g_dl.dist * 0.25f};
    float up[3] = {0, 0, 0}, tgt[3] = {g_dl.pos[0], g_dl.pos[1], g_dl.pos[2] + 0.3f};
    G.CCamera_SetCamPositionForFixedMode(G.TheCamera, cam, up);
    G.CCamera_TakeControlNoEntity(G.TheCamera, tgt, 2 /* jump cut */, 1 /* script */);
}

static void dealer_close(void)
{
    if (g_dl.veh && puppet_veh(g_dl.veh))
        veh_destroy(g_dl.veh);
    g_dl.veh = NULL;
    if (g_dl.active) {
        G.CCamera_Restore(G.TheCamera);
        uint8_t focus = *G.CWorld_PlayerInFocus;
        G.CPlayerInfo_MakePlayerSafe(G.CWorld_Players + focus * PLAYERINFO_STRIDE, 0);
    }
    g_dl.active = 0;
}

static void dealer_frame(void)
{
    dealer_req rq;
    if (rpcc_take_dealer(&rq)) {
        dealer_close();
        if (rq.n > 0 && G.CCamera_SetCamPositionForFixedMode && G.CCamera_TakeControlNoEntity) {
            STAGE("dealer");
            g_dl.req = rq;
            g_dl.active = 1;
            g_dl.idx = -1;
            g_dl.dist = 7.f;
            g_dl.rot = rq.car[3];
            g_dl.pos[0] = rq.car[0];
            g_dl.pos[1] = rq.car[1];
            g_dl.pos[2] = ground_z(rq.car[0], rq.car[1], rq.car[2]);
            g_dl_want = 0;
            g_dl_close = 0;
            uint8_t focus = *G.CWorld_PlayerInFocus;
            G.CPlayerInfo_MakePlayerSafe(G.CWorld_Players + focus * PLAYERINFO_STRIDE, 1);
            dealer_camera();
            STAGE("game");
        }
    }
    if (!g_dl.active)
        return;
    if (g_dl_close) {
        g_dl_close = 0;
        dealer_close();
        return;
    }
    STAGE("dealer");
    int want = g_dl_want;
    if (want >= 0 && want < g_dl.req.n && want != g_dl.idx) {
        if (g_dl.veh && puppet_veh(g_dl.veh))
            veh_destroy(g_dl.veh);
        g_dl.idx = want;
        g_dl.veh = make_car(g_dl.req.model[want], g_dl.pos[0], g_dl.pos[1], g_dl.pos[2], g_dl.rot,
                            255, 255, CARLOCK_LOCKED);
    }
    int z = g_dl_zoom;
    if (z) {
        g_dl_zoom = 0;
        g_dl.dist -= z * 1.2f;
        if (g_dl.dist < 4.f)
            g_dl.dist = 4.f;
        if (g_dl.dist > 13.f)
            g_dl.dist = 13.f;
        dealer_camera();
    }
    if (g_dl.veh && puppet_veh(g_dl.veh)) {
        /* the car turns slowly on its spot */
        g_dl.rot += 0.5f;
        float p[3];
        ent_get_pos(g_dl.veh, p);
        set_heading_matrix(g_dl.veh, g_dl.rot);
        p[0] = g_dl.pos[0];
        p[1] = g_dl.pos[1];
        ent_set_pos(g_dl.veh, p);
        memset((uint8_t *)g_dl.veh + OFF_PHYS_MOVESPEED, 0, 24);
        G.CPhysical_RemoveAndAdd(g_dl.veh);
        G.CEntity_UpdateRwFrame(g_dl.veh);
    }
    STAGE("game");
}

/* ---- parked cars (from a CLEO "car parks" mod: 00A5 CREATE_CAR + 0175 heading)
 * registered as the game's own car generators: cars appear and respawn */
static const struct { int model; float x, y, z, h; } PARKED[] = {
    {111, 841.25f, -326.31f, 8.19f, 180.0f}, {109, 860.69f, -268.12f, 4.94f, 90.0f},
    {105, 1239.69f, -127.69f, 15.00f, 35.0f}, {101, 1221.50f, -134.56f, 15.00f, 335.0f},
    {94, 916.31f, -412.69f, 14.94f, 0.0f}, {111, 904.88f, -370.88f, 13.81f, 0.0f},
    {112, 1061.12f, -399.81f, 14.94f, 180.0f}, {102, 1072.50f, -412.56f, 15.31f, 90.0f},
    {109, 1040.56f, -645.25f, 14.94f, 180.0f}, {108, 1040.62f, -699.69f, 14.94f, 0.0f},
};

static void add_parked_cars(void)
{
    if (!G.CTheCarGenerators_CreateCarGenerator || !G.CTheCarGenerators_NumOfCarGenerators)
        return;
    for (size_t i = 0; i < sizeof PARKED / sizeof PARKED[0]; i++) {
        int n = *G.CTheCarGenerators_NumOfCarGenerators, dup = 0;
        if (n >= 150)
            break;
        for (int k = 0; k < n && !dup; k++) {       /* already there (loaded save) */
            const float *g = (const float *)(G.CTheCarGenerators_CarGeneratorArray + k * 0x48 + 4);
            dup = fabsf(g[0] - PARKED[i].x) < 1.f && fabsf(g[1] - PARKED[i].y) < 1.f;
        }
        if (dup)
            continue;
        int idx = G.CTheCarGenerators_CreateCarGenerator(PARKED[i].x, PARKED[i].y, PARKED[i].z,
                                                         PARKED[i].h, PARKED[i].model, -1, -1, 1, 0, 0,
                                                         0, 10000);
        if (idx >= 0)
            G.CCarGenerator_SwitchOn(G.CTheCarGenerators_CarGeneratorArray + idx * 0x48);
    }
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
    add_parked_cars();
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
        STAGE("mp_frame:veh");
        if (g_veh_sync)
            passenger_frame();
        orphans_frame();
        own_car_frame();
        dealer_frame();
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
        if (!want && r->veh) {
            veh_destroy(r->veh);
            r->veh = NULL;
        }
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
            int rdead = m->st.flags & MP_FLAG_DEAD;
            if (ps == PED_STATE_DIE || ps == PED_STATE_DEAD) {
                if (rdead)
                    continue;                /* the body lies until the player respawns */
                despawn(id);
                r->retry_at = now + 500;
                continue;
            }
            if (rdead) {
                if (!r->dead_shown) {
                    r->dead_shown = 1;
                    if (FLD(r->ped, OFF_PED_INVEHICLE, uint8_t)) {
                        despawn(id);
                        r->retry_at = now + 3000;
                    } else if (orig_CPed_InflictDamage) {
                        STAGE("mp_frame:die");
                        FLD(r->ped, OFF_PED_ARMOUR, float) = 0;
                        orig_CPed_InflictDamage(r->ped, NULL, 0, 1000.f, 0, 0);
                    }
                }
                continue;
            }
            r->dead_shown = 0;
            STAGE("mp_frame:apply");
            apply_state(r, m, now);
            if (g_veh_sync) {
                STAGE("mp_frame:vehicle");
                remote_vehicle(id, r, m, now);
            }
            if (r->ped) {
                STAGE("mp_frame:blip");
                remote_blip(r, m);
            }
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
        if (m->st.wanted > 0 && m->st.wanted <= 6) {
            /* police stars above the name (']' is the star glyph of the HUD font) */
            char stars[8];
            int n = m->st.wanted;
            memset(stars, ']', (size_t)n);
            stars[n] = 0;
            G.CFont_PushState();
            G.CFont_SetFontStyle(2);
            G.CFont_SetScale(H / 448.f * g_text_scale * 0.5f, H / 448.f * g_text_scale * 0.9f);
            font_color(rgba(255, 200, 60, 255));
            float sy = out.y - H * (m->role == MP_ROLE_OWNER ? 0.062f : 0.038f);
            draw_text(out.x, sy, stars);
            G.CFont_PopState();
        }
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

static volatile int g_resume_req;
static void (*CMenuManager_RequestFrontEndShutDown)(void *menu);

static void hook_CMenuManager_Process(void *self)
{
    orig_CMenuManager_Process(self);
    if (g_resume_req) {
        g_resume_req = 0;
        /* "Продолжить" of the PC-style pause menu (Java) */
        if (CMenuManager_RequestFrontEndShutDown && G.FrontEndMenuManager &&
            G.FrontEndMenuManager[OFF_MENU_ACTIVE])
            CMenuManager_RequestFrontEndShutDown(G.FrontEndMenuManager);
    }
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
static volatile int g_in_car;
static pthread_mutex_t g_look_mu = PTHREAD_MUTEX_INITIALIZER;
static float g_look_dx, g_look_dy;
static int g_mouse_cam_set;

static volatile float g_car_fov = 80.f;
static float g_car_pitch;                /* -1 look up .. 1 look down */
static uint64_t g_car_pitch_t;

/* In a car (GTA SA style): a swipe swings the chase camera around the car; the
 * "string" camera then drifts back behind it by itself. FOV is wider and grows
 * a little with speed. Runs before the camera is processed this frame. */
static void car_camera(void *veh)
{
    uint8_t *cam = active_cam();
    float dx, dy;
    pthread_mutex_lock(&g_look_mu);
    dx = g_look_dx;
    dy = g_look_dy;
    g_look_dx = g_look_dy = 0;
    pthread_mutex_unlock(&g_look_mu);
    float *ms = (float *)(G.CPad_NewMouseControllerState + 8);
    ms[0] = ms[1] = 0;
    if (!cam)
        return;
    int mode = FLD(cam, OFF_CCAM_MODE, int16_t);
    if (mode != CAM_MODE_STRING && mode != CAM_MODE_BEHINDCAR)
        return;
    if (dx == 0 && dy == 0)
        return;
    float c[3], *src = (float *)(cam + OFF_CCAM_SOURCE);
    ent_get_pos(veh, c);
    float ox = src[0] - c[0], oy = src[1] - c[1];
    float a = -dx * 0.006f;
    float ca = cosf(a), sa = sinf(a);
    src[0] = c[0] + ox * ca - oy * sa;
    src[1] = c[1] + ox * sa + oy * ca;
    /* vertical: applied to the final camera frame (the string camera resets its own
     * height every frame); dy > 0 = look up. Returns to level by itself. */
    g_car_pitch -= dy * 0.02f;
    if (g_car_pitch > 1.f)
        g_car_pitch = 1.f;
    if (g_car_pitch < -1.f)
        g_car_pitch = -1.f;
    g_car_pitch_t = now_ms();
}

/* ---- car view: the chase camera of the mobile port sits low and close, the car's
 * rear is cut off on wide screens. Just before the camera frame is pushed to
 * RenderWare (CCamera::Process: RwMatrixUpdate + RwFrameUpdateObjects on the
 * RwCamera's frame) it is moved back and up and pitched down a little; the
 * FOV goes through CDraw::SetFOV. */
static volatile int g_aim_hold;          /* the Java 🎯 button is held */
static int (*orig_CPad_GetTarget)(void *pad);
static volatile int g_aim_active;        /* on foot, gun in hand, 🎯 held: SA-style aiming */

/* CPad::GetTarget (via PLT): the aim button counts as the target key (aim without firing) */
static int hook_CPad_GetTarget(void *pad)
{
    /* melee only: the game's own target lock (auto-aim for fists/bat). With guns the
     * target key would switch the camera to 1st person: SA-style aiming is ours. */
    if (g_aim_hold && g_cam_modern && !FLD(pad, OFF_PAD_DISABLE_CTL, uint8_t)) {
        void *me = G.FindPlayerPed();
        if (me && FLD(me, OFF_PED_CURWEAPON, int8_t) <= 1)
            return 1;
    }
    return orig_CPad_GetTarget(pad);
}

/* CHud::Draw draws the mouse-camera crosshair when CCam::Using3rdPersonMouseCam();
 * our own (Java) crosshair replaces it, so the HUD is told "no mouse camera" */
static volatile int g_in_hud;
static int (*orig_CCam_Using3rdPersonMouseCam)(void *cam);
static int hook_CCam_Using3rdPersonMouseCam(void *cam)
{
    if (g_in_hud && g_cam_modern)
        return 0;
    return orig_CCam_Using3rdPersonMouseCam(cam);
}

static void *(*orig_RwFrameUpdateObjects)(void *frame);
static void (*orig_CDraw_SetFOV)(float fov);
static volatile int g_car_view;          /* the local player drives/rides, modern camera on */
static float g_car_speed;

static int car_view_active(void)
{
    if (!g_car_view || !G.TheCamera)
        return 0;
    uint8_t *cam = active_cam();
    if (!cam)
        return 0;
    int mode = FLD(cam, OFF_CCAM_MODE, int16_t);
    return mode == CAM_MODE_STRING || mode == CAM_MODE_BEHINDCAR;
}

static void *hook_RwFrameUpdateObjects(void *frame)
{
    if (frame && G.TheCamera && g_aim_active) {
        void *rwcam = FLD(G.TheCamera, OFF_CAMERA_RWCAMERA, void *);
        if (rwcam && FLD(rwcam, 8, void *) == frame) {
            /* over the right shoulder, closer, like GTA SA aiming */
            float *m = (float *)((uint8_t *)frame + RWFRAME_MODELLING);
            float *right = m, *up = m + 4, *pos = m + 12;
            for (int k = 0; k < 3; k++)
                pos[k] += -right[k] * 0.35f + up[k] * 0.05f;   /* 0.5.4 moved 1.1 m forward:
                                                                    it went through the player */
        }
    } else if (frame && G.TheCamera && car_view_active()) {
        void *rwcam = FLD(G.TheCamera, OFF_CAMERA_RWCAMERA, void *);
        if (rwcam && FLD(rwcam, 8, void *) == frame) {     /* RwObject.parent = the frame */
            float *m = (float *)((uint8_t *)frame + RWFRAME_MODELLING);
            float *up = m + 4, *at = m + 8, *pos = m + 12;
            /* a bit lower and looking straighter than the game's chase camera */
            if (now_ms() - g_car_pitch_t > 1500)
                g_car_pitch *= 0.96f;
            /* a couple of degrees down: the road, not the whole city. Looking up brings the
             * camera low and close to the car (bumper and asphalt), not to the sky. */
            float p = g_car_pitch;
            float back = 0.3f, lift = -0.3f, tilt = 0.035f;
            if (p > 0) {
                lift += p * 0.9f;
                tilt += p * 0.3f;
            } else {
                back += p * 1.6f;                /* closer */
                lift += p * 0.7f;                /* lower */
                tilt += p * 0.06f;               /* only slightly up */
            }
            for (int k = 0; k < 3; k++)
                pos[k] += -at[k] * back + up[k] * lift;
            /* pitch down: rotate at/up around right by `tilt` radians */
            float c = cosf(tilt), sn = sinf(tilt);
            float na[3], nu[3];
            for (int k = 0; k < 3; k++) {
                na[k] = at[k] * c - up[k] * sn;
                nu[k] = up[k] * c + at[k] * sn;
            }
            memcpy(at, na, 12);
            memcpy(up, nu, 12);
        }
    }
    return orig_RwFrameUpdateObjects(frame);
}

static void hook_CDraw_SetFOV(float fov)
{
    if (g_aim_active)
        fov = 55.f;                       /* aiming zoom, still 3rd person */
    if (car_view_active()) {
        float extra = g_car_speed * 20.f;
        fov = g_car_fov + (extra > 12.f ? 12.f : extra);
    }
    orig_CDraw_SetFOV(fov);
}

/* The game shoots along the ray through CHairMult (0.53, 0.40 of the screen). While
 * aiming it is moved to the centre, where the SA-style crosshair is; restored after. */
static void aim_mult(int on)
{
    static int saved;
    static float orig[2];
    if (!G.TheCamera)
        return;
    float *m = (float *)((uint8_t *)G.TheCamera + OFF_CAM_CHAIR_MULT);
    if (on) {
        if (!saved) {
            orig[0] = m[0];
            orig[1] = m[1];
            saved = 1;
        }
        m[0] = 0.5f;
        m[1] = 0.5f;
    } else if (saved) {
        m[0] = orig[0];
        m[1] = orig[1];
        saved = 0;
    }
}

static void hook_CPad_UpdatePads(void)
{
    orig_CPad_UpdatePads();
    if (!g_game_running || !G.CCamera_m_bUseMouse3rdPerson)
        return;
    if (!g_cam_modern) {
        g_car_view = 0;
        g_aim_active = 0;
        aim_mult(0);
        if (g_mouse_cam_set) {           /* switched off: back to the classic camera */
            *G.CCamera_m_bUseMouse3rdPerson = 0;
            g_mouse_cam_set = 0;
        }
        return;
    }
    if (G.FrontEndMenuManager && G.FrontEndMenuManager[OFF_MENU_ACTIVE]) {
        g_aim_active = 0;
        aim_mult(0);
        return;                          /* pause menu uses the pointer itself */
    }
    void *me = G.FindPlayerPed();
    void *veh = me && FLD(me, OFF_PED_INVEHICLE, uint8_t) ? FLD(me, OFF_PED_VEHICLE, void *) : NULL;
    g_car_view = veh != NULL;
    {
        int8_t slot = me ? FLD(me, OFF_PED_CURWEAPON, int8_t) : -1;
        g_aim_active = !veh && me && g_aim_hold && slot >= 2 && slot <= 11;
        aim_mult(g_aim_active);
        uint8_t *cam = g_aim_active ? active_cam() : NULL;
        if (cam) {
            /* the player turns with the camera while aiming (strafe-like) */
            const float *f = (const float *)(cam + OFF_CCAM_FRONT);
            if (f[0] != 0 || f[1] != 0) {
                float yaw = atan2f(-f[0], f[1]);
                FLD(me, OFF_PED_ROT_CUR, float) = yaw;
                FLD(me, OFF_PED_ROT_DEST, float) = yaw;
            }
        }
    }
    if (veh) {
        const float *v = (const float *)((uint8_t *)veh + OFF_PHYS_MOVESPEED);
        g_car_speed = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        car_camera(veh);
        return;
    }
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
    g_in_car = me && FLD(me, OFF_PED_INVEHICLE, uint8_t);
}

/* Where the SA-style crosshair goes, or -1. Same spot the 3rd-person aim uses:
 * TheCamera m_f3rdPersonCHairMultX/Y (Find3rdPersonCamTargetVector: ldr s1,[x21,#0x1a8]).
 * Drawn by Java: rectangles from the CHud::Draw hook did not show up on the device. */
static int crosshair_pos(void)
{
    /* only while the aim button is held with a gun (bits: 29 = shotgun ring,
     * 15..28 = x, 0..14 = y in 1/10000 of the screen) */
    if (!g_aim_active || !G.TheCamera)
        return -1;
    void *me = G.FindPlayerPed();
    if (!me)
        return -1;
    int8_t slot = FLD(me, OFF_PED_CURWEAPON, int8_t);
    /* while aiming the game's aim point (CHairMult) is the screen centre (aim_mult) */
    return (slot == 4 ? 1 << 29 : 0) | (5000 << 15) | 5000;
}

/* the 🎯 button: on foot with the modern camera, any weapon */
static int gun_in_hand(void)
{
    if (!g_ok || !g_cam_modern || !g_on_foot || !g_game_running)
        return 0;
    if (G.FrontEndMenuManager && G.FrontEndMenuManager[OFF_MENU_ACTIVE])
        return 0;
    return G.FindPlayerPed() != NULL;
}

static void hook_CHud_Draw(void)
{
    static int first = 1;
    if (first) {
        first = 0;
        mp_log("first CHud::Draw");
    }
    g_in_hud = orig_CCam_Using3rdPersonMouseCam != NULL;
    orig_CHud_Draw();
    g_in_hud = 0;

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

/* 0 = ok, 1 = invalid characters/length, 2 = forbidden word */
JNIEXPORT jint JNICALL Java_com_gta3mp_MP_nativeNickCheck(JNIEnv *env, jclass cls, jstring jn)
{
    (void)cls;
    const char *n = (*env)->GetStringUTFChars(env, jn, NULL);
    int r = !n || !mp_nick_valid(n) ? 1 : mp_nick_bad_word(n) ? 2 : 0;
    if (n)
        (*env)->ReleaseStringUTFChars(env, jn, n);
    return r;
}

/* connection outcome for the Java UI: status * 100 + deny reason */
JNIEXPORT jint JNICALL Java_com_gta3mp_MP_nativeConnState(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    return mpn_status() * 100 + mpn_deny_reason;
}

/* is there a game touch button or HUD element (weapon icon, radar...) at x, y (pixels)? */
static int (*Touchscreen_GetButtonAt)(void *ts, float x, float y);
static int (*Touchscreen_GetHUDElementAt)(void *ts, float x, float y);
static void **g_touchscreen;            /* &GTouchscreen: a Touchscreen* (HandleExit: ldr x19,[x20]; delete) */
static volatile int g_probe_buttons = 1;
JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeSetButtonProbe(JNIEnv *env, jclass cls, jint on)
{
    (void)env;
    (void)cls;
    g_probe_buttons = on;
}

JNIEXPORT jint JNICALL Java_com_gta3mp_MP_nativeGameButtonAt(JNIEnv *env, jclass cls, jfloat x, jfloat y)
{
    (void)env;
    (void)cls;
    if (!g_probe_buttons || !g_touchscreen || !Touchscreen_GetButtonAt || !g_game_running)
        return -1;                       /* unknown: Java falls back to drag-to-look */
    void *ts = *g_touchscreen;
    if (!ts)
        return -1;
    STAGE("button_probe");
    int r = Touchscreen_GetButtonAt(ts, x, y) < 32 ||
            (Touchscreen_GetHUDElementAt && Touchscreen_GetHUDElementAt(ts, x, y) < 32);
    STAGE("game");
    return r;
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
    static char ev[4200];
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
    return g_ok && g_cam_modern && g_game_running && (g_on_foot || g_in_car) && G.CCamera_m_bUseMouse3rdPerson &&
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

JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeSetCarFov(JNIEnv *env, jclass cls, jfloat fov)
{
    (void)env;
    (void)cls;
    g_car_fov = fov < 60.f ? 60.f : fov > 110.f ? 110.f : fov;
}

JNIEXPORT jint JNICALL Java_com_gta3mp_MP_nativeCrosshair(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    return crosshair_pos();
}

JNIEXPORT jint JNICALL Java_com_gta3mp_MP_nativeAimButton(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    return gun_in_hand();
}

JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeSetAim(JNIEnv *env, jclass cls, jint on)
{
    (void)env;
    (void)cls;
    g_aim_hold = on;
}

/* 1 = the game's pause menu is open over a running game (Java shows its own menu) */
JNIEXPORT jint JNICALL Java_com_gta3mp_MP_nativePauseMenu(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    return g_ok && g_game_running && G.FrontEndMenuManager && G.FrontEndMenuManager[OFF_MENU_ACTIVE] &&
           CMenuManager_RequestFrontEndShutDown;
}

JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeResume(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    g_resume_req = 1;
}

/* the local player's role from the roster (MP_ROLE_*): Java shows the admin button */
JNIEXPORT jint JNICALL Java_com_gta3mp_MP_nativeMyRole(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    int me = mpn_my_id;
    if (mpn_status() != MPN_CONNECTED || me < 0 || me >= GTA3MP_MAX_PLAYERS || !mpn_remote[me].used)
        return 0;
    return mpn_remote[me].role;
}

JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeDealerShow(JNIEnv *env, jclass cls, jint idx)
{
    (void)env;
    (void)cls;
    g_dl_want = idx;
}

JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeDealerZoom(JNIEnv *env, jclass cls, jint dir)
{
    (void)env;
    (void)cls;
    g_dl_zoom += dir;
}

JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeDealerClose(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    g_dl_close = 1;
}

JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeSetVehSync(JNIEnv *env, jclass cls, jint on)
{
    (void)env;
    (void)cls;
    g_veh_sync = on;
}

JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeSetRemoteFire(JNIEnv *env, jclass cls, jint on)
{
    (void)env;
    (void)cls;
    g_remote_fire = on;
}

/* id of the player whose car the local player can join as passenger, or -1 */
JNIEXPORT jint JNICALL Java_com_gta3mp_MP_nativePassengerPrompt(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    return mpn_status() == MPN_CONNECTED ? g_passenger_prompt : -1;
}

JNIEXPORT void JNICALL Java_com_gta3mp_MP_nativeEnterPassenger(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    g_enter_req = 1;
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
        /* damage routing: hits on remote players go to the server */
        if (got_hook("_ZN4CPed13InflictDamageEPv11eWeaponTypef14ePedPieceTypesh",
                     (void *)hook_CPed_InflictDamage, (void **)&orig_CPed_InflictDamage) != 0)
            orig_CPed_InflictDamage = G.CPed_InflictDamage;
        g_touchscreen = dlsym(g_r1, "GTouchscreen");     /* Touchscreen* */
        *(void **)&Touchscreen_GetButtonAt = dlsym(g_r1, "_ZN11Touchscreen11GetButtonAtEff");
        *(void **)&Touchscreen_GetHUDElementAt = dlsym(g_r1, "_ZN11Touchscreen15GetHUDElementAtEff");
        *(void **)&CMenuManager_RequestFrontEndShutDown =
            dlsym(g_r1, "_ZN12CMenuManager23RequestFrontEndShutDownEv");
        /* optional: the multiplayer works without them */
        if (got_hook("_ZN12CMenuManager7ProcessEv", (void *)hook_CMenuManager_Process,
                     (void **)&orig_CMenuManager_Process) != 0)
            G.FrontEndMenuManager = NULL;
        if (got_hook("_Z20RwFrameUpdateObjectsP7RwFrame", (void *)hook_RwFrameUpdateObjects,
                     (void **)&orig_RwFrameUpdateObjects) != 0 ||
            got_hook("_ZN5CDraw6SetFOVEf", (void *)hook_CDraw_SetFOV, (void **)&orig_CDraw_SetFOV) != 0)
            mp_log("car view hooks not installed");
        if (got_hook("_ZN4CCam22Using3rdPersonMouseCamEv", (void *)hook_CCam_Using3rdPersonMouseCam,
                     (void **)&orig_CCam_Using3rdPersonMouseCam) != 0)
            orig_CCam_Using3rdPersonMouseCam = NULL;
        if (got_hook("_ZN4CPad9GetTargetEv", (void *)hook_CPad_GetTarget, (void **)&orig_CPad_GetTarget) != 0)
            mp_log("aim button hook not installed");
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
