// Dethrace-DS: Playable Bleak City (CITYA1) + Red Eagle checkpoint race on Frietje3D.

#include <nds.h>
#include <stdio.h>
#include <string.h>

#include "arena.h"
#include "camera.h"
#include "carma_assets.h"
#include "f3d_backend.h"
#include "fx32.h"
#include "physics.h"
#include "telemetry.h"

#define VBLANKS_PER_TICK    2
#define ACCEL_STEP          FX(0.011)
#define BRAKE_DECEL         FX(0.028)
#define REV_ACCEL           FX(0.012)
#define MAX_FWD_SPEED       FX(0.32)
#define MAX_REV_SPEED       (-FX(0.14))
#define STEER_MAX           0x0220
#define STEER_RAMP          0x0080
#define CAR_BUMPER_OFFSET   FX(0.24)
#define CAR_BUMPER_RADIUS   FX(0.28)
#define GRAVITY_STEP        FX(0.025)
#define CAM_ORBIT_STEP      0x0180
#define TOUCH_ANGLE_PER_PX  0x0080
#define TOTAL_CARS          (1 + CARMA_OPP_COUNT)
#define MAX_PARTICLES       16

// Distance radius (world units) and GX polygon budget guard.
#define DRAW_RADIUS_SQ      ((int64_t)FX(65.0) * (int64_t)FX(65.0))
#define POLY_BUDGET_SOFT    1850u
#define UPLOAD_BYTES_VBLANK 8192u

// Permanent arena: 64 KiB (f3dm stays in .rodata with staging=NULL).
static uint8_t perm_memory[64 * 1024];
static uint8_t frame_memory[8 * 1024];
static f3d_arena perm_arena;
static f3d_arena frame_arena;

volatile dethrace_telemetry_t dethrace_telemetry = {
    .magic = DETHRACE_TELEMETRY_MAGIC,
    .version = DETHRACE_TELEMETRY_VERSION,
};

static volatile uint32_t vblank_count = 0;

static void on_vblank(void)
{
    vblank_count++;
}

static void log_line(const char *s)
{
    volatile uint8_t *out = (volatile uint8_t *)0x04FFFA1C;
    while (*s)
        *out = (uint8_t)*s++;
    *out = '\n';
}

static void fatal(const char *what)
{
    char buf[64];
    snprintf(buf, sizeof(buf), "DRDS|fatal|%s", what);
    log_line(buf);
    printf("\x1b[10;1HFATAL: %s", what);
    for (;;)
        swiWaitForVBlank();
}

static void hud_init(void)
{
    videoSetModeSub(MODE_0_2D);
    vramSetBankH(VRAM_H_SUB_BG);
    consoleInit(NULL, 0, BgType_Text4bpp, BgSize_T_256x256, 15, 0, false, true);
    printf("\x1b[1;1HDETHRACE-DS  Bleak City Race");
    printf("\x1b[2;1H-------------------------------");
    printf("\x1b[20;1HA/Up:Gas B/Dn:Rev Y:Drift      ");
    printf("\x1b[21;1HL/R:Cam Sel:Fix X:Reset        ");
}

typedef struct {
    fx32 x, y, z;
    fx32 vx, vy, vz;
    fx32 v_fwd;
    f3d_angle yaw;
    int32_t yaw_vel;
    int32_t steer_angle;
    int16_t pitch;
    fx32 mass, inv_mass;
    int32_t hp;
    int32_t max_hp;
    bool wasted;
    bool grounded;
    uint16_t mesh_idx;
    uint16_t polys;
    uint16_t cur_node;
    uint16_t prev_node;
    uint16_t stuck_ticks;
    uint16_t reverse_ticks;
} carma_car_t;

typedef struct {
    fx32 x, y, z;
    fx32 vx, vy, vz;
    uint8_t life;
    uint8_t kind; // 0 = spark, 1 = smoke
} carma_particle_t;

typedef struct {
    uint16_t idx;
    uint32_t dist2_shift;
} chunk_cand_t;

static chunk_cand_t cand_list[CARMA_CHUNK_COUNT];
static carma_car_t cars[TOTAL_CARS];
static carma_particle_t particles[MAX_PARTICLES];
static uint32_t rng_state = 0x12345678u;

static uint32_t next_rng(void)
{
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state;
}

static void spawn_sparks(fx32 x, fx32 y, fx32 z, int count)
{
    for (int k = 0; k < count; k++) {
        for (int i = 0; i < MAX_PARTICLES; i++) {
            if (particles[i].life == 0) {
                uint32_t r1 = next_rng();
                uint32_t r2 = next_rng();
                particles[i] = (carma_particle_t){
                    .x = x,
                    .y = y + FX(0.18),
                    .z = z,
                    .vx = (fx32)((int32_t)(r1 & 0x3FF) - 0x200),
                    .vy = FX(0.06) + (fx32)((r2 >> 8) & 0x1FF),
                    .vz = (fx32)((int32_t)((r1 >> 16) & 0x3FF) - 0x200),
                    .life = 10u + (uint8_t)(r2 & 3u),
                    .kind = 0u,
                };
                break;
            }
        }
    }
}

