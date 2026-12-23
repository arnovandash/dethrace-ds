#include "brender.h"
#include "formats.h"
#include "v1db.h"
#include "globvars.h"
#include "graphics.h"
#include "fx32.h"
#include "f3d_types.h"
#include "f3d_backend.h"
#include "nds_gx_regs.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern const uint16_t* NDS_GetPaletteBGR555(void);
extern void NDS_LogFreeMemory(void);
extern int gRendering_mirror;
extern br_actor* g2d_camera;
#define F3D_RGB15(r, g, b) ((uint16_t)(((r) & 31) | (((g) & 31) << 5) | (((b) & 31) << 10)))

#define GXCMD_NORMAL   0x21
#define GXCMD_TEXCOORD 0x22
#define GXCMD_END_VTXS 0x41

#define F3D_MAX_TEX_CACHE 96
#define F3D_MAX_TEX_DIM   64
#define F3D_MAX_DRAWS 192
#define F3D_ITCM __attribute__((section(".itcm.text"), noinline, long_call))

// Models found by the actor walk, drawn nearest first when the scene ends.
typedef struct {
    struct v11model* model;
    br_material* material;
    br_pixelmap* map; // pedestrians share one material and swap its picture, so it is kept from when they were added
    bool mirror;
    bool plane_test;
    br_matrix34 world;
    int32_t depth; // nearest point to the camera, 20.12
} f3d_draw_item;

static f3d_draw_item f3d_draws[F3D_MAX_DRAWS];
static uint16_t f3d_order[F3D_MAX_DRAWS];
static int f3d_draw_count = 0;
static uint32_t f3d_draws_lost = 0;
// Triangles sent, including those the hardware hides. Follows what it kept in the last picture.
static uint32_t f3d_tri_budget = 2500;

typedef struct {
    br_pixelmap* pm;
    int slot;
    uint16_t w;
    uint16_t h;
} f3d_tex_entry;

static f3d_tex_entry f3d_tex_cache[F3D_MAX_TEX_CACHE];
static int f3d_tex_cache_count = 0;
static int f3d_tex_flush = 0;           // video memory was full: start again with only what is in view
static uint32_t f3d_tex_flush_frame = 0;
int NDS_loading_track = 0;
static uint8_t f3d_tex_resample[F3D_MAX_TEX_DIM * F3D_MAX_TEX_DIM];

static int f3d_in_scene = 0;
static uint32_t f3d_scene_frames = 0;
static uint32_t f3d_frame_actors = 0;
static uint32_t f3d_frame_tris = 0;
// Timer 3 runs freely at 33.5 MHz / 1024: 30.6 us a tick, wraps after 2 s.
// Hardware timer 3. Timer 2 belongs to the music (nds_audio.c).
#define F3D_TICKS() (*(volatile uint16_t*)0x0400010C)
static uint32_t f3d_draw_ticks = 0;
static uint32_t f3d_all_ticks = 0;
static uint16_t f3d_begin_tick = 0;
static float f3d_cam_yon = 120.0f;
// Half the width and height of the view at distance 1, and how far a sphere of radius 1 reaches past its edge.
static float f3d_tan_x, f3d_tan_y, f3d_edge_x, f3d_edge_y;
static br_matrix34 f3d_view_mat;

static void f3d_dbg(const char* s) {
    volatile uint8_t* out = (volatile uint8_t*)0x04FFFA1C;
    while (*s) {
        *out = (uint8_t)*s++;
    }
    *out = '\n';
}

static inline fx32 float_to_fx(float v) {
    float scaled = v * 4096.0f;
    if (scaled > 2147483000.0f) return 2147483000;
    if (scaled < -2147483000.0f) return -2147483000;
    return (fx32)scaled;
}

// The DS has no floating point hardware. A float times a power of two is only a shift.
static inline int32_t float_bits_to_fixed(uint32_t bits, int shift) {
    int e = (int)((bits >> 23) & 0xFF);
    if (e == 0) {
        return 0;
    }
    int32_t m = (int32_t)((bits & 0x7FFFFF) | 0x800000);
    int s = 150 - shift - e;
    if (s >= 24) {
        return 0;
    }
    if (s >= 0) {
        m >>= s;
    } else if (s >= -7) {
        m <<= -s;
    } else {
        m = 0x7FFFFFFF;
    }
    return (bits >> 31) ? -m : m;
}

