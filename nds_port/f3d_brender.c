#include "brender.h"
#include "formats.h"
#include "v1db.h"
#include "globvars.h"
#include "graphics.h"
#include "fx32.h"
#include "f3d_types.h"
#include "/frietje3d/src/core/camera.h"
#include "f3d_backend.h"
#include "nds_gx_regs.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern const uint16_t* NDS_GetPaletteBGR555(void);
extern int gRendering_mirror;
extern br_actor* g2d_camera;
#define F3D_RGB15(r, g, b) ((uint16_t)(((r) & 31) | (((g) & 31) << 5) | (((b) & 31) << 10)))

#define GXCMD_NORMAL   0x21
#define GXCMD_TEXCOORD 0x22
#define GXCMD_END_VTXS 0x41

#define F3D_MAX_TEX_CACHE 96
#define F3D_MAX_TEX_DIM   64
#define F3D_FRAME_TRI_BUDGET 1850

typedef struct {
    br_pixelmap* pm;
    int slot;
    uint16_t w;
    uint16_t h;
} f3d_tex_entry;

static f3d_tex_entry f3d_tex_cache[F3D_MAX_TEX_CACHE];
static int f3d_tex_cache_count = 0;
static uint8_t f3d_f3dt_scratch[32 + F3D_MAX_TEX_DIM * F3D_MAX_TEX_DIM + 512];

static int f3d_in_scene = 0;
static uint32_t f3d_scene_frames = 0;
static uint32_t f3d_frame_actors = 0;
static uint32_t f3d_frame_tris = 0;
static float f3d_cam_yon = 120.0f;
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

static inline int16_t float_to_vtx16(float v) {
    int32_t x = (int32_t)(v * 4096.0f);
    if (x > 32767) return 32767;
    if (x < -32768) return -32768;
    return (int16_t)x;
}

static inline uint32_t pack_normal(float nx, float ny, float nz) {
    int32_t ix = (int32_t)(nx * 511.0f);
    int32_t iy = (int32_t)(ny * 511.0f);
    int32_t iz = (int32_t)(nz * 511.0f);
    if (ix > 511) ix = 511; else if (ix < -512) ix = -512;
    if (iy > 511) iy = 511; else if (iy < -512) iy = -512;
    if (iz > 511) iz = 511; else if (iz < -512) iz = -512;
    return ((uint32_t)(iz & 0x3FF) << 20) | ((uint32_t)(iy & 0x3FF) << 10) | (uint32_t)(ix & 0x3FF);
}

static inline uint32_t pack_texcoord(float u, float v, uint16_t w, uint16_t h) {
    int32_t s = (int32_t)(u * (float)w * 16.0f);
    int32_t t = (int32_t)(v * (float)h * 16.0f);
    if (s > 32767) s = 32767; else if (s < -32768) s = -32768;
    if (t > 32767) t = 32767; else if (t < -32768) t = -32768;
    return ((uint32_t)(t & 0xFFFF) << 16) | (uint32_t)(s & 0xFFFF);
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
        *out_w = 16;
        *out_h = 16;
        return -1;
    }

    uint16_t dw = clamp_pot_dim(pm->width);
    uint16_t dh = clamp_pot_dim(pm->height);
    uint32_t tex_bytes = (uint32_t)dw * (uint32_t)dh;
    uint32_t pal_bytes = 256 * 2;
    uint32_t file_size = 32 + tex_bytes + pal_bytes;

    memset(f3d_f3dt_scratch, 0, 32);
    memcpy(f3d_f3dt_scratch, "F3DT", 4);
    *(uint16_t*)(f3d_f3dt_scratch + 4) = 1;                 // version
    f3d_f3dt_scratch[6] = 4;                                // TEX_FMT_PAL256
    f3d_f3dt_scratch[7] = 0x03;                             // REPEAT_S | REPEAT_T
    *(uint16_t*)(f3d_f3dt_scratch + 8) = dw;
    *(uint16_t*)(f3d_f3dt_scratch + 10) = dh;
    *(uint32_t*)(f3d_f3dt_scratch + 12) = 32;               // tex_offset
    *(uint32_t*)(f3d_f3dt_scratch + 16) = tex_bytes;
    *(uint32_t*)(f3d_f3dt_scratch + 20) = 32 + tex_bytes;   // pal_offset
    *(uint16_t*)(f3d_f3dt_scratch + 24) = 256;              // pal_colors
    f3d_f3dt_scratch[26] = (uint8_t)pot_size_code(dw);
    f3d_f3dt_scratch[27] = (uint8_t)pot_size_code(dh);
    *(uint32_t*)(f3d_f3dt_scratch + 28) = file_size;

    const uint8_t* src = (const uint8_t*)pm->pixels;
    uint8_t* dst = f3d_f3dt_scratch + 32;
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

    const uint16_t* pal = NDS_GetPaletteBGR555();
    memcpy(f3d_f3dt_scratch + 32 + tex_bytes, pal, pal_bytes);

    int slot = f3d_backend_load_texture(f3d_f3dt_scratch, file_size);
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
    f3d_cam_yon = z_far;

    float f = 1.0f / tanf(fovy_rad * 0.5f);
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

    f3d_backend_begin_frame(proj, view);
    f3d_backend_set_light((f3d_vec3){ FX(0.4f), FX(-0.8f), FX(-0.4f) }, F3D_RGB15(31, 31, 29));

    f3d_in_scene = 1;
    f3d_scene_frames++;
    f3d_frame_actors = 0;
    f3d_frame_tris = 0;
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