static void spawn_smoke(fx32 x, fx32 y, fx32 z)
{
    for (int i = 0; i < MAX_PARTICLES; i++) {
        if (particles[i].life == 0) {
            uint32_t r = next_rng();
            particles[i] = (carma_particle_t){
                .x = x + (fx32)((int32_t)(r & 0x1FF) - 0x100),
                .y = y + FX(0.24),
                .z = z + (fx32)((int32_t)((r >> 10) & 0x1FF) - 0x100),
                .vx = (fx32)((int32_t)((r >> 20) & 0x7F) - 0x40),
                .vy = FX(0.04) + (fx32)((r >> 27) & 0x3F),
                .vz = 0,
                .life = 18u,
                .kind = 1u,
            };
            return;
        }
    }
}

static void step_particles(void)
{
    for (int i = 0; i < MAX_PARTICLES; i++) {
        carma_particle_t *p = &particles[i];
        if (p->life == 0)
            continue;
        p->x += p->vx;
        p->y += p->vy;
        p->z += p->vz;
        if (p->kind == 0)
            p->vy -= FX(0.012);
        else
            p->vy += FX(0.002);
        p->life--;
    }
}

static void hud_draw(const volatile dethrace_telemetry_t *t, uint32_t race_ticks)
{
    int32_t mph = (int32_t)((int64_t)(t->car_speed < 0 ? -t->car_speed : t->car_speed) * 420 / FX_ONE);
    uint32_t tenths = (race_ticks * 10u) / 30u;
    uint32_t secs = tenths / 10u;
    uint32_t mins = secs / 60u;
    int32_t p_pct = cars[0].max_hp > 0 ? (cars[0].hp * 100) / cars[0].max_hp : 100;

    printf("\x1b[4;1HSPEED %3ld MPH  HP %3ld%%  %s   ",
           (long)mph, (long)p_pct, t->grounded ? "GND" : "AIR");
    printf("\x1b[5;1HLAP %lu/3   CP %lu/%d   %02lu:%02lu.%lu ",
           (unsigned long)t->lap, (unsigned long)(t->checkpoint + 1),
           CARMA_CHECKPOINT_COUNT,
           (unsigned long)mins, (unsigned long)(secs % 60u), (unsigned long)(tenths % 10u));
    printf("\x1b[6;1HWASTED %lu/%d    RAMS %4lu     ",
           (unsigned long)t->wasted_count, CARMA_OPP_COUNT, (unsigned long)t->ram_hits);
    printf("\x1b[7;1HH:%3s V:%3s A:%3s              ",
           cars[1].wasted ? "WST" : (cars[1].hp < 40 ? "LOW" : "OK "),
           cars[2].wasted ? "WST" : (cars[2].hp < 40 ? "LOW" : "OK "),
           cars[3].wasted ? "WST" : (cars[3].hp < 50 ? "LOW" : "OK "));
    printf("\x1b[8;1Hpos   (%4ld, %4ld, %4ld)      ",
           (long)fx_to_int(t->car_x), (long)fx_to_int(t->car_y), (long)fx_to_int(t->car_z));
    printf("\x1b[9;1Hchunks %3lu/%3lu  culled %3lu   ",
           (unsigned long)t->chunks_drawn, (unsigned long)t->chunks_total,
           (unsigned long)t->chunks_culled);
    printf("\x1b[10;1Hpolys  %4lu sub   %4lu hw    ",
           (unsigned long)t->polys_submitted, (unsigned long)t->gx_polys);
    printf("\x1b[11;1Hverts  %4lu sub   %4lu hw    ",
           (unsigned long)t->verts_submitted, (unsigned long)t->gx_verts);
    printf("\x1b[13;1Htex    %2lu/%2lu  vram %3luK/%2luK   ",
           (unsigned long)t->tex_completed, (unsigned long)t->tex_total,
           (unsigned long)(t->tex_vram_used >> 10),
           (unsigned long)(t->pal_vram_used >> 10));
    printf("\x1b[14;1Hwall %4lu  late %lu  ovr %lu    ",
           (unsigned long)t->wall_hits, (unsigned long)t->late_uploads,
           (unsigned long)t->overruns);
    printf("\x1b[15;1H%s %lu  %s %lu       ",
           t->polys_dropped ? "POLY FULL" : "poly full", (unsigned long)t->polys_dropped,
           t->lines_late ? "LINE LATE" : "line late", (unsigned long)t->lines_late);
}

static void mat43_scale_trans(fx32 out[12], fx32 scale, fx32 tx, fx32 ty, fx32 tz)
{
    memset(out, 0, 12 * sizeof(fx32));
    out[0] = scale;
    out[4] = scale;
    out[8] = scale;
    out[9] = tx;
    out[10] = ty;
    out[11] = tz;
}

static void reset_cars(void)
{
    static const fx32 ox[TOTAL_CARS] = { 0, -FX(1.4), FX(1.4), 0 };
    static const fx32 oz[TOTAL_CARS] = { 0, FX(4.5), FX(7.5), FX(11.0) };
    static const fx32 masses[TOTAL_CARS] = { FX(1.0), FX(1.15), FX(1.05), FX(1.80) };
    static const int32_t hps[TOTAL_CARS] = { 200, 100, 100, 160 };

    memset(particles, 0, sizeof(particles));
    for (int i = 0; i < TOTAL_CARS; i++) {
        cars[i] = (carma_car_t){
            .x = CARMA_SPAWN_X + ox[i],
            .y = CARMA_SPAWN_Y,
            .z = CARMA_SPAWN_Z + oz[i],
            .vx = 0,
            .vy = 0,
            .vz = 0,
            .v_fwd = 0,
            .yaw = CARMA_SPAWN_YAW,
            .yaw_vel = 0,
            .steer_angle = 0,
            .pitch = 0,
            .mass = masses[i],
            .inv_mass = fx_div(FX_ONE, masses[i]),
            .hp = hps[i],
            .max_hp = hps[i],
            .wasted = false,
            .grounded = true,
            .mesh_idx = (i == 0) ? CARMA_EAGLE_MESH : carma_opp_meshes[i - 1],
            .polys = (i == 0) ? 422u : carma_opp_polys[i - 1],
            .cur_node = 5u,
            .prev_node = 6u,
            .stuck_ticks = 0,
            .reverse_ticks = 0,
        };
    }
}