static inline uint32_t float_bits(const br_scalar* v) {
    union { float f; uint32_t u; } x = { .f = *v };
    return x.u;
}

#define TO_FIXED(v, shift) float_bits_to_fixed(float_bits(&(v)), (shift))

static inline int32_t clamp_s(int32_t v, int32_t lo, int32_t hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

static int pot_size_code(uint16_t dim) {
    switch (dim) {
    case 8: return 0;
    case 16: return 1;
    case 32: return 2;
    case 64: return 3;
    default: return 2;
    }
}

static uint16_t clamp_pot_dim(int dim) {
    if (dim <= 8) return 8;
    if (dim <= 16) return 16;
    if (dim <= 32) return 32;
    return 64;
}

// Textures are drawn at 64x64 at most, so larger track textures (64 KB each) only waste main memory.
void NDS_ShrinkTexture(br_pixelmap* pm) {
    extern void NDS_AudioService(void);
    NDS_AudioService();
    if (pm->type != BR_PMT_INDEX_8 || pm->pixels == NULL || (pm->width <= F3D_MAX_TEX_DIM && pm->height <= F3D_MAX_TEX_DIM)) {
        return;
    }
    int w = clamp_pot_dim(pm->width), h = clamp_pot_dim(pm->height);
    uint8_t* small = BrResAllocate(pm, w * h, BR_MEMORY_PIXELS);
    if (small == NULL) {
        return;
    }
    const uint8_t* old = (const uint8_t*)pm->pixels;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            small[y * w + x] = old[(y * pm->height / h) * pm->row_bytes + x * pm->width / w];
        }
    }
    BrResFree(pm->pixels);
    pm->pixels = small;
    pm->width = w;
    pm->height = h;
    pm->row_bytes = w;
}

static int f3d_get_or_upload_texture(br_pixelmap* pm, uint16_t* out_w, uint16_t* out_h) {
    if (pm == NULL || pm->pixels == NULL || pm->type != BR_PMT_INDEX_8) {
        *out_w = 16;
        *out_h = 16;
        return -1;
    }
    for (int i = 0; i < f3d_tex_cache_count; i++) {
        if (f3d_tex_cache[i].pm == pm) {
            *out_w = f3d_tex_cache[i].w;
            *out_h = f3d_tex_cache[i].h;
            return f3d_tex_cache[i].slot;
        }
    }
    if (f3d_tex_cache_count >= F3D_MAX_TEX_CACHE) {
        f3d_tex_flush = 1;
        *out_w = 16;
        *out_h = 16;
        return -1;
    }

    uint16_t dw = clamp_pot_dim(pm->width);
    uint16_t dh = clamp_pot_dim(pm->height);
    const uint8_t* texels;
    if (pm->width == dw && pm->height == dh && pm->row_bytes == dw) {
        texels = (const uint8_t*)pm->pixels;
    } else {
        const uint8_t* src = (const uint8_t*)pm->pixels;
        uint8_t* dst = f3d_tex_resample;
        int sw = pm->width;
        int sh = pm->height;
        int row_bytes = pm->row_bytes;
        for (uint16_t y = 0; y < dh; y++) {
            int sy = (int)((y * (uint32_t)sh) / dh);
            const uint8_t* srow = src + sy * row_bytes;
            for (uint16_t x = 0; x < dw; x++) {
                int sx = (int)((x * (uint32_t)sw) / dw);
                *dst++ = srow[sx];
            }
        }
        texels = f3d_tex_resample;
    }

    f3d_raw_texture desc = {
        .texels = texels,
        .idx = NULL,
        .palette = NDS_GetPaletteBGR555(),
        .tex_bytes = (uint32_t)dw * (uint32_t)dh,
        .pal_colors = 256,
        .width = dw,
        .height = dh,
        .format = 4, // TEX_FMT_PAL256
        .flags = 0x07, // REPEAT_S | REPEAT_T | palette entry 0 is see-through, as in the original
    };
    int slot = f3d_backend_load_texture_raw(&desc);
    if (slot < 0) { // not remembered, so it is tried again after the flush
        f3d_tex_flush = 1;
        *out_w = dw;
        *out_h = dh;
        return -1;
    }
    f3d_tex_cache[f3d_tex_cache_count++] = (f3d_tex_entry){
        .pm = pm,
        .slot = slot,
        .w = dw,
        .h = dh,
    };
    *out_w = dw;
    *out_h = dh;
    return slot;
}