static void f3d_draw_model(br_actor* actor, const br_matrix34* world_mat) {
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
    float r = v11m->radius;
    if (cam_ctr.v[2] - r > -0.05f || -cam_ctr.v[2] - r > f3d_cam_yon) {
        return;
    }
    // Simple horizontal frustum reject (~75 deg half-cone)
    float neg_z = -cam_ctr.v[2];
    if (neg_z > r && (fabsf(cam_ctr.v[0]) - r) > neg_z * 1.15f) {
        return;
    }

    // Find max abs coordinate across groups so VTX_16 fits [-8, +8)
    float max_abs = 0.0f;
    for (int g = 0; g < v11m->ngroups; g++) {
        struct v11group* grp = &v11m->groups[g];
        for (int v = 0; v < grp->nvertices; v++) {
            float ax = fabsf(grp->position[v].v[0]);
            float ay = fabsf(grp->position[v].v[1]);
            float az = fabsf(grp->position[v].v[2]);
            if (ax > max_abs) max_abs = ax;
            if (ay > max_abs) max_abs = ay;
            if (az > max_abs) max_abs = az;
        }
    }
    float scale = (max_abs > 7.0f) ? (max_abs / 7.0f) : 1.0f;
    float inv_scale = 1.0f / scale;

    fx32 mtx[12] = {
        float_to_fx(world_mat->m[0][0] * scale), float_to_fx(world_mat->m[0][1] * scale), float_to_fx(world_mat->m[0][2] * scale),
        float_to_fx(world_mat->m[1][0] * scale), float_to_fx(world_mat->m[1][1] * scale), float_to_fx(world_mat->m[1][2] * scale),
        float_to_fx(world_mat->m[2][0] * scale), float_to_fx(world_mat->m[2][1] * scale), float_to_fx(world_mat->m[2][2] * scale),
        float_to_fx(world_mat->m[3][0]),         float_to_fx(world_mat->m[3][1]),         float_to_fx(world_mat->m[3][2]),
    };

    GX_CMD(GXCMD_MTX_PUSH) = 0;
    GX_FIFO = GXCMD_MTX_MULT_4x3;
    for (int i = 0; i < 12; i++) {
        GX_FIFO = (uint32_t)mtx[i];
    }

    const uint16_t* pal = NDS_GetPaletteBGR555();
    f3d_frame_actors++;

    for (int g = 0; g < v11m->ngroups; g++) {
        struct v11group* grp = &v11m->groups[g];
        if (grp->nfaces == 0) {
            continue;
        }
        if (f3d_frame_tris + grp->nfaces > F3D_FRAME_TRI_BUDGET) {
            break;
        }

        br_material* mat = (br_material*)grp->user;
        if (mat == NULL) {
            mat = actor->material;
        }

        uint16_t tw = 16, th = 16;
        int slot = -1;
        if (mat != NULL && mat->colour_map != NULL) {
            slot = f3d_get_or_upload_texture(mat->colour_map, &tw, &th);
        }

        bool textured = f3d_backend_bind_texture(slot);
        uint16_t dif = F3D_RGB15(31, 31, 31);
        uint16_t amb = F3D_RGB15(14, 14, 15);
        if (!textured && mat != NULL) {
            uint16_t c = pal[mat->index_base & 0xFF];
            dif = c;
            amb = F3D_RGB15(((c & 31) >> 1), (((c >> 5) & 31) >> 1), (((c >> 10) & 31) >> 1));
        }

        uint32_t cull = (mat != NULL && (mat->flags & BR_MATF_TWO_SIDED)) ? 0xC0u : 0x80u;
        GX_CMD(GXCMD_DIF_AMB) = (uint32_t)dif | ((uint32_t)amb << 16) | 0x8000u;
        GX_CMD(GXCMD_SPE_EMI) = 0;
        GX_CMD(GXCMD_POLYGON_ATTR) = 0x01u | cull | (31u << 16);

        GX_CMD(GXCMD_BEGIN_VTXS) = 0; // GL_TRIANGLES
        for (int f = 0; f < grp->nfaces; f++) {
            uint16_t i0 = grp->vertex_numbers[f].v[0];
            uint16_t i1 = grp->vertex_numbers[f].v[1];
            uint16_t i2 = grp->vertex_numbers[f].v[2];

            float u0 = grp->map[i0].v[0], v0 = grp->map[i0].v[1];
            float u1 = grp->map[i1].v[0], v1 = grp->map[i1].v[1];
            float u2 = grp->map[i2].v[0], v2 = grp->map[i2].v[1];
            float min_u = u0 < u1 ? (u0 < u2 ? u0 : u2) : (u1 < u2 ? u1 : u2);
            float min_v = v0 < v1 ? (v0 < v2 ? v0 : v2) : (v1 < v2 ? v1 : v2);
            float bu = floorf(min_u);
            float bv = floorf(min_v);

            uint16_t idx[3] = { i0, i1, i2 };
            float us[3] = { u0 - bu, u1 - bu, u2 - bu };
            float vs[3] = { v0 - bv, v1 - bv, v2 - bv };

            for (int k = 0; k < 3; k++) {
                uint16_t vi = idx[k];
                if (textured) {
                    GX_CMD(GXCMD_TEXCOORD) = pack_texcoord(us[k], vs[k], tw, th);
                }
                GX_CMD(GXCMD_NORMAL) = pack_normal(
                    grp->normal[vi].v[0], grp->normal[vi].v[1], grp->normal[vi].v[2]);
                int16_t vx = float_to_vtx16(grp->position[vi].v[0] * inv_scale);
                int16_t vy = float_to_vtx16(grp->position[vi].v[1] * inv_scale);
                int16_t vz = float_to_vtx16(grp->position[vi].v[2] * inv_scale);
                GX_FIFO = GXCMD_VTX_16;
                GX_FIFO = ((uint32_t)(uint16_t)vy << 16) | (uint32_t)(uint16_t)vx;
                GX_FIFO = (uint32_t)(uint16_t)vz;
            }
        }
        GX_CMD(GXCMD_END_VTXS) = 0;
        f3d_frame_tris += grp->nfaces;
    }

    GX_CMD(GXCMD_MTX_POP) = 1;
}