static bool step_car_physics(carma_car_t *c, bool gas, bool brake, bool handbrake,
                             int32_t steer_dir, fx32 max_fwd)
{
    fx32 fwd_x = -fx_sin(c->yaw);
    fx32 fwd_z = -fx_cos(c->yaw);
    fx32 right_x = fx_cos(c->yaw);
    fx32 right_z = -fx_sin(c->yaw);

    fx32 v_fwd = fx_mul(c->vx, fwd_x) + fx_mul(c->vz, fwd_z);
    fx32 v_lat = fx_mul(c->vx, right_x) + fx_mul(c->vz, right_z);

    if (c->hp < c->max_hp / 3)
        max_fwd = fx_mul(max_fwd, FX(0.75));

    if (c->wasted) {
        gas = false;
        brake = false;
        handbrake = false;
        steer_dir = 0;
        v_fwd -= (v_fwd >> 4);
    } else if (gas) {
        if (v_fwd < max_fwd) {
            v_fwd += ACCEL_STEP;
            if (v_fwd > max_fwd)
                v_fwd = max_fwd;
        } else {
            v_fwd -= (v_fwd >> 5);
        }
    } else if (brake) {
        if (v_fwd > FX(0.03)) {
            v_fwd -= BRAKE_DECEL;
            if (v_fwd < 0)
                v_fwd = 0;
        } else {
            v_fwd -= REV_ACCEL;
            if (v_fwd < MAX_REV_SPEED)
                v_fwd = MAX_REV_SPEED;
        }
    } else {
        v_fwd -= (v_fwd >> 5);
        if (v_fwd > -FX(0.005) && v_fwd < FX(0.005))
            v_fwd = 0;
    }

    // Smooth steering ramp & centering (+steer_dir = left / +yaw, -steer_dir = right / -yaw)
    if (steer_dir > 0) {
        c->steer_angle += STEER_RAMP;
        if (c->steer_angle > STEER_MAX)
            c->steer_angle = STEER_MAX;
    } else if (steer_dir < 0) {
        c->steer_angle -= STEER_RAMP;
        if (c->steer_angle < -STEER_MAX)
            c->steer_angle = -STEER_MAX;
    } else {
        c->steer_angle -= (c->steer_angle >> 2);
        if (c->steer_angle > -16 && c->steer_angle < 16)
            c->steer_angle = 0;
    }

    // Speed-dependent turn rate (0 at standstill, reverses when backing up)
    int32_t speed_factor = (int32_t)((int64_t)v_fwd * 256 / FX(0.10));
    if (speed_factor > 256)
        speed_factor = 256;
    if (speed_factor < -192)
        speed_factor = -192;
    int32_t steer_turn = (c->steer_angle * speed_factor) >> 8;
    if (handbrake && v_fwd > FX(0.08))
        steer_turn += (steer_turn >> 2);

    c->yaw = (f3d_angle)(c->yaw + steer_turn + c->yaw_vel);
    c->yaw_vel -= (c->yaw_vel >> 2);
    if (c->yaw_vel > -8 && c->yaw_vel < 8)
        c->yaw_vel = 0;

    // Recompute basis after yaw update, damp lateral slip (handbrake/air = drift)
    fwd_x = -fx_sin(c->yaw);
    fwd_z = -fx_cos(c->yaw);
    right_x = fx_cos(c->yaw);
    right_z = -fx_sin(c->yaw);

    fx32 lat_grip = (!c->grounded || handbrake) ? FX(0.93) : FX(0.76);
    v_lat = fx_mul(v_lat, lat_grip);

    c->vx = fx_mul(fwd_x, v_fwd) + fx_mul(right_x, v_lat);
    c->vz = fx_mul(fwd_z, v_fwd) + fx_mul(right_z, v_lat);
    c->x += c->vx;
    c->z += c->vz;

    fx32 pre_spd = v_fwd < 0 ? -v_fwd : v_fwd;
    bool wall_hit = carma_collide_car_walls(&c->x, c->y, &c->z, c->yaw,
                                            &c->vx, &c->vz, &c->yaw_vel);
    c->v_fwd = fx_mul(c->vx, fwd_x) + fx_mul(c->vz, fwd_z);
    fx32 post_spd = c->v_fwd < 0 ? -c->v_fwd : c->v_fwd;
    if (wall_hit && pre_spd - post_spd > FX(0.06)) {
        spawn_sparks(c->x + fx_mul(fwd_x, FX(0.28)), c->y, c->z + fx_mul(fwd_z, FX(0.28)), 4);
        c->pitch -= 0x0300;
        int32_t wdmg = (int32_t)(((int64_t)(pre_spd - post_spd) * 45) / FX_ONE) + 2;
        c->hp -= wdmg;
        if (c == &cars[0] && c->hp < 1)
            c->hp = 1;
    }

    // Ground height sampling + gravity
    fx32 gnd_y = c->y;
    bool has_gnd = carma_sample_ground(c->x, c->y, c->z, &gnd_y, NULL, NULL, NULL);
    if (has_gnd && c->y + c->vy <= gnd_y + FX(0.08)) {
        c->y = gnd_y;
        c->vy = 0;
        c->grounded = true;
    } else {
        c->vy -= GRAVITY_STEP;
        c->y += c->vy;
        if (has_gnd && c->y < gnd_y) {
            c->y = gnd_y;
            c->vy = 0;
            c->grounded = true;
        } else {
            c->grounded = false;
        }
    }

    // Physical 2-point front/rear wheel pitch sampling (positive = nose up uphill, 0 on flat)
    if (c->wasted) {
        c->pitch += (int16_t)((0x1600 - c->pitch) >> 3);
    } else if (c->grounded) {
        fx32 yf = c->y, yr = c->y;
        fx32 probe_x = fx_mul(fwd_x, FX(0.30));
        fx32 probe_z = fx_mul(fwd_z, FX(0.30));
        if (!carma_sample_ground(c->x + probe_x, c->y + FX(0.25), c->z + probe_z, &yf, NULL, NULL, NULL))
            yf = c->y;
        if (!carma_sample_ground(c->x - probe_x, c->y + FX(0.25), c->z - probe_z, &yr, NULL, NULL, NULL))
            yr = c->y;
        fx32 dy = yf - yr;
        int32_t tp = (int32_t)(((int64_t)dy * 10430) / FX(0.60));
        if (tp > 0x1800) tp = 0x1800;
        if (tp < -0x1800) tp = -0x1800;
        c->pitch += (int16_t)((tp - c->pitch) >> 2);
    } else {
        int32_t tp = (int32_t)(c->vy * 16);
        if (tp > 0x1000) tp = 0x1000;
        if (tp < -0x1000) tp = -0x1000;
        c->pitch += (int16_t)((tp - c->pitch) >> 3);
    }

    return wall_hit;
}

