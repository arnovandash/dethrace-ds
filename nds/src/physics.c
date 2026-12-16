#include "physics.h"
#include "carma_assets.h"

static inline fx32 q12_4_to_fx32(int16_t v)
{
    return (fx32)v << 8;
}

bool carma_sample_ground(fx32 x, fx32 y, fx32 z, fx32 *out_y,
                         fx32 *out_nx, fx32 *out_ny, fx32 *out_nz)
{
    bool hit = false;
    fx32 best_y = -0x3FFFFFFF;
    fx32 best_nx = 0, best_ny = FX_ONE, best_nz = 0;
    fx32 max_y = y + FX(1.0);

    for (int ci = 0; ci < CARMA_CHUNK_COUNT; ci++) {
        const carma_chunk_t *c = &carma_chunks[ci];
        if (x < c->min_x || x > c->max_x || z < c->min_z || z > c->max_z)
            continue;

        uint32_t end = c->col_first + c->col_count;
        for (uint32_t ti = c->col_first; ti < end; ti++) {
            const carma_col_tri_t *t = &carma_col_tris[ti];
            if (t->flags != 1)
                continue;

            fx32 x0 = q12_4_to_fx32(t->v[0][0]);
            fx32 z0 = q12_4_to_fx32(t->v[0][2]);
            fx32 x1 = q12_4_to_fx32(t->v[1][0]);
            fx32 z1 = q12_4_to_fx32(t->v[1][2]);
            fx32 x2 = q12_4_to_fx32(t->v[2][0]);
            fx32 z2 = q12_4_to_fx32(t->v[2][2]);

            // Quick triangle XZ AABB reject
            fx32 tminx = x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2);
            fx32 tmaxx = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
            if (x < tminx || x > tmaxx)
                continue;
            fx32 tminz = z0 < z1 ? (z0 < z2 ? z0 : z2) : (z1 < z2 ? z1 : z2);
            fx32 tmaxz = z0 > z1 ? (z0 > z2 ? z0 : z2) : (z1 > z2 ? z1 : z2);
            if (z < tminz || z > tmaxz)
                continue;

            int64_t d0 = (int64_t)(x1 - x0) * (z - z0) - (int64_t)(z1 - z0) * (x - x0);
            int64_t d1 = (int64_t)(x2 - x1) * (z - z1) - (int64_t)(z2 - z1) * (x - x1);
            int64_t d2 = (int64_t)(x0 - x2) * (z - z2) - (int64_t)(z0 - z2) * (x - x2);
            if (!((d0 >= 0 && d1 >= 0 && d2 >= 0) || (d0 <= 0 && d1 <= 0 && d2 <= 0)))
                continue;

            int64_t area = (int64_t)(x1 - x0) * (z2 - z0) - (int64_t)(z1 - z0) * (x2 - x0);
            if (area == 0)
                continue;

            int64_t w0 = (int64_t)(x1 - x) * (z2 - z) - (int64_t)(z1 - z) * (x2 - x);
            int64_t w1 = (int64_t)(x2 - x) * (z0 - z) - (int64_t)(z2 - z) * (x0 - x);
            int64_t w2 = area - w0 - w1;

            fx32 y0 = q12_4_to_fx32(t->v[0][1]);
            fx32 y1 = q12_4_to_fx32(t->v[1][1]);
            fx32 y2 = q12_4_to_fx32(t->v[2][1]);
            fx32 ty = (fx32)((w0 * y0 + w1 * y1 + w2 * y2) / area);

            if (ty <= max_y && ty > best_y) {
                best_y = ty;
                best_nx = ((fx32)t->nx) << 5;
                best_ny = ((fx32)t->ny) << 5;
                best_nz = ((fx32)t->nz) << 5;
                hit = true;
            }
        }
    }

    if (hit) {
        *out_y = best_y;
        if (out_nx) *out_nx = best_nx;
        if (out_ny) *out_ny = best_ny;
        if (out_nz) *out_nz = best_nz;
    }
    return hit;
}

