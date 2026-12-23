// The game's headers define KEY_A and friends, and so does libnds, so the DS platform file cannot include both.
#include "globvars.h"

int NDS_IsDriving(void) {
    return gProgram_state.racing && !gInterface_within_race_mode;
}

int NDS_IsRaceFinished(void) {
    return gRace_finished != 0;
}

#ifdef NDS_DEV_LOG // make EXTRA=-DNDS_DEV_LOG
#include <stdio.h>
extern int gCamera_mode, gCamera_has_collided, gCar_flying, gScreen_wobble_y;
extern tU32 gLast_tick_count;
void NDS_DebugLog(const char* s);
int NDS_force_race = -1; // the test script writes a race number here

void* __real_BrResAllocate(void* parent, unsigned size, unsigned char type);
void* __wrap_BrResAllocate(void* parent, unsigned size, unsigned char type) {
    if (type == 3 && size >= 6000) {
        char buf[64];
        snprintf(buf, sizeof(buf), "DRDS|PIX|%u %p", size, __builtin_return_address(0));
        NDS_DebugLog(buf);
    }
    return __real_BrResAllocate(parent, size, type);
}

#include "pedestrn.h"
extern int gNumber_of_lollipops;
void NDS_LogCamera(void) {
    if (gLast_tick_count % 8 == 0) {
        char b[64];
        snprintf(b, sizeof(b), "DRDS|PED|total=%d drawn=%d", gPed_count, gNumber_of_lollipops);
        NDS_DebugLog(b);
    }
    char buf[200];
    tCar_spec* c = &gProgram_state.current_car;
    float* cam = gCamera->t.t.mat.m[3];
    float* z = gCamera->t.t.mat.m[2];
    snprintf(buf, sizeof(buf), "DRDS|CAM|%d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d", (int)gLast_tick_count, (int)gFrame_period,
        (int)(c->pos.v[0] * 10000), (int)(c->pos.v[1] * 10000), (int)(c->pos.v[2] * 10000),
        (int)(cam[0] * 10000), (int)(cam[1] * 10000), (int)(cam[2] * 10000),
        (int)(z[0] * 10000), (int)(z[1] * 10000), (int)(z[2] * 10000),
        gCamera_mode, gCamera_has_collided, c->frame_collision_flag, gScreen_wobble_y, gCar_flying);
    NDS_DebugLog(buf);
}
#endif