static void f3d_walk_actor(br_actor* actor, const br_matrix34* parent_world) {
    if (actor == NULL || f3d_frame_tris >= F3D_FRAME_TRI_BUDGET) {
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
        f3d_draw_model(actor, &world);
    }

    for (br_actor* c = actor->children; c != NULL; c = c->next) {
        f3d_walk_actor(c, &world);
    }
}

void BR_PUBLIC_ENTRY __wrap_BrZbSceneRenderAdd(br_actor* tree) {
    if (!f3d_in_scene || tree == NULL || f3d_frame_tris >= F3D_FRAME_TRI_BUDGET) {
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
    f3d_backend_end_frame();

    if (f3d_scene_frames == 1 || (f3d_scene_frames % 60) == 0) {
        const f3d_frame_stats* st = f3d_backend_stats();
        f3d_gx_errors err = f3d_backend_errors();
        char buf[144];
        snprintf(buf, sizeof(buf),
            "DRDS|F3D|frame=%u actors=%u tris=%u tex=%d hw_polys=%u dropped=%u",
            (unsigned)f3d_scene_frames,
            (unsigned)f3d_frame_actors,
            (unsigned)f3d_frame_tris,
            f3d_tex_cache_count,
            (unsigned)st->hw_polys,
            (unsigned)err.polys_dropped);
        f3d_dbg(buf);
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
