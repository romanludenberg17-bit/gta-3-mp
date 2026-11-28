/*
 * Skin catalogue shared by the client (which model to load) and documented for
 * the server game mode (gamemodes/rp/skins.lua holds titles and prices for the
 * same ids - keep both in sync; tests/test_skins.py checks it).
 *
 * model >= 0: a regular ped model (streamed by index; dff name = `dff`).
 * model <  0: a special character, loaded by dff name (script names from
 *             main.scm, LOAD_SPECIAL_CHARACTER / opcode 023C).
 * Local player: the dff is loaded into the player slot (MI_PLAYER) by name.
 */
#ifndef GTA3MP_SKINS_H
#define GTA3MP_SKINS_H

typedef struct {
    const char *dff;
    int         model;
} mp_skin;

static const mp_skin MP_SKINS[] = {
    /*  0 */ {"player", -1},      /* Claude */
    /*  1 */ {"male01", 7},
    /*  2 */ {"criminal01", 24},
    /*  3 */ {"criminal02", 25},
    /*  4 */ {"taxi_d", 8},
    /*  5 */ {"pimp", 9},
    /*  6 */ {"gang01", 10},      /* Leone Mafia */
    /*  7 */ {"gang02", 11},
    /*  8 */ {"gang03", 12},      /* Triads */
    /*  9 */ {"gang04", 13},
    /* 10 */ {"gang05", 14},      /* Diablos */
    /* 11 */ {"gang06", 15},
    /* 12 */ {"gang07", 16},      /* Yakuza */
    /* 13 */ {"gang08", 17},
    /* 14 */ {"gang09", 18},      /* Yardies */
    /* 15 */ {"gang10", 19},
    /* 16 */ {"gang11", 20},      /* Colombian Cartel */
    /* 17 */ {"gang12", 21},
    /* 18 */ {"gang13", 22},      /* Hoods */
    /* 19 */ {"gang14", 23},
    /* 20 */ {"medic", 5},
    /* 21 */ {"fireman", 6},
    /* 22 */ {"cop", 1},
    /* 23 */ {"swat", 2},
    /* 24 */ {"fbi", 3},
    /* 25 */ {"army", 4},
    /* 26 */ {"dealer", -1},
    /* 27 */ {"s_guard", -1},
    /* 28 */ {"bomber", -1},
    /* 29 */ {"keeper", -1},
    /* 30 */ {"chunky", -1},
    /* 31 */ {"ojg", -1},
    /* 32 */ {"micky", -1},
    /* 33 */ {"curly", -1},
    /* 34 */ {"eight", -1},      /* 8-Ball */
    /* 35 */ {"lips", -1},
    /* 36 */ {"luigi", -1},
    /* 37 */ {"joey", -1},
    /* 38 */ {"tony", -1},
    /* 39 */ {"miguel", -1},
    /* 40 */ {"tanner", -1},
    /* 41 */ {"misty", -1},
    /* 42 */ {"ray", -1},
    /* 43 */ {"kenji", -1},
    /* 44 */ {"frankie", -1},    /* Salvatore Leone */
    /* 45 */ {"maria", -1},
    /* 46 */ {"love", -1},       /* Donald Love */
    /* 47 */ {"asuka", -1},
    /* 48 */ {"cat", -1},        /* Catalina */
};

#define MP_SKIN_COUNT ((int)(sizeof MP_SKINS / sizeof MP_SKINS[0]))
#define MP_SKIN_FALLBACK 1        /* shown when a special slot is not available */

#endif