static void update_ai_driver(int opp_idx, uint32_t frame)
{
    carma_car_t *o = &cars[1 + opp_idx];
    if (o->wasted) {
        step_car_physics(o, false, false, false, 0, 0);
        return;
    }

    if (o->reverse_ticks > 0) {
        o->reverse_ticks--;
        int32_t rev_steer = (opp_idx & 1) ? 1 : -1;
        step_car_physics(o, false, true, false, rev_steer, FX(0.36));
        return;
    }

    // Advance road graph node when within arrival radius
    const carma_path_node_t *cn = &carma_path_nodes[o->cur_node];
    int64_t ndx = (int64_t)cn->x - o->x;
    int64_t ndz = (int64_t)cn->z - o->z;
    const int64_t arrive_r2 = (int64_t)FX(4.5) * FX(4.5);
    if (ndx * ndx + ndz * ndz <= arrive_r2 && cn->edge_count > 0) {
        uint16_t best_next = carma_path_edges[cn->first_edge].to_node;
        int32_t best_score = -0x7FFFFFFF;
        fx32 fwd_x = -fx_sin(o->yaw);
        fx32 fwd_z = -fx_cos(o->yaw);
        for (uint16_t ei = 0; ei < cn->edge_count; ei++) {
            uint16_t cand = carma_path_edges[cn->first_edge + ei].to_node;
            if (cand == o->prev_node && cn->edge_count > 1)
                continue;
            const carma_path_node_t *tn = &carma_path_nodes[cand];
            fx32 ex = tn->x - o->x;
            fx32 ez = tn->z - o->z;
            int32_t align = (int32_t)(((int64_t)ex * fwd_x + (int64_t)ez * fwd_z) >> FX_SHIFT);
            int32_t jitter = (int32_t)(((frame + (uint32_t)opp_idx * 17u + ei * 31u) & 7u) << 10);
            int32_t score = align + jitter;
            if (score > best_score) {
                best_score = score;
                best_next = cand;
            }
        }
        o->prev_node = o->cur_node;
        o->cur_node = best_next;
        cn = &carma_path_nodes[o->cur_node];
    }

    // Target either nearby player (ramming opportunity) or current street node
    fx32 tx = cn->x;
    fx32 tz = cn->z;
    fx32 pdx = cars[0].x - o->x;
    fx32 pdz = cars[0].z - o->z;
    int64_t pd2 = (int64_t)pdx * pdx + (int64_t)pdz * pdz;
    if (pd2 < (int64_t)FX(13.0) * FX(13.0)) {
        f3d_angle pyaw = carma_atan2_negz(pdx, pdz);
        int16_t perr = (int16_t)(pyaw - o->yaw);
        if (perr > -0x1C00 && perr < 0x1C00) {
            tx = cars[0].x;
            tz = cars[0].z;
        }
    }

    f3d_angle want = carma_atan2_negz(tx - o->x, tz - o->z);
    int16_t err = (int16_t)(want - o->yaw);
    int32_t steer_dir = 0;
    if (err > 0x0180)
        steer_dir = 1;
    else if (err < -0x0180)
        steer_dir = -1;

    fx32 max_spd = FX(0.20) + (fx32)opp_idx * FX(0.02);
    int16_t abs_err = err < 0 ? (int16_t)-err : err;
    if (abs_err > 0x2400)
        max_spd = FX(0.11);
    else if (abs_err > 0x1400)
        max_spd = FX(0.15);

    bool need_brake = (o->v_fwd > max_spd + FX(0.05));
    bool need_gas = !need_brake;
    bool hard_turn = (abs_err > 0x2000 && o->v_fwd > FX(0.15));

    step_car_physics(o, need_gas, need_brake, hard_turn, steer_dir, max_spd);

    if (o->v_fwd > -FX(0.04) && o->v_fwd < FX(0.04)) {
        o->stuck_ticks++;
        if (o->stuck_ticks >= 25) {
            o->stuck_ticks = 0;
            o->reverse_ticks = 22;
        }
    } else {
        o->stuck_ticks = 0;
    }
}

