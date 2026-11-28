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

#define PED_STATE_DIE      0x30   /* CPed::SetDie: orr w8,wzr,#0x30 */
#define PED_STATE_DEAD     0x31   /* CPed::SetDead: mov w8,#0x31 */
#define PEDTYPE_CIVMALE    4
#define CREATED_BY_MISSION 2

/* vtable of CPed-derived classes: 20 virtual slots after the 0x10 header */
#define PED_VTBL_SLOTS        20
#define VSLOT_PROCESSCONTROL  9
#define VSLOT_SETMOVEANIM     19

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
} game_fns;

extern game_fns G;

static inline uint32_t rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24);
}

#endif
