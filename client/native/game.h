/*
 * GTA III Android v1.9 (arm64-v8a libR1.so) -- game interface.
 *
 * Functions are resolved at runtime by their (exported) mangled names with
 * dlsym, so the code survives small binary changes. Field offsets were taken
 * from the disassembly of v1.9 arm64 and are version-specific; each one is
 * annotated with the instruction it was derived from.
 */
#ifndef GTA3MP_GAME_H
#define GTA3MP_GAME_H

#include <stdint.h>
#include <string.h>

/* ---- CPlaceable / CEntity / CPhysical ------------------------------------ */
#define OFF_MAT_RIGHT      0x08   /* CMatrix at +8 (CPlaceable::SetHeading: add x0,x19,#0x8) */
#define OFF_MAT_FORWARD    0x18   /* FindPlayerHeading: ldp s0,s1,[x8,#0x18] */
#define OFF_MAT_UP         0x28
#define OFF_MAT_POS        0x38   /* FindPlayerCoors: ldp s0,s1,[x8,#0x38] */
#define OFF_ENT_RWOBJECT   0x58   /* CEntity::CreateRwObject: str x0,[x20,#0x58] */
#define OFF_ENT_FLAGS      0x64   /* 64-bit bitfield, unaligned (ldur x8,[x19,#0x64]) */
#define OFF_ENT_MODEL      0x70   /* CEntity::SetModelIndex: strh w1,[x0,#0x70] */
#define OFF_PHYS_MOVESPEED 0x9c   /* FindPlayerSpeed: add x0,x8,#0x9c */

/* ---- CPed ----------------------------------------------------------------- */
#define OFF_PED_FLAGS      0x1a0  /* bit0 bIsStanding (CPed::Teleport) */
#define OFF_PED_CREATEDBY  0x1ac  /* CPed::CanBeDeleted: ldrb w8,[x0,#0x1ac]; cmp #2 */
#define OFF_PED_STATE      0x2dc  /* CPed::IsPedInControl */
#define OFF_PED_MOVESTATE  0x2e4  /* CPed::SetMoveState: str w1,[x0,#0x2e4] */
#define OFF_PED_HEALTH     0x3a0  /* CPed::IsPedInControl / InflictDamage */
#define OFF_PED_ARMOUR     0x3a4  /* CPed::InflictDamage */
#define OFF_PED_ROT_CUR    0x3bc
#define OFF_PED_ROT_DEST   0x3c0
#define OFF_PED_VEHICLE    0x408  /* FindPlayerVehicle */
#define OFF_PED_INVEHICLE  0x410
#define OFF_PED_TYPE       0x430  /* CPed::IsPlayer */
#define OFF_PED_WEAPONS    0x480  /* CWeapon[13], stride 0x18, m_eWeaponType at +0 */
#define WEAPON_STRIDE      0x18
#define OFF_PED_CURWEAPON  0x5bc  /* int8 slot index (CPed::SetCurrentWeapon) */

#define OFF_PED_OBJECTIVE  0x1b0  /* CPed::WarpPedIntoCar: ldr w8,[x19,#0x1b0]; 0xe passenger, 0xf driver */
#define OBJ_ENTER_AS_PASSENGER 0xe
#define OBJ_ENTER_AS_DRIVER    0xf
#define OFF_PED_VEHICLE2   0x1c0  /* WarpPedIntoCar: str x20,[x19,#0x1c0] + RegisterReference */
#define OFF_PLAYER_WANTED  0x698  /* CPlayerPed::SetWantedLevel: ldr x0,[x0,#0x698] (CWanted*) */
#define OFF_WANTED_LEVEL   0x18   /* CWanted::SetWantedLevel: str w11,[x0,#0x18] */
#define WEAPON_OFF_STATE   0x04   /* CWeapon: type +0, state +4 (1 = firing), clip +8, total ammo +0xc */
#define WEAPON_OFF_AMMO    0x0c   /* CPed::SetAmmo: str w2,[x8,#0x48c] (0x480 + 0xc) */
#define WEAPONINFO_MODEL   0x4c   /* CPed::SetCurrentWeapon: ldr w22,[GetWeaponInfo(),#0x4c] */
#define PED_STATE_DRIVING  0x2c   /* WarpPedIntoCar: mov w9,#0x2c; str w9,[x19,#0x2dc] */
#define PED_STATE_DIE      0x30   /* CPed::SetDie: orr w8,wzr,#0x30 */
#define PED_STATE_DEAD     0x31   /* CPed::SetDead: mov w8,#0x31 */
#define PEDTYPE_CIVMALE    4
#define CREATED_BY_MISSION 2