static void resolve_car_collisions(volatile dethrace_telemetry_t *t)
{
    const fx32 min_sep = CAR_BUMPER_RADIUS * 2;
    const int64_t min_sep2 = (int64_t)min_sep * min_sep;

    for (int i = 0; i < TOTAL_CARS; i++) {
        carma_car_t *a = &cars[i];
        fx32 afx = -fx_mul(fx_sin(a->yaw), CAR_BUMPER_OFFSET);
        fx32 afz = -fx_mul(fx_cos(a->yaw), CAR_BUMPER_OFFSET);

        for (int j = i + 1; j < TOTAL_CARS; j++) {
            carma_car_t *b = &cars[j];
            fx32 dy = b->y - a->y;
            if (dy < -FX(1.0) || dy > FX(1.0))
                continue;

            fx32 bfx = -fx_mul(fx_sin(b->yaw), CAR_BUMPER_OFFSET);
            fx32 bfz = -fx_mul(fx_cos(b->yaw), CAR_BUMPER_OFFSET);

            // Find deepest overlapping pair among front/rear bumper spheres
            int64_t best_d2 = min_sep2;
            fx32 best_dx = 0, best_dz = 0;
            fx32 best_la_x = 0, best_la_z = 0;
            fx32 best_lb_x = 0, best_lb_z = 0;
            bool hit = false;

            for (int sa = -1; sa <= 1; sa += 2) {
                fx32 lax = sa > 0 ? afx : -afx;
                fx32 laz = sa > 0 ? afz : -afz;
                fx32 ax = a->x + lax;
                fx32 az = a->z + laz;
                for (int sb = -1; sb <= 1; sb += 2) {
                    fx32 lbx = sb > 0 ? bfx : -bfx;
                    fx32 lbz = sb > 0 ? bfz : -bfz;
                    fx32 dx = (b->x + lbx) - ax;
                    fx32 dz = (b->z + lbz) - az;
                    int64_t d2 = (int64_t)dx * dx + (int64_t)dz * dz;
                    if (d2 < best_d2) {
                        best_d2 = d2;
                        best_dx = dx;
                        best_dz = dz;
                        best_la_x = lax;
                        best_la_z = laz;
                        best_lb_x = lbx;
                        best_lb_z = lbz;
                        hit = true;
                    }
                }
            }

            if (!hit)
                continue;

            fx32 dist = (fx32)carma_isqrt64((uint64_t)best_d2);
            if (dist < FX(0.02)) {
                best_dx = FX(0.02);
                best_dz = 0;
                dist = FX(0.02);
            }
            fx32 nx = fx_div(best_dx, dist);
            fx32 nz = fx_div(best_dz, dist);
            fx32 pen = min_sep - dist;
            fx32 inv_sum = a->inv_mass + b->inv_mass;
            fx32 push_a = fx_mul(pen, fx_div(a->inv_mass, inv_sum));
            fx32 push_b = pen - push_a;

            a->x -= fx_mul(nx, push_a);
            a->z -= fx_mul(nz, push_a);
            b->x += fx_mul(nx, push_b);
            b->z += fx_mul(nz, push_b);

            fx32 rvx = b->vx - a->vx;
            fx32 rvz = b->vz - a->vz;
            fx32 rvn = fx_mul(rvx, nx) + fx_mul(rvz, nz);
            if (rvn < 0) {
                fx32 j_imp = fx_div(-fx_mul(FX(1.45), rvn), inv_sum);
                fx32 imp_a = fx_mul(j_imp, a->inv_mass);
                fx32 imp_b = fx_mul(j_imp, b->inv_mass);
                a->vx -= fx_mul(nx, imp_a);
                a->vz -= fx_mul(nz, imp_a);
                b->vx += fx_mul(nx, imp_b);
                b->vz += fx_mul(nz, imp_b);

                // Angular spin from off-center bumper contact
                int32_t spin_a = (int32_t)((fx_mul(best_la_x, -nz) - fx_mul(best_la_z, -nx)) *
                                           imp_a >> (FX_SHIFT + 2));
                int32_t spin_b = (int32_t)((fx_mul(best_lb_x, nz) - fx_mul(best_lb_z, nx)) *
                                           imp_b >> (FX_SHIFT + 2));
                if (spin_a > 0x0400) spin_a = 0x0400;
                if (spin_a < -0x0400) spin_a = -0x0400;
                if (spin_b > 0x0400) spin_b = 0x0400;
                if (spin_b < -0x0400) spin_b = -0x0400;
                a->yaw_vel += spin_a;
                b->yaw_vel += spin_b;

                if (-rvn > FX(0.05)) {
                    fx32 hit_x = (a->x + b->x) >> 1;
                    fx32 hit_y = (a->y + b->y) >> 1;
                    fx32 hit_z = (a->z + b->z) >> 1;
                    spawn_sparks(hit_x, hit_y, hit_z, 6);
                    a->vy += FX(0.04);
                    b->vy += FX(0.05);
                    a->pitch -= 0x0400;
                    b->pitch += 0x0500;

                    int32_t dmg_b = (int32_t)(((int64_t)(-rvn) * 160 * a->mass) >> (FX_SHIFT * 2)) + 8;
                    int32_t dmg_a = (int32_t)(((int64_t)(-rvn) * 120 * b->mass) >> (FX_SHIFT * 2)) + 4;
                    b->hp -= dmg_b;
                    a->hp -= dmg_a;
                    if (i == 0) {
                        t->ram_hits++;
                        if (a->hp < 1)
                            a->hp = 1;
                    }
                    if (j > 0 && b->hp <= 0 && !b->wasted) {
                        b->hp = 0;
                        b->wasted = true;
                        b->pitch = 0x1600;
                        t->wasted_count++;
                        char msg[64];
                        snprintf(msg, sizeof(msg), "DRDS|wasted|idx=%d|tot=%lu",
                                 j - 1, (unsigned long)t->wasted_count);
                        log_line(msg);
                    }
                }
            }
        }
    }
}

