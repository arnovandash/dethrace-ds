#ifndef DETHRACE_TELEMETRY_H
#define DETHRACE_TELEMETRY_H

#include <stdint.h>
#include "fx32.h"

#define DETHRACE_TELEMETRY_MAGIC   0x53445244u // "DRDS" little-endian
#define DETHRACE_TELEMETRY_VERSION 3u

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t frame;
    uint32_t vblanks;
    fx32     car_x;
    fx32     car_y;
    fx32     car_z;
    uint32_t car_yaw;
    uint32_t cam_yaw;
    int32_t  cam_pitch;
    uint32_t chunks_total;
    uint32_t chunks_drawn;
    uint32_t chunks_culled;
    uint32_t polys_submitted;
    uint32_t verts_submitted;
    uint32_t gx_polys;
    uint32_t gx_verts;
    uint32_t dl_words;
    uint32_t tex_total;
    uint32_t tex_pending;
    uint32_t tex_completed;
    uint32_t tex_vram_used;
    uint32_t pal_vram_used;
    uint32_t late_uploads;
    uint32_t polys_dropped;
    uint32_t lines_late;
    uint32_t keys;
    uint32_t overruns;
    fx32     car_speed;
    uint32_t checkpoint;
    uint32_t lap;
    uint32_t grounded;
    uint32_t wall_hits;
    uint32_t wasted_count;
    uint32_t ram_hits;
} dethrace_telemetry_t;

extern volatile dethrace_telemetry_t dethrace_telemetry;

#endif // DETHRACE_TELEMETRY_H