/* vtable of CPed-derived classes: 20 virtual slots after the 0x10 header */
#define PED_VTBL_SLOTS        20
#define VSLOT_PROCESSCONTROL  9
#define VSLOT_SETMOVEANIM     19

/* ---- CVehicle (pool entry 0x6c0: CPools::GetVehicle: mov w10,#0x6c0) ------- */
#define VEH_POOL_STRIDE    0x6c0
#define OFF_PHYS_TURNSPEED 0xa8   /* right after m_vecMoveSpeed (+0x9c) */
#define OFF_VEH_DRIVER     0x220  /* CVehicle::RemoveDriver: str xzr,[x0,#0x220] */
#define OFF_VEH_PASSENGERS 0x228  /* WarpPedIntoCar: free seat search 0x228..0x240 */
#define VEH_MAX_PASSENGERS 4
#define OFF_VEH_CREATEDBY  0x29c  /* CVehicle::CVehicle(u8): strb w20,[x19,#0x29c] */
#define OFF_VEH_HEALTH     0x2a8  /* CVehicle::CVehicle: str 1000.0,[x19,#0x2a8] */
#define OFF_VEH_DOORLOCK   0x2d0  /* CVehicle::CanPedOpenLocks: ldr w8,[x19,#0x2d0] */
#define OFF_VEH_TYPE       0x330  /* WarpPedIntoCar: ldr w8,[x20,#0x330]; 1 = boat */
#define OFF_VEH_COLOUR     0x218  /* CAutomobile ctor: ChooseVehicleColour(x19+0x218, x19+0x219) */
#define VEH_TYPE_CAR       0
#define VEH_TYPE_BOAT      1
#define CARLOCK_LOCKED     2
#define CREATED_BY_MISSION_VEH 2
/* entity status = bits 3..7 of the byte at +0x64 (WarpPedIntoCar: orr #0x18 = PHYSICS) */
#define STATUS_PLAYER      0
#define STATUS_PHYSICS     3
#define STATUS_ABANDONED   4
#define STATUS_WRECKED     5
static inline int ent_status(void *e) { return (*((uint8_t *)e + 0x64) >> 3) & 0x1f; }
static inline void ent_set_status(void *e, int st)
{
    uint8_t *b = (uint8_t *)e + 0x64;
    *b = (uint8_t)((*b & 0x07) | (st << 3));
}

/* ---- camera (CCamera::Process: Cams at +0x1b0, stride 0x1b8, ActiveCam byte +0x82) */
#define OFF_CAMERA_CAMS    0x1b0
#define CCAM_STRIDE        0x1b8
#define OFF_CAMERA_ACTIVE  0x82
#define OFF_CCAM_MODE      0x0c   /* CCam::Process: ldrsh w8,[x19,#0xc] */
#define OFF_CCAM_FOV       0xb0   /* Process_FollowPedWithMouse: str 70.0,[x19,#0xb0] */
#define OFF_CCAM_FRONT     0x140  /* Process_Cam_On_A_String: Front, then Source, ..., Up +0x164 */
#define OFF_CCAM_SOURCE    0x14c
#define OFF_CAMERA_RWCAMERA 0x7f0  /* CCamera::SetRwCamera: str x1,[x19,#0x7f0] */
#define RWFRAME_MODELLING  0x20   /* CCamera::Process copies its matrix to [frame,#0x20..] */
#define CAM_MODE_BEHINDCAR 3      /* jump table in CCam::Process */
#define CAM_MODE_FOLLOWPED 4
#define CAM_MODE_STRING    18

/* GTA III weapon types that are not "the attacker shot/hit you" */
#define WEAPON_RAMMEDBYCAR 15
#define WEAPON_RUNOVERBYCAR 16
#define WEAPON_EXPLOSION   17

#define FLD(p, off, T) (*(T *)((uint8_t *)(p) + (off)))

static inline void ent_get_pos(void *e, float out[3])
{
    memcpy(out, (uint8_t *)e + OFF_MAT_POS, 12);
}

static inline void ent_set_pos(void *e, const float in[3])
{
    memcpy((uint8_t *)e + OFF_MAT_POS, in, 12);
}

typedef struct { float x, y, z; } RwV3d;