uint32_t carma_isqrt64(uint64_t n)
{
    uint64_t res = 0;
    uint64_t bit = (uint64_t)1 << 62;
    while (bit > n)
        bit >>= 2;
    while (bit != 0) {
        if (n >= res + bit) {
            n -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)res;
}

static void closest_point_seg_xz(fx32 px, fx32 pz, fx32 ax, fx32 az, fx32 bx, fx32 bz,
                                 fx32 *ox, fx32 *oz)
{
    fx32 abx = bx - ax;
    fx32 abz = bz - az;
    int64_t ab2 = (int64_t)abx * abx + (int64_t)abz * abz;
    if (ab2 <= 0) {
        *ox = ax;
        *oz = az;
        return;
    }
    int64_t dot = (int64_t)(px - ax) * abx + (int64_t)(pz - az) * abz;
    if (dot <= 0) {
        *ox = ax;
        *oz = az;
        return;
    }
    if (dot >= ab2) {
        *ox = bx;
        *oz = bz;
        return;
    }
    fx32 t = (fx32)((dot << FX_SHIFT) / ab2);
    *ox = ax + fx_mul(abx, t);
    *oz = az + fx_mul(abz, t);
}

bool carma_collide_walls(fx32 *x, fx32 y, fx32 *z, fx32 radius, fx32 *vx, fx32 *vz)
{
    bool hit = false;
    fx32 cx = *x;
    fx32 cz = *z;
    fx32 y_lo = y + FX(0.06);
    fx32 y_hi = y + FX(0.32);
    int64_t rad2 = (int64_t)radius * radius;

    for (int ci = 0; ci < CARMA_CHUNK_COUNT; ci++) {
        const carma_chunk_t *c = &carma_chunks[ci];
        if (cx + radius < c->min_x || cx - radius > c->max_x ||
            cz + radius < c->min_z || cz - radius > c->max_z)
            continue;

        uint32_t end = c->col_first + c->col_count;
        for (uint32_t ti = c->col_first; ti < end; ti++) {
            const carma_col_tri_t *t = &carma_col_tris[ti];
            if (t->flags != 2)
                continue;

            fx32 y0 = q12_4_to_fx32(t->v[0][1]);
            fx32 y1 = q12_4_to_fx32(t->v[1][1]);
            fx32 y2 = q12_4_to_fx32(t->v[2][1]);
            fx32 tminy = y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2);
            fx32 tmaxy = y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2);
            if (tmaxy < y_lo || tminy > y_hi)
                continue;

            fx32 x0 = q12_4_to_fx32(t->v[0][0]);
            fx32 x1 = q12_4_to_fx32(t->v[1][0]);
            fx32 x2 = q12_4_to_fx32(t->v[2][0]);
            fx32 tminx = x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2);
            fx32 tmaxx = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
            if (cx + radius < tminx || cx - radius > tmaxx)
                continue;

            fx32 z0 = q12_4_to_fx32(t->v[0][2]);
            fx32 z1 = q12_4_to_fx32(t->v[1][2]);
            fx32 z2 = q12_4_to_fx32(t->v[2][2]);
            fx32 tminz = z0 < z1 ? (z0 < z2 ? z0 : z2) : (z1 < z2 ? z1 : z2);
            fx32 tmaxz = z0 > z1 ? (z0 > z2 ? z0 : z2) : (z1 > z2 ? z1 : z2);
            if (cz + radius < tminz || cz - radius > tmaxz)
                continue;

            // Closest point on the 3 triangle edges in XZ
            fx32 qx = x0, qz = z0;
            fx32 sx, sz;
            closest_point_seg_xz(cx, cz, x0, z0, x1, z1, &sx, &sz);
            int64_t d2 = (int64_t)(cx - sx) * (cx - sx) + (int64_t)(cz - sz) * (cz - sz);
            qx = sx; qz = sz;

            closest_point_seg_xz(cx, cz, x1, z1, x2, z2, &sx, &sz);
            int64_t d2_1 = (int64_t)(cx - sx) * (cx - sx) + (int64_t)(cz - sz) * (cz - sz);
            if (d2_1 < d2) {
                d2 = d2_1; qx = sx; qz = sz;
            }

            closest_point_seg_xz(cx, cz, x2, z2, x0, z0, &sx, &sz);
            int64_t d2_2 = (int64_t)(cx - sx) * (cx - sx) + (int64_t)(cz - sz) * (cz - sz);
            if (d2_2 < d2) {
                d2 = d2_2; qx = sx; qz = sz;
            }

            if (d2 > 0 && d2 < rad2) {
                fx32 dist = (fx32)carma_isqrt64((uint64_t)d2);
                if (dist < FX(0.01))
                    dist = FX(0.01);
                fx32 nx = fx_div(cx - qx, dist);
                fx32 nz = fx_div(cz - qz, dist);
                fx32 push = radius - dist;
                cx += fx_mul(nx, push);
                cz += fx_mul(nz, push);
                if (vx && vz) {
                    fx32 vn = fx_mul(*vx, nx) + fx_mul(*vz, nz);
                    if (vn < 0) {
                        *vx -= fx_mul(nx, fx_mul(vn, FX(1.25)));
                        *vz -= fx_mul(nz, fx_mul(vn, FX(1.25)));
                        *vx = fx_mul(*vx, FX(0.94));
                        *vz = fx_mul(*vz, FX(0.94));
                    }
                }
                hit = true;
            }
        }
    }

    *x = cx;
    *z = cz;
    return hit;
}