// The pixelmaps of a track are gone after the race.
void NDS_ForgetTextures(void) {
    f3d_backend_clear_textures();
    f3d_tex_cache_count = 0;
    f3d_tex_flush = 0;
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
    f3d_backend_clear_textures();
    f3d_tex_cache_count = 0;
    v1db.format_model = &f3d_dummy_format_model;
    v1db.zb_active = BR_TRUE;
    v1db.primary_order_table = NULL;
    if (v1db.default_model != NULL) {
        BrModelUpdate(v1db.default_model, BR_MODU_ALL);
    }
    f3d_dbg("DRDS|F3D|BrZbBegin wired to Frietje3D GX");
}

void BR_PUBLIC_ENTRY __wrap_BrZbSceneRenderBegin(
    br_actor* world,
    br_actor* camera,
    br_pixelmap* colour_buffer,
    br_pixelmap* depth_buffer) {
    (void)world;
    (void)depth_buffer;

    if (gRendering_mirror || camera == NULL || camera == g2d_camera || camera->type_data == NULL) {
        f3d_in_scene = 0;
        return;
    }

    if (colour_buffer != NULL && colour_buffer->pixels != NULL) {
        BrPixelmapFill(colour_buffer, 0);
    }

    br_camera* cam = (br_camera*)camera->type_data;
    float fovy_rad = ((float)cam->field_of_view) * (3.14159265f / 32768.0f);
    if (fovy_rad < 0.2f || fovy_rad > 2.8f) {
        fovy_rad = 1.0472f; // ~60 deg fallback
    }
    float aspect = (cam->aspect > 0.1f) ? cam->aspect : (256.0f / 192.0f);
    float z_near = (cam->hither_z > 0.1f) ? cam->hither_z : 0.1f;
    float z_far = (cam->yon_z > z_near + 1.0f && cam->yon_z < 250.0f) ? cam->yon_z : 120.0f;
    if (z_far > 55.0f) {
        z_far = 55.0f;
    }
    f3d_cam_yon = z_far;

    float f = 1.0f / tanf(fovy_rad * 0.5f);
    f3d_tan_y = 1.0f / f;
    f3d_tan_x = aspect / f;
    f3d_edge_x = sqrtf(1.0f + f3d_tan_x * f3d_tan_x);
    f3d_edge_y = sqrtf(1.0f + f3d_tan_y * f3d_tan_y);
    float depth = z_near - z_far;

    fx32 proj[16] = { 0 };
    proj[0] = float_to_fx(f / aspect);
    proj[5] = float_to_fx(f);
    proj[10] = float_to_fx((z_far + z_near) / depth);
    proj[11] = -FX_ONE;
    proj[14] = float_to_fx((2.0f * z_far * z_near) / depth);

    // gCamera_to_world is row-major cam->world; view = inverse(gCamera_to_world)
    const br_matrix34* cw = &gCamera_to_world;
    float ex = cw->m[3][0];
    float ey = cw->m[3][1];
    float ez = cw->m[3][2];

    f3d_view_mat.m[0][0] = cw->m[0][0]; f3d_view_mat.m[0][1] = cw->m[1][0]; f3d_view_mat.m[0][2] = cw->m[2][0];
    f3d_view_mat.m[1][0] = cw->m[0][1]; f3d_view_mat.m[1][1] = cw->m[1][1]; f3d_view_mat.m[1][2] = cw->m[2][1];
    f3d_view_mat.m[2][0] = cw->m[0][2]; f3d_view_mat.m[2][1] = cw->m[1][2]; f3d_view_mat.m[2][2] = cw->m[2][2];
    f3d_view_mat.m[3][0] = -(cw->m[0][0] * ex + cw->m[0][1] * ey + cw->m[0][2] * ez);
    f3d_view_mat.m[3][1] = -(cw->m[1][0] * ex + cw->m[1][1] * ey + cw->m[1][2] * ez);
    f3d_view_mat.m[3][2] = -(cw->m[2][0] * ex + cw->m[2][1] * ey + cw->m[2][2] * ez);

    fx32 view[12] = {
        float_to_fx(f3d_view_mat.m[0][0]), float_to_fx(f3d_view_mat.m[0][1]), float_to_fx(f3d_view_mat.m[0][2]),
        float_to_fx(f3d_view_mat.m[1][0]), float_to_fx(f3d_view_mat.m[1][1]), float_to_fx(f3d_view_mat.m[1][2]),
        float_to_fx(f3d_view_mat.m[2][0]), float_to_fx(f3d_view_mat.m[2][1]), float_to_fx(f3d_view_mat.m[2][2]),
        float_to_fx(f3d_view_mat.m[3][0]), float_to_fx(f3d_view_mat.m[3][1]), float_to_fx(f3d_view_mat.m[3][2]),
    };

    // At most every 30 pictures, in case one view alone does not fit.
    if (f3d_tex_flush && f3d_scene_frames - f3d_tex_flush_frame >= 30) {
        f3d_tex_flush_frame = f3d_scene_frames;
        NDS_ForgetTextures();
    }
    f3d_backend_begin_frame(proj, view);
    f3d_backend_set_light((f3d_vec3){ FX(0.4f), FX(-0.8f), FX(-0.4f) }, F3D_RGB15(31, 31, 29));

    if (f3d_scene_frames == 0) {
        *(volatile uint16_t*)0x0400010E = 0x83;
    }
    uint16_t now = F3D_TICKS();
    if (f3d_scene_frames != 0) {
        f3d_all_ticks += (uint16_t)(now - f3d_begin_tick);
    }
    f3d_begin_tick = now;
    f3d_in_scene = 1;
    f3d_scene_frames++;
    f3d_frame_actors = 0;
    f3d_frame_tris = 0;
    f3d_draw_count = 0;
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

static void f3d_collect_model(br_actor* actor, const br_matrix34* world_mat) {
    br_model* model = actor->model;
    if (model == NULL || model->prepared == NULL) {
        return;
    }
    struct v11model* v11m = (struct v11model*)model->prepared;
    if (v11m->ngroups == 0) {
        return;
    }

    // Quick camera-space sphere cull
    br_vector3 world_ctr;
    BrMatrix34ApplyP(&world_ctr, &v11m->centre, (br_matrix34*)world_mat);
    br_vector3 cam_ctr;
    BrMatrix34ApplyP(&cam_ctr, &world_ctr, &f3d_view_mat);
    float r = v11m->centred_radius;
    float scale2 = 1.0f;
    for (int i = 0; i < 3; i++) {
        const br_scalar* m = world_mat->m[i];
        float s2 = m[0] * m[0] + m[1] * m[1] + m[2] * m[2];
        scale2 = s2 > scale2 ? s2 : scale2;
    }
    if (scale2 > 1.01f) {
        r *= sqrtf(scale2);
    }
    float neg_z = -cam_ctr.v[2];
    if (neg_z + r < 0.05f || neg_z - r > f3d_cam_yon) {
        return;
    }
    if (fabsf(cam_ctr.v[0]) - r * f3d_edge_x > neg_z * f3d_tan_x || fabsf(cam_ctr.v[1]) - r * f3d_edge_y > neg_z * f3d_tan_y) {
        return;
    }
    if (f3d_draw_count >= F3D_MAX_DRAWS) {
        f3d_draws_lost++;
        return;
    }
    f3d_draw_item* d = &f3d_draws[f3d_draw_count];
    d->model = v11m;
    d->material = actor->material;
    d->map = actor->material != NULL ? actor->material->colour_map : NULL;
    d->mirror = actor->material != NULL && actor->material->map_transform.m[0][0] < 0.0f;
    const br_scalar(*w)[3] = world_mat->m;
    d->plane_test = w[0][0] * (w[1][1] * w[2][2] - w[1][2] * w[2][1]) - w[0][1] * (w[1][0] * w[2][2] - w[1][2] * w[2][0])
            + w[0][2] * (w[1][0] * w[2][1] - w[1][1] * w[2][0]) > 0.0f;
    d->world = *world_mat;
    d->depth = float_to_fx(neg_z - r);
    f3d_order[f3d_draw_count] = (uint16_t)f3d_draw_count;
    f3d_draw_count++;
}

// Largest exponent in the model: coordinates stay below 2^(result - 126).
F3D_ITCM static int f3d_model_exponent(const struct v11model* v11m) {
    uint32_t max = 0;
    for (int g = 0; g < v11m->ngroups; g++) {
        const uint32_t* v = (const uint32_t*)v11m->groups[g].position;
        const uint32_t* end = v + v11m->groups[g].nvertices * 3;
        while (v < end) {
            uint32_t a = *v++ & 0x7FFFFFFF;
            if (a > max) {
                max = a;
            }
        }
    }
    return (int)(max >> 23);
}

// eye: camera in model space, 20.12, or NULL to send faces that point away too. Returns the triangles sent.
F3D_ITCM static int f3d_send_group(const struct v11group* grp, int vtx_shift, int nrm_shift, int s_shift, int t_shift, bool textured, bool lit, bool mirror, const int32_t* eye) {
    int sent = 0;
    for (int f = 0; f < grp->nfaces; f++) {
        if (eye != NULL) {
            const br_scalar* e = grp->eqn[f].v;
            int64_t side = (int64_t)TO_FIXED(e[0], 12) * eye[0] + (int64_t)TO_FIXED(e[1], 12) * eye[1] + (int64_t)TO_FIXED(e[2], 12) * eye[2]
                - ((int64_t)TO_FIXED(e[3], 12) << 12);
            if (side < -(1 << 16)) { // a little slack for rounding; the hardware removes the rest
                continue;
            }
        }
        sent++;
        if (lit && grp->normal == NULL) {
            const br_scalar* n = grp->eqn[f].v;
            int32_t nx = clamp_s(TO_FIXED(n[0], nrm_shift), -512, 511);
            int32_t ny = clamp_s(TO_FIXED(n[1], nrm_shift), -512, 511);
            int32_t nz = clamp_s(TO_FIXED(n[2], nrm_shift), -512, 511);
            GX_CMD(GXCMD_NORMAL) = ((uint32_t)(nz & 0x3FF) << 20) | ((uint32_t)(ny & 0x3FF) << 10) | (uint32_t)(nx & 0x3FF);
        }
        const uint16_t* idx = grp->vertex_numbers[f].v;
        int32_t s[3], t[3], bs = 0, bt = 0;
        if (textured) {
            for (int k = 0; k < 3; k++) {
                s[k] = TO_FIXED(grp->map[idx[k]].v[0], s_shift);
                t[k] = TO_FIXED(grp->map[idx[k]].v[1], t_shift);
                if (mirror) {
                    s[k] = -s[k];
                }
            }
            // Whole repeats off, so the 12.4 range is not exceeded
            bs = s[0] < s[1] ? s[0] : s[1];
            bs = ((s[2] < bs ? s[2] : bs) >> s_shift) << s_shift;
            bt = t[0] < t[1] ? t[0] : t[1];
            bt = ((t[2] < bt ? t[2] : bt) >> t_shift) << t_shift;
        }
        for (int k = 0; k < 3; k++) {
            int vi = idx[k];
            if (textured) {
                int32_t ss = clamp_s(s[k] - bs, -32768, 32767), tt = clamp_s(t[k] - bt, -32768, 32767);
                GX_CMD(GXCMD_TEXCOORD) = ((uint32_t)tt << 16) | ((uint32_t)ss & 0xFFFF);
            }
            if (lit && grp->normal != NULL) {
                const br_scalar* n = grp->normal[vi].v;
                int32_t nx = clamp_s(TO_FIXED(n[0], nrm_shift), -512, 511);
                int32_t ny = clamp_s(TO_FIXED(n[1], nrm_shift), -512, 511);
                int32_t nz = clamp_s(TO_FIXED(n[2], nrm_shift), -512, 511);
                GX_CMD(GXCMD_NORMAL) = ((uint32_t)(nz & 0x3FF) << 20) | ((uint32_t)(ny & 0x3FF) << 10) | (uint32_t)(nx & 0x3FF);
            }
            const br_scalar* p = grp->position[vi].v;
            int32_t x = TO_FIXED(p[0], vtx_shift), y = TO_FIXED(p[1], vtx_shift), z = TO_FIXED(p[2], vtx_shift);
            GX_CMD(GXCMD_VTX_16) = ((uint32_t)y << 16) | ((uint32_t)x & 0xFFFF);
            GX_CMD(GXCMD_VTX_16) = (uint32_t)z & 0xFFFF;
        }
    }
    return sent;
}

static int log2_dim(int dim) {
    return 31 - __builtin_clz((unsigned)dim);
}

static void f3d_draw_item_now(const f3d_draw_item* d) {
    const struct v11model* v11m = d->model;
    // VTX_16 holds [-8, 8): larger models are halved until they fit and the matrix doubles them back.
    int up = f3d_model_exponent(v11m) - 126 - 3;
    if (up < 0) {
        up = 0;
    }

    GX_CMD(GXCMD_MTX_PUSH) = 0;
    GX_FIFO = GXCMD_MTX_MULT_4x3;
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 3; j++) {
            GX_FIFO = (uint32_t)TO_FIXED(d->world.m[i][j], i < 3 ? 12 + up : 12);
        }
    }

    const uint16_t* pal = NDS_GetPaletteBGR555();
    f3d_frame_actors++;

    int32_t eye[3];
    if (d->plane_test) {
        br_matrix34 to_model;
        br_vector3 e;
        BrMatrix34Inverse(&to_model, (br_matrix34*)&d->world);
        BrMatrix34ApplyP(&e, (br_vector3*)gCamera_to_world.m[3], &to_model);
        for (int i = 0; i < 3; i++) {
            eye[i] = TO_FIXED(e.v[i], 12);
        }
    }

    for (int g = 0; g < v11m->ngroups; g++) {
        const struct v11group* grp = &v11m->groups[g];
        if (grp->nfaces == 0) {
            continue;
        }
        if (f3d_frame_tris >= f3d_tri_budget) {
            break;
        }

        br_material* mat = (br_material*)grp->user;
        if (mat == NULL) {
            mat = d->material;
        }

        uint16_t tw = 16, th = 16;
        int slot = -1;
        br_pixelmap* map = mat == d->material ? d->map : mat->colour_map;
        if (map != NULL) {
            slot = f3d_get_or_upload_texture(map, &tw, &th);
        }

        bool textured = f3d_backend_bind_texture(slot);
        bool lit = mat == NULL || (mat->flags & BR_MATF_LIGHT);
        uint16_t dif = F3D_RGB15(31, 31, 31);
        uint16_t amb = F3D_RGB15(14, 14, 15);
        if (!textured && mat != NULL) {
            uint16_t c = pal[mat->index_base & 0xFF];
            dif = c;
            amb = F3D_RGB15(((c & 31) >> 1), (((c >> 5) & 31) >> 1), (((c >> 10) & 31) >> 1));
        }

        uint32_t cull = (mat != NULL && (mat->flags & BR_MATF_TWO_SIDED)) ? 0xC0u : 0x80u;
        if (lit) {
            GX_CMD(GXCMD_DIF_AMB) = (uint32_t)dif | ((uint32_t)amb << 16);
            GX_CMD(GXCMD_SPE_EMI) = 0;
        } else {
            GX_CMD(GXCMD_COLOR) = dif;
        }
        GX_CMD(GXCMD_POLYGON_ATTR) = (lit ? 0x01u : 0u) | cull | (31u << 16);

        GX_CMD(GXCMD_BEGIN_VTXS) = 0; // GL_TRIANGLES
        // The matrix also scales normals, so they shrink by the same amount.
        f3d_frame_tris += f3d_send_group(grp, 12 - up, 9 - up, log2_dim(tw) + 4, log2_dim(th) + 4, textured, lit,
            mat == d->material && d->mirror, d->plane_test && cull == 0x80u ? eye : NULL);
        GX_CMD(GXCMD_END_VTXS) = 0;
    }

    GX_CMD(GXCMD_MTX_POP) = 1;
}