/* ---- function table (filled by game_resolve) -------------------------- */
typedef struct {
    void  *(*FindPlayerPed)(void);
    void   (*CGame_Process)(void);
    void   (*CHud_Draw)(void);
    void  *(*CPed_new)(unsigned long);
    void   (*CCivilianPed_ctor)(void *self, int pedType, unsigned modelId);
    void   (*CWorld_Add)(void *ent);
    void   (*CWorld_Remove)(void *ent);
    void   (*CPopulation_RemovePed)(void *ped);
    void   (*CStreaming_RequestModel)(int id, int flags);
    void   (*CStreaming_LoadAllRequestedModels)(int onlyPriority);
    void   (*CPed_ProcessControl)(void *self);
    void   (*CPed_SetMoveState)(void *self, int state);
    void   (*CPed_SetIdle)(void *self);
    void   (*CPed_Teleport)(void *self, float x, float y, float z);
    void   (*CPlaceable_SetHeading)(void *self, float h);
    void   (*CPhysical_RemoveAndAdd)(void *self);
    void   (*CEntity_UpdateRwFrame)(void *self);
    void   (*CFont_SetScale)(float x, float y);
    /* CRGBA has a non-trivial copy constructor, so although the mangled name says
     * "by value", the Itanium ABI passes it by invisible reference:
     * CFont::SetColor: ldrb w9,[x0]  (0.1.0-0.1.4 passed the value -> SIGSEGV) */
    void   (*CFont_SetColor)(const uint32_t *rgba);
    void   (*CFont_SetDropColor)(const uint32_t *rgba);
    void   (*CFont_SetDropShadowPosition)(short);
    void   (*CFont_SetFontStyle)(short);
    void   (*CFont_PrintString)(float x, float y, uint16_t *s);
    void   (*CFont_SetPropOn)(void);
    void   (*CFont_SetCentreOn)(void);
    void   (*CFont_SetCentreOff)(void);
    void   (*CFont_SetCentreSize)(float);
    void   (*CFont_SetJustifyOn)(void);
    void   (*CFont_SetJustifyOff)(void);
    void   (*CFont_SetRightJustifyOff)(void);
    void   (*CFont_SetBackgroundOff)(void);
    void   (*CFont_SetWrapx)(float);
    void   (*CFont_PushState)(void);
    void   (*CFont_PopState)(void);
    _Bool  (*CSprite_CalcScreenCoors)(const RwV3d *in, RwV3d *out, float *w, float *h, _Bool farclip);
    void   (*AsciiToUnicode)(const char *, uint16_t *);
    int    (*OS_ScreenGetWidth)(void);
    int    (*OS_ScreenGetHeight)(void);
    void  **vtbl_CCivilianPed;   /* _ZTV12CCivilianPed (points at offset-to-top) */

    /* ---- vehicles / combat (0.5.0) ---- */
    void  *(*CVehicle_new)(unsigned long);
    void   (*CCamera_SetCamPositionForFixedMode)(void *cam, const float *pos, const float *up);
    void   (*CCamera_TakeControlNoEntity)(void *cam, const float *target, short sw, int who);
    int    (*CRadar_SetEntityBlip)(int type, int handle, unsigned color, int display);
    void   (*CRadar_ChangeBlipColour)(int blip, unsigned color);
    int    (*CPools_GetPedRef)(void *ped);
    void   (*CAutomobile_ctor)(void *self, int model, uint8_t createdBy);
    void   (*CBoat_ctor)(void *self, int model, uint8_t createdBy);
    void   (*CAutomobile_BlowUpCar)(void *self, void *culprit);
    void   (*CBoat_BlowUpCar)(void *self, void *culprit);
    void   (*CPed_WarpPedIntoCar)(void *ped, void *veh);
    void   (*CEntity_PruneReferences)(void *ent);
    int    (*CPed_GiveWeapon)(void *ped, int type, unsigned ammo);
    void   (*CPed_SetCurrentWeapon)(void *ped, int slot);
    void   (*CPed_ClearWeapons)(void *ped);
    uint8_t *(*CWeaponInfo_GetWeaponInfo)(int type);
    uint8_t (*CWeapon_Fire)(void *weapon, void *shooter, float *target);
    uint8_t (*CPed_InflictDamage)(void *ped, void *by, int weapon, float dmg, int piece, uint8_t dir);
    int    (*CTheCarGenerators_CreateCarGenerator)(float x, float y, float z, float angle, int model,
                                                   short c1, short c2, uint8_t force, uint8_t alarm,
                                                   uint8_t lock, uint16_t minDelay, uint16_t maxDelay);
    uint8_t *CTheCarGenerators_CarGeneratorArray;   /* stride 0x48 */
    int     *CTheCarGenerators_NumOfCarGenerators;
    void   (*CCarGenerator_SwitchOn)(void *gen);
    void   **vtbl_CAutomobile;
    void   **vtbl_CBoat;
    void   **CPools_ms_pVehiclePool;

    /* ---- autostart + modern camera ---- */
    void   (*CMenuManager_DoSettingsBeforeStartingAGame)(void *menu);
    uint8_t *FrontEndMenuManager;              /* CMenuManager */
    uint8_t *CCamera_m_bUseMouse3rdPerson;
    uint8_t *CPad_NewMouseControllerState;     /* CMouseControllerState: 7 bools, x +8, y +0xc */

    /* ---- free-roam mode (see freeroam_takeover in main.c) ---- */
    void   (*CTheScripts_Process)(void);
    void   (*CCutsceneMgr_DeleteCutsceneData)(void);
    void   (*CPlayerInfo_MakePlayerSafe)(void *info, _Bool safe);
    void  *(*CPad_GetPad)(int);
    void   (*CRestart_AddHospitalRestartPoint)(const float *pos, float heading);
    void   (*CRestart_AddPoliceRestartPoint)(const float *pos, float heading);
    void   (*CStreaming_LoadScene)(const float *pos);           /* CVector const& */
    float  (*CWorld_FindGroundZForCoord)(float x, float y);
    void   (*CCamera_SetWideScreenOff)(void *cam);
    void   (*CCamera_Restore)(void *cam);
    void   (*CCamera_SetBehindPlayer)(void *cam);               /* ..._CamOnAString */
    void   (*CCamera_SetFadeColour)(void *cam, uint8_t r, uint8_t g, uint8_t b);
    void   (*CCamera_Fade)(void *cam, float seconds, short direction); /* 1 = fade in */
    void   (*CClock_SetGameClock)(uint8_t h, uint8_t m);
    void   (*CPlayerPed_SetWantedLevel)(void *ped, int level);
    void   *TheCamera;
    uint8_t *CCutsceneMgr_ms_running;
    uint8_t *CHud_m_Wants_To_Draw_Hud;
    uint16_t *CRestart_NumberOfHospitalRestarts;
    uint16_t *CRestart_NumberOfPoliceRestarts;
    float   *CRestart_HospitalRestartPoints;   /* CVector[8] (12 bytes each) */
    float   *CRestart_PoliceRestartPoints;
    uint8_t *CWorld_Players;                   /* CPlayerInfo[4], stride 0x178 */
    uint8_t *CWorld_PlayerInFocus;

    /* ---- server RPCs (rpc_client.c) ---- */
    int    (*CRadar_SetCoordBlip)(int type, float x, float y, float z, uint32_t color, int display);
    void   (*CRadar_ClearBlip)(int handle);
    void   (*CRadar_SetBlipSprite)(int handle, int sprite);
    void   (*CRestart_OverrideNextRestart)(const float *pos, float heading);
    /* id, type (4 = cylinder, as CRadar::Draw3dMarkers uses for contact points), CVector&,
     * size, r, g, b, a, pulse period, pulse fraction, rotate rate */
    void   (*C3dMarkers_PlaceMarkerSet)(uint32_t id, uint16_t type, float *pos, float size,
                                        uint8_t r, uint8_t g, uint8_t b, uint8_t a,
                                        uint16_t pulse_period, float pulse_fraction, short rotate);
    void   (*CSprite2d_DrawRect)(const float *rect, const uint32_t *rgba);  /* CRect const&, CRGBA const& */
    /* skins: loads a dff by name into model slot `mi` (removes the old model first) */
    void   (*CStreaming_RequestSpecialModel)(int mi, const char *name, int flags);
    uint8_t *CStreaming_ms_aInfoForModel;       /* CStreamingInfo[], stride 0x20 */
    /* RequestSpecialModel only knows dffs of the "extra objects" directory (special
     * characters); regular peds are not there and an unknown name crashed CdStreamRead */
    _Bool  (*CDirectory_FindItem)(void *dir, const char *name, uint32_t *pos, uint32_t *size);
    void  **CStreaming_ms_pExtraObjectsDir;
} game_fns;

