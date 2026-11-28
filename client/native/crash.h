#ifndef GTA3MP_CRASH_H
#define GTA3MP_CRASH_H

#include <stdint.h>

#ifndef GTA3MP_VERSION
#define GTA3MP_VERSION "dev"
#endif
#define GTA3MP_VERSION_STR GTA3MP_VERSION

/* last GTA3MP code stage, printed in crash reports */
extern volatile const char *g_stage;
#define STAGE(s) (g_stage = (s))

void crash_init(const char *dir);
void crash_set_dir(const char *dir);

#endif