static void f3d_draw_collected(void) {
    const f3d_frame_stats* st = f3d_backend_stats(); // still the picture before
    if (st->hw_polys > 1950 || st->hw_verts > 5900) {
        f3d_tri_budget = f3d_tri_budget > 1500 ? f3d_tri_budget - 300 : 1200;
    } else if (st->hw_polys < 1700 && st->hw_verts < 5400 && f3d_tri_budget < 4500) {
        f3d_tri_budget += 100;
    }
    for (int i = 1; i < f3d_draw_count; i++) {
        uint16_t o = f3d_order[i];
        int32_t depth = f3d_draws[o].depth;
        int j = i;
        while (j > 0 && f3d_draws[f3d_order[j - 1]].depth > depth) {
            f3d_order[j] = f3d_order[j - 1];
            j--;
        }
        f3d_order[j] = o;
    }
    for (int i = 0; i < f3d_draw_count && f3d_frame_tris < f3d_tri_budget; i++) {
        f3d_draw_item_now(&f3d_draws[f3d_order[i]]);
    }
}

static void f3d_walk_actor(br_actor* actor, const br_matrix34* parent_world) {
    if (actor == NULL) {
        return;
    }

    br_matrix34 local;
    br_matrix34 world;
    if (actor->t.type != BR_TRANSFORM_IDENTITY) {
        BrTransformToMatrix34(&local, &actor->t);
        BrMatrix34Mul(&world, &local, (br_matrix34*)parent_world);
    } else {
        world = *parent_world;
    }

    if (actor->type == BR_ACTOR_MODEL && actor->render_style != BR_RSTYLE_NONE) {
        f3d_collect_model(actor, &world);
    }

    for (br_actor* c = actor->children; c != NULL; c = c->next) {
        f3d_walk_actor(c, &world);
    }
}