#define VSLOT_SETMODELINDEX   4
#define VSLOT_DELETERWOBJECT  7
#define MI_PLAYER             0
#define MI_SPECIAL01          26   /* 26..29: special character slots */
#define STREAMINFO_STRIDE     0x20 /* CStreaming::HasSpecialCharLoaded: add x8,x9,x8,lsl #5 */
#define STREAMINFO_LOADSTATE  0x10 /* ... ldrb w8,[x8,#0x350] = (26*0x20) + 0x10; 1 = loaded */
#define STREAMFLAGS_KEEP      3    /* DONT_REMOVE | SCRIPTOWNED */

static inline int special_dff_exists(const char *name)
{
    extern game_fns G;
    uint32_t pos, size;
    void *dir = *G.CStreaming_ms_pExtraObjectsDir;
    return dir && G.CDirectory_FindItem(dir, name, &pos, &size);
}

static inline int model_loaded(int mi)
{
    extern game_fns G;
    return G.CStreaming_ms_aInfoForModel[mi * STREAMINFO_STRIDE + STREAMINFO_LOADSTATE] == 1;
}

static inline int game_load_model(int mi)
{
    extern game_fns G;
    if (mi <= 0)
        return 0;
    if (!model_loaded(mi)) {
        G.CStreaming_RequestModel(mi, STREAMFLAGS_KEEP);
        G.CStreaming_LoadAllRequestedModels(0);
    }
    return model_loaded(mi);
}

