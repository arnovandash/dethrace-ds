#include "brender.h"
#include "v1db.h"
#include <stdint.h>
#include <stdio.h>

static uint32_t f3d_scene_frames = 0;
static uint32_t f3d_scene_adds = 0;
static uint32_t f3d_model_renders = 0;
static uint32_t f3d_frame_adds = 0;

static void f3d_dbg(const char* s) {
    volatile uint8_t* out = (volatile uint8_t*)0x04FFFA1C;
    while (*s) {
        *out = (uint8_t)*s++;
    }
    *out = '\n';
}

static br_error f3d_dummy_storedNew(
    struct br_geometry_v1_model* self,
    struct br_renderer* r,
    struct br_geometry_stored** psg,
    struct v11model_f* model,
    br_token type,
    br_token_value* tv) {
    (void)self;
    (void)r;
    (void)model;
    (void)type;
    (void)tv;
    if (psg) {
        *psg = NULL;
    }
    return BRE_FAIL;
}

static struct br_geometry_v1_model_dispatch f3d_dummy_format_model_dispatch = {
    ._storedNewF = (void*)f3d_dummy_storedNew,
};

static struct br_geometry_v1_model f3d_dummy_format_model = {
    .dispatch = &f3d_dummy_format_model_dispatch,
};

void BR_PUBLIC_ENTRY __wrap_BrZbBegin(br_uint_8 colour_type, br_uint_8 depth_type) {
    (void)colour_type;
    (void)depth_type;
    v1db.format_model = &f3d_dummy_format_model;
    v1db.zb_active = BR_TRUE;
    v1db.primary_order_table = NULL;
    if (v1db.default_model != NULL) {
        BrModelUpdate(v1db.default_model, BR_MODU_ALL);
    }
    f3d_dbg("DRDS|F3D|BrZbBegin hooked (no softrend)");
}

void BR_PUBLIC_ENTRY __wrap_BrZbSceneRenderBegin(
    br_actor* world,
    br_actor* camera,
    br_pixelmap* colour_buffer,
    br_pixelmap* depth_buffer) {
    (void)world;
    (void)camera;
    (void)colour_buffer;
    (void)depth_buffer;
    f3d_scene_frames++;
    f3d_frame_adds = 0;
}

void BR_PUBLIC_ENTRY __wrap_BrZbSceneRenderContinue(
    br_actor* world,
    br_actor* camera,
    br_pixelmap* colour_buffer,
    br_pixelmap* depth_buffer) {
    (void)world;
    (void)camera;
    (void)colour_buffer;
    (void)depth_buffer;
}

void BR_PUBLIC_ENTRY __wrap_BrZbSceneRenderAdd(br_actor* tree) {
    (void)tree;
    f3d_scene_adds++;
    f3d_frame_adds++;
}

void BR_PUBLIC_ENTRY __wrap_BrZbSceneRenderEnd(void) {
    if (f3d_scene_frames == 1 || (f3d_scene_frames % 60) == 0) {
        char buf[128];
        snprintf(buf, sizeof(buf), "DRDS|F3D|frame=%u frame_adds=%u total_adds=%u models=%u",
            (unsigned)f3d_scene_frames,
            (unsigned)f3d_frame_adds,
            (unsigned)f3d_scene_adds,
            (unsigned)f3d_model_renders);
        f3d_dbg(buf);
    }
}

void BR_PUBLIC_ENTRY __wrap_BrZbSceneRender(
    br_actor* world,
    br_actor* camera,
    br_pixelmap* colour_buffer,
    br_pixelmap* depth_buffer) {
    __wrap_BrZbSceneRenderBegin(world, camera, colour_buffer, depth_buffer);
    __wrap_BrZbSceneRenderEnd();
}

void BR_PUBLIC_ENTRY __wrap_BrZbModelRender(
    br_actor* actor,
    br_model* model,
    br_material* material,
    br_uint_8 style,
    int on_screen,
    int use_custom) {
    (void)actor;
    (void)model;
    (void)material;
    (void)style;
    (void)on_screen;
    (void)use_custom;
    f3d_model_renders++;
}