void BR_PUBLIC_ENTRY __wrap_BrZbSceneRenderAdd(br_actor* tree) {
    if (!f3d_in_scene || tree == NULL) {
        return;
    }

    br_matrix34 parent_world;
    if (tree->parent != NULL && gUniverse_actor != NULL) {
        BrActorToActorMatrix34(&parent_world, tree->parent, gUniverse_actor);
    } else {
        BrMatrix34Identity(&parent_world);
    }
    f3d_walk_actor(tree, &parent_world);
}

void BR_PUBLIC_ENTRY __wrap_BrZbSceneRenderEnd(void) {
    if (!f3d_in_scene) {
        return;
    }
    f3d_in_scene = 0;
    f3d_draw_collected();
    f3d_draw_ticks += (uint16_t)(F3D_TICKS() - f3d_begin_tick);
    f3d_backend_end_frame();

    if (f3d_scene_frames == 1 || (f3d_scene_frames % 60) == 0) {
        const f3d_frame_stats* st = f3d_backend_stats();
        f3d_gx_errors err = f3d_backend_errors();
        char buf[160];
        snprintf(buf, sizeof(buf),
            "DRDS|F3D|frame=%u actors=%u tris=%u tex=%d hw_polys=%u dropped=%u late=%u",
            (unsigned)f3d_scene_frames,
            (unsigned)f3d_frame_actors,
            (unsigned)f3d_frame_tris,
            f3d_tex_cache_count,
            (unsigned)st->hw_polys,
            (unsigned)err.polys_dropped,
            (unsigned)err.lines_late);
        f3d_dbg(buf);
        unsigned all_ms = (unsigned)((uint64_t)f3d_all_ticks * 1024u / 33514u / 60u);
        unsigned draw_ms = (unsigned)((uint64_t)f3d_draw_ticks * 1024u / 33514u / 60u);
        f3d_all_ticks = f3d_draw_ticks = 0;
        snprintf(buf, sizeof(buf), "DRDS|TIME|frame_ms=%u draw_ms=%u speed=%d", all_ms, draw_ms,
            (int)(gProgram_state.current_car.speedo_speed * 1000.0f));
        f3d_dbg(buf);
        NDS_LogFreeMemory();
        printf("%ums/picture, drawing %ums\n", all_ms, draw_ms);
        printf("F%u a=%u t=%u hw=%u d=%u l=%u\n",
            (unsigned)f3d_scene_frames,
            (unsigned)f3d_frame_actors,
            (unsigned)f3d_frame_tris,
            (unsigned)st->hw_polys,
            (unsigned)err.polys_dropped,
            (unsigned)err.lines_late);
    }
}

void BR_PUBLIC_ENTRY __wrap_BrZbSceneRender(
    br_actor* world,
    br_actor* camera,
    br_pixelmap* colour_buffer,
    br_pixelmap* depth_buffer) {
    (void)world;
    (void)camera;
    (void)colour_buffer;
    (void)depth_buffer;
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
}