/* give a weapon with its model streamed in first (a missing model crashes on
 * SetCurrentWeapon); returns 0 if the model would not load */
static inline int game_give_weapon(void *ped, int type, unsigned ammo, int select)
{
    extern game_fns G;
    if (type <= 0 || type > 12)
        return 0;
    uint8_t *wi = G.CWeaponInfo_GetWeaponInfo(type);
    int mi = wi ? *(int *)(wi + WEAPONINFO_MODEL) : -1;
    if (mi > 0 && !game_load_model(mi))
        return 0;
    G.CPed_GiveWeapon(ped, type, ammo);
    if (select)
        G.CPed_SetCurrentWeapon(ped, type);      /* slot index == weapon type in GTA III */
    return 1;
}

#define MARKERTYPE_CYLINDER 4
/* CRect memory order (CRect::CRect(l,t,r,b): stp s0,s3,[x0]; stp s2,s1,[x0,#8]) */
#define RECT(l, t, r, b) {(l), (b), (r), (t)}

/* CMenuManager::DoSettingsBeforeStartingAGame: strb w10(1),[x9,#0x118] (m_bWantToRestart),
 * strb wzr,[x9,#0x115] (m_bMenuActive) */
#define OFF_MENU_ACTIVE     0x115
/* CCam::Process_FollowPedWithMouse: ldr s3,[TheCamera,#0x1a0]; ldr s6,[TheCamera,#0x1a4]
 * (m_fMouseAccelHorzntl, m_fMouseAccelVertical) */
#define OFF_CAM_MOUSE_ACCEL 0x1a0
#define OFF_CAM_CHAIR_MULT  0x1a8  /* m_f3rdPersonCHairMultX/Y: Find3rdPersonCamTargetVector */

#define OFF_PI_MONEY        0xd0   /* CPlayerInfo::Process: str w9,[x19,#0xd0] */
#define OFF_PI_MONEY_SHOWN  0xd4   /* CHud::Draw prints [+0xd4] with "$%08d" */
#define BLIP_COORD          4      /* eBlipType */
#define BLIP_DISPLAY_BOTH   3      /* radar blip + 3D marker */
#define BLIP_DISPLAY_BLIP_ONLY 2
#define BLIP_CHAR           2      /* eBlipType: entity blip on a ped */

#define PLAYERINFO_STRIDE   0x178  /* FindPlayerPed: mov w9,#0x178 */
#define OFF_PAD_DISABLE_CTL 0xdf   /* CPlayerInfo::MakePlayerSafe: ldrb w8,[x0,#0xdf] on CPad::GetPad(0) */
#define MAX_RESTARTS        8      /* HospitalRestartPoints..PoliceRestartPoints = 0x80 = 8*(12+4) */

/* Portland restart points, from the game's own main.scm (opcodes 016C/016D) */
#define SPAWN_HOSPITAL_X  1144.25f
#define SPAWN_HOSPITAL_Y  -596.875f
#define SPAWN_HOSPITAL_Z  13.875f
#define SPAWN_HOSPITAL_H  90.0f
#define SPAWN_POLICE_X    1143.875f
#define SPAWN_POLICE_Y    -675.1875f      /* z = -100 in main.scm: find ground */
#define SPAWN_POLICE_H    90.0f

extern game_fns G;

static inline uint32_t rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24);
}

#endif