int main(void)
{
    f3d_arena_init(&perm_arena, perm_memory, sizeof(perm_memory));
    f3d_arena_init(&frame_arena, frame_memory, sizeof(frame_memory));

    // Strict init order: 3D banks A-D + E-G BEFORE Bank H sub-screen console.
    f3d_backend_init();
    f3d_backend_set_vram_banks(F3D_VRAM_A | F3D_VRAM_B | F3D_VRAM_C | F3D_VRAM_D,
                               F3D_VRAM_E | F3D_VRAM_F | F3D_VRAM_G);
    hud_init();

    irqSet(IRQ_VBLANK, on_vblank);
    irqEnable(IRQ_VBLANK);

    f3d_render_config cfg = {
        .clear_color = RGB15(3, 3, 6),
        .clear_transparent = false,
        .w_buffer = false,
        .skip_hw_counts = false,
    };
    f3d_backend_configure(&cfg);
    f3d_backend_set_light((f3d_vec3){ FX(-0.45), FX(-0.78), FX(-0.43) }, RGB15(31, 30, 28));

    int first_mesh = f3d_backend_load_meshes(carma_f3dm_data, carma_f3dm_size, &perm_arena, NULL);
    if (first_mesh < 0)
        fatal("load_meshes");

    // Frietje3D GX_UPLOAD_QUEUE_CAP is 32; keep <= 24 queued at once and feed
    // the rest incrementally as VBlanks drain the queue.
    int next_tex_to_queue = 0;
    while (next_tex_to_queue < CARMA_TEX_COUNT && next_tex_to_queue < 24) {
        if (f3d_backend_queue_texture(carma_textures[next_tex_to_queue].data,
                                      carma_textures[next_tex_to_queue].size,
                                      carma_textures[next_tex_to_queue].placeholder_color) < 0) {
            fatal("queue_texture");
        }
        next_tex_to_queue++;
    }

    fx32 *projection = f3d_arena_alloc(&perm_arena, 16 * sizeof(fx32), 4);
    if (projection == NULL)
        fatal("arena");
    f3d_perspective(F3D_DEG(60), FX(256.0 / 192.0), FX(0.25), FX(120.0), projection);

    reset_cars();
    carma_car_t *player = &cars[0];

    int32_t cam_yaw_offset = 0;
    f3d_orbit_camera camera = {
        .target = { player->x, player->y + FX(0.45), player->z },
        .distance = FX(2.8),
        .yaw = CARMA_SPAWN_YAW,
        .pitch = 0x0700,
    };

    uint32_t cur_cp = 0;
    uint32_t lap = 1;
    uint32_t race_ticks = 0;
    f3d_angle beacon_yaw = 0;

    touchPosition last_touch = { 0 };
    bool was_touching = false;

    volatile dethrace_telemetry_t *t = &dethrace_telemetry;
    t->chunks_total = CARMA_CHUNK_COUNT;
    t->tex_total = CARMA_TEX_COUNT;

    char logbuf[128];
    snprintf(logbuf, sizeof(logbuf),
             "DRDS|boot|chunks=%d|tex=%d|col=%d|cp=%d|f3dm=%lu",
             CARMA_CHUNK_COUNT, CARMA_TEX_COUNT, CARMA_COL_TRI_COUNT,
             CARMA_CHECKPOINT_COUNT, (unsigned long)carma_f3dm_size);
    log_line(logbuf);

    uint32_t next_tick = vblank_count;
    uint32_t frame = 0;

    for (;;) {
        while ((int32_t)(vblank_count - next_tick) < 0) {
            swiWaitForVBlank();
            f3d_backend_service_uploads(UPLOAD_BYTES_VBLANK);
            while (next_tex_to_queue < CARMA_TEX_COUNT &&
                   f3d_backend_tex_stats().pending < 24) {
                if (f3d_backend_queue_texture(
                        carma_textures[next_tex_to_queue].data,
                        carma_textures[next_tex_to_queue].size,
                        carma_textures[next_tex_to_queue].placeholder_color) < 0) {
                    fatal("queue_texture");
                }
                next_tex_to_queue++;
            }
        }
        if (vblank_count - next_tick >= VBLANKS_PER_TICK) {
            t->overruns++;
            next_tick = vblank_count;
        }
        next_tick += VBLANKS_PER_TICK;

        f3d_arena_reset(&frame_arena);

        scanKeys();
        uint32_t held = keysHeld();
        uint32_t down = keysDown();

        if (down & KEY_X) {
            reset_cars();
            camera.yaw = CARMA_SPAWN_YAW;
            cam_yaw_offset = 0;
            t->wasted_count = 0;
        }
        if (down & KEY_SELECT) {
            player->hp = player->max_hp;
            player->yaw_vel = 0;
            player->pitch = 0;
        }

        // Player 2D driving physics (Left = +yaw, Right = -yaw, Y = handbrake drift)
        bool gas = (held & (KEY_UP | KEY_A)) != 0;
        bool brake = (held & (KEY_DOWN | KEY_B)) != 0;
        bool handbrake = (held & KEY_Y) != 0;
        int32_t steer_dir = 0;
        if (held & KEY_LEFT)
            steer_dir += 1;
        if (held & KEY_RIGHT)
            steer_dir -= 1;

        if (step_car_physics(player, gas, brake, handbrake, steer_dir, MAX_FWD_SPEED))
            t->wall_hits++;

        for (int i = 0; i < CARMA_OPP_COUNT; i++)
            update_ai_driver(i, frame);

        resolve_car_collisions(t);

        // Emit smoke on heavily damaged or wasted cars & step particles
        for (int i = 0; i < TOTAL_CARS; i++) {
            const carma_car_t *c = &cars[i];
            if (c->wasted && (frame & 3u) == (uint32_t)i)
                spawn_smoke(c->x, c->y, c->z);
            else if (c->hp < c->max_hp / 2 && (frame & 7u) == (uint32_t)i)
                spawn_smoke(c->x, c->y, c->z);
        }
        step_particles();

        // Checkpoint progress
        const carma_checkpoint_t *cp = &carma_checkpoints[cur_cp];
        int64_t cpdx = (int64_t)cp->x - player->x;
        int64_t cpdz = (int64_t)cp->z - player->z;
        int64_t cpr2 = (int64_t)cp->radius * cp->radius;
        if (cpdx * cpdx + cpdz * cpdz <= cpr2) {
            cur_cp++;
            if (cur_cp >= CARMA_CHECKPOINT_COUNT) {
                cur_cp = 0;
                lap++;
                if (lap > 3)
                    lap = 1;
            }
            snprintf(logbuf, sizeof(logbuf), "DRDS|cp|next=%lu|lap=%lu|ticks=%lu",
                     (unsigned long)cur_cp, (unsigned long)lap, (unsigned long)race_ticks);
            log_line(logbuf);
            cp = &carma_checkpoints[cur_cp];
        }

        // Chase camera + optional L/R/touch orbit offset
        int32_t cam_dpitch = 0;
        bool manual_cam = false;
        if (held & KEY_L) {
            cam_yaw_offset -= CAM_ORBIT_STEP;
            manual_cam = true;
        }
        if (held & KEY_R) {
            cam_yaw_offset += CAM_ORBIT_STEP;
            manual_cam = true;
        }
        if (held & KEY_TOUCH) {
            touchPosition touch;
            touchRead(&touch);
            if (was_touching) {
                cam_yaw_offset -= (touch.px - last_touch.px) * TOUCH_ANGLE_PER_PX;
                cam_dpitch += (touch.py - last_touch.py) * TOUCH_ANGLE_PER_PX;
                manual_cam = true;
            }
            last_touch = touch;
            was_touching = true;
        } else {
            was_touching = false;
        }
        if (!manual_cam && player->v_fwd > FX(0.05))
            cam_yaw_offset -= (cam_yaw_offset >> 4);

        f3d_angle target_cam_yaw = (f3d_angle)(player->yaw + cam_yaw_offset);
        int16_t yaw_diff = (int16_t)(target_cam_yaw - camera.yaw);
        camera.yaw += (f3d_angle)(yaw_diff >> 3);
        camera.target.x = player->x;
        camera.target.y = player->y + FX(0.45);
        camera.target.z = player->z;
        f3d_camera_orbit(&camera, 0, cam_dpitch);

        // Pull camera in if a building wall sits between target and desired eye
        fx32 cp_cos = fx_cos((f3d_angle)camera.pitch);
        fx32 cp_sin = fx_sin((f3d_angle)camera.pitch);
        fx32 horiz = fx_mul(FX(2.8), cp_cos);
        fx32 ex = camera.target.x + fx_mul(horiz, fx_sin(camera.yaw));
        fx32 ey = camera.target.y + fx_mul(FX(2.8), cp_sin);
        fx32 ez = camera.target.z + fx_mul(horiz, fx_cos(camera.yaw));
        fx32 safe_dist = carma_camera_pullin(camera.target.x, camera.target.y, camera.target.z,
                                             ex, ey, ez, FX(2.8));
        camera.distance += (safe_dist - camera.distance) >> 1;

        beacon_yaw += 0x0200;
        race_ticks++;

        // Gather nearby city chunks and sort near-to-far for GX overflow safety
        int cand_count = 0;
        for (int i = 0; i < CARMA_CHUNK_COUNT; i++) {
            int64_t dx = (int64_t)carma_chunks[i].cx - player->x;
            int64_t dz = (int64_t)carma_chunks[i].cz - player->z;
            int64_t d2 = dx * dx + dz * dz;
            if (d2 <= DRAW_RADIUS_SQ) {
                cand_list[cand_count].idx = (uint16_t)i;
                cand_list[cand_count].dist2_shift = (uint32_t)(d2 >> 16);
                cand_count++;
            }
        }
        for (int i = 1; i < cand_count; i++) {
            chunk_cand_t key = cand_list[i];
            int j = i - 1;
            while (j >= 0 && cand_list[j].dist2_shift > key.dist2_shift) {
                cand_list[j + 1] = cand_list[j];
                j--;
            }
            cand_list[j + 1] = key;
        }

        // Render
        fx32 *view = f3d_arena_alloc(&frame_arena, 12 * sizeof(fx32), 4);
        fx32 *model = f3d_arena_alloc(&frame_arena, 12 * sizeof(fx32), 4);
        if (view != NULL && model != NULL) {
            f3d_camera_view_matrix(&camera, view);
            f3d_backend_begin_frame(projection, view);

            // Submit Red Eagle + waypoint arrow + checkpoint beacon + opponents first
            f3d_mat43_rotate_xy(model, (f3d_angle)player->pitch, player->yaw,
                                (f3d_vec3){ player->x, player->y, player->z });
            f3d_backend_draw_mesh(first_mesh + player->mesh_idx, model);

            f3d_angle arrow_yaw = carma_atan2_negz(cp->x - player->x, cp->z - player->z);
            f3d_mat43_rotate_xy(model, 0, arrow_yaw,
                                (f3d_vec3){ player->x, player->y + FX(0.85), player->z });
            f3d_backend_draw_mesh(first_mesh + CARMA_ARROW_MESH, model);

            f3d_mat43_rotate_xy(model, 0, beacon_yaw,
                                (f3d_vec3){ cp->x, cp->y, cp->z });
            f3d_backend_draw_mesh(first_mesh + CARMA_CP_MESH, model);

            uint32_t poly_budget = 434u; // Eagle + arrow + beacon
            for (int i = 1; i < TOTAL_CARS; i++) {
                const carma_car_t *o = &cars[i];
                int64_t odx = (int64_t)o->x - player->x;
                int64_t odz = (int64_t)o->z - player->z;
                if (odx * odx + odz * odz <= DRAW_RADIUS_SQ) {
                    f3d_mat43_rotate_xy(model, (f3d_angle)o->pitch, o->yaw,
                                        (f3d_vec3){ o->x, o->y, o->z });
                    f3d_backend_draw_mesh(first_mesh + o->mesh_idx, model);
                    poly_budget += o->polys;
                }
            }
            for (int i = 0; i < MAX_PARTICLES; i++) {
                const carma_particle_t *p = &particles[i];
                if (p->life == 0)
                    continue;
                mat43_scale_trans(model, FX_ONE, p->x, p->y, p->z);
                f3d_backend_draw_mesh(first_mesh + (p->kind == 0 ? CARMA_SPARK_MESH : CARMA_SMOKE_MESH),
                                      model);
                poly_budget += 8u;
            }
            for (int i = 0; i < cand_count; i++) {
                const carma_chunk_t *c = &carma_chunks[cand_list[i].idx];
                if (poly_budget + c->polys > POLY_BUDGET_SOFT)
                    continue;
                mat43_scale_trans(model, c->scale, c->cx, c->cy, c->cz);
                f3d_backend_draw_mesh(first_mesh + c->mesh_idx, model);
                poly_budget += c->polys;
            }

            f3d_backend_end_frame();
        }

        const f3d_frame_stats *st = f3d_backend_stats();
        f3d_tex_stats ts = f3d_backend_tex_stats();
        f3d_gx_errors err = f3d_backend_errors();

        frame++;
        t->frame = frame;
        t->vblanks = vblank_count;
        t->car_x = player->x;
        t->car_y = player->y;
        t->car_z = player->z;
        t->car_yaw = player->yaw;
        t->cam_yaw = camera.yaw;
        t->cam_pitch = camera.pitch;
        t->chunks_drawn = st->meshes;
        t->chunks_culled = st->culled;
        t->polys_submitted = st->polys;
        t->verts_submitted = st->verts;
        t->gx_polys = st->hw_polys;
        t->gx_verts = st->hw_verts;
        t->dl_words = st->dl_words;
        t->tex_pending = ts.pending;
        t->tex_completed = ts.completed;
        t->tex_vram_used = ts.tex_vram_used;
        t->pal_vram_used = ts.pal_vram_used;
        t->late_uploads = ts.late_uploads;
        t->polys_dropped = err.polys_dropped;
        t->lines_late = err.lines_late;
        t->keys = held;
        t->car_speed = player->v_fwd;
        t->checkpoint = cur_cp;
        t->lap = lap;
        t->grounded = player->grounded ? 1u : 0u;

        hud_draw(t, race_ticks);

        if (frame % 30 == 0) {
            snprintf(logbuf, sizeof(logbuf),
                     "DRDS|tick|f=%lu|cp=%lu|spd=%ld|drawn=%lu|gx=%lu|drop=%lu",
                     (unsigned long)frame, (unsigned long)cur_cp, (long)player->v_fwd,
                     (unsigned long)t->chunks_drawn, (unsigned long)t->gx_polys,
                     (unsigned long)t->polys_dropped);
            log_line(logbuf);
        }
    }
}