bool carma_collide_car_walls(fx32 *x, fx32 y, fx32 *z, f3d_angle yaw,
                             fx32 *vx, fx32 *vz, int32_t *yaw_vel)
{
    const fx32 offset = FX(0.24);
    const fx32 radius = FX(0.28);
    fx32 fwd_x = -fx_sin(yaw);
    fx32 fwd_z = -fx_cos(yaw);
    bool hit = false;

    // Front bumper sphere
    fx32 lx = fx_mul(fwd_x, offset);
    fx32 lz = fx_mul(fwd_z, offset);
    fx32 fx_pos = *x + lx;
    fx32 fz_pos = *z + lz;
    if (carma_collide_walls(&fx_pos, y, &fz_pos, radius, vx, vz)) {
        fx32 dx = fx_pos - (*x + lx);
        fx32 dz = fz_pos - (*z + lz);
        *x += dx;
        *z += dz;
        if (yaw_vel) {
            int32_t kick = (int32_t)((fx_mul(lx, dz) - fx_mul(lz, dx)) >> 1);
            if (kick > 0x0300) kick = 0x0300;
            if (kick < -0x0300) kick = -0x0300;
            *yaw_vel += kick;
        }
        hit = true;
    }

    // Rear bumper sphere
    fx32 rx_pos = *x - lx;
    fx32 rz_pos = *z - lz;
    if (carma_collide_walls(&rx_pos, y, &rz_pos, radius, vx, vz)) {
        fx32 dx = rx_pos - (*x - lx);
        fx32 dz = rz_pos - (*z - lz);
        *x += dx;
        *z += dz;
        if (yaw_vel) {
            int32_t kick = (int32_t)((fx_mul(-lx, dz) - fx_mul(-lz, dx)) >> 1);
            if (kick > 0x0300) kick = 0x0300;
            if (kick < -0x0300) kick = -0x0300;
            *yaw_vel += kick;
        }
        hit = true;
    }

    return hit;
}

fx32 carma_camera_pullin(fx32 tx, fx32 ty, fx32 tz, fx32 ex, fx32 ey, fx32 ez, fx32 max_dist)
{
    const fx32 pad = FX(0.35);
    const fx32 min_dist = FX(1.1);

    for (int step = 1; step <= 6; step++) {
        fx32 sx = tx + (fx32)(((int64_t)(ex - tx) * step) / 6);
        fx32 sy = ty + (fx32)(((int64_t)(ey - ty) * step) / 6);
        fx32 sz = tz + (fx32)(((int64_t)(ez - tz) * step) / 6);

        for (int ci = 0; ci < CARMA_CHUNK_COUNT; ci++) {
            const carma_chunk_t *c = &carma_chunks[ci];
            if (sx + pad < c->min_x || sx - pad > c->max_x ||
                sz + pad < c->min_z || sz - pad > c->max_z)
                continue;

            uint32_t end = c->col_first + c->col_count;
            for (uint32_t ti = c->col_first; ti < end; ti++) {
                const carma_col_tri_t *t = &carma_col_tris[ti];
                if (t->flags != 2)
                    continue;

                fx32 y0 = q12_4_to_fx32(t->v[0][1]);
                fx32 y1 = q12_4_to_fx32(t->v[1][1]);
                fx32 y2 = q12_4_to_fx32(t->v[2][1]);
                fx32 tminy = y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2);
                fx32 tmaxy = y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2);
                if (sy < tminy || sy > tmaxy)
                    continue;

                fx32 x0 = q12_4_to_fx32(t->v[0][0]);
                fx32 x1 = q12_4_to_fx32(t->v[1][0]);
                fx32 x2 = q12_4_to_fx32(t->v[2][0]);
                fx32 tminx = x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2);
                fx32 tmaxx = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
                if (sx + pad < tminx || sx - pad > tmaxx)
                    continue;

                fx32 z0 = q12_4_to_fx32(t->v[0][2]);
                fx32 z1 = q12_4_to_fx32(t->v[1][2]);
                fx32 z2 = q12_4_to_fx32(t->v[2][2]);
                fx32 tminz = z0 < z1 ? (z0 < z2 ? z0 : z2) : (z1 < z2 ? z1 : z2);
                fx32 tmaxz = z0 > z1 ? (z0 > z2 ? z0 : z2) : (z1 > z2 ? z1 : z2);
                if (sz + pad < tminz || sz - pad > tmaxz)
                    continue;

                fx32 nx = ((fx32)t->nx) << 5;
                fx32 nz = ((fx32)t->nz) << 5;
                fx32 dist = (fx32)(((int64_t)(sx - x0) * nx + (int64_t)(sz - z0) * nz) >> FX_SHIFT);
                if (dist < 0)
                    dist = -dist;
                if (dist < pad) {
                    fx32 d = (fx32)(((int64_t)max_dist * (step - 1)) / 6);
                    return d < min_dist ? min_dist : d;
                }
            }
        }
    }
    return max_dist;
}

f3d_angle carma_atan2_negz(fx32 dx, fx32 dz)
{
    // Target direction is (dx, dz); yaw=0 points along (0, -1), +yaw turns left (-X).
    // Map to angle where -sin(yaw) ~ dx, -cos(yaw) ~ dz => atan2(-dx, -dz).
    int64_t x = -dx;
    int64_t y = -dz;
    if (x == 0 && y == 0)
        return 0;

    int64_t ax = x < 0 ? -x : x;
    int64_t ay = y < 0 ? -y : y;
    // Octant approximation: angle in [0, 0x2000] = min(ax,ay)/max(ax,ay) * 0x2000
    int32_t ratio = (ax > ay) ? (int32_t)((ay << 13) / ax) : (int32_t)((ax << 13) / ay);
    int32_t a;
    if (ax >= ay) {
        a = 0x4000 - ratio;
    } else {
        a = ratio;
    }
    if (y < 0)
        a = 0x8000 - a;
    if (x < 0)
        a = -a;
    return (f3d_angle)a;
}
