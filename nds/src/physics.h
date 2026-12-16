#ifndef CARMA_PHYSICS_H
#define CARMA_PHYSICS_H

#include <stdbool.h>
#include "fx32.h"

// Sample highest ground triangle <= (y + 1.0) at (x, z), optionally returning its normal.
bool carma_sample_ground(fx32 x, fx32 y, fx32 z, fx32 *out_y,
                         fx32 *out_nx, fx32 *out_ny, fx32 *out_nz);

// Pull camera distance in if any wall blocks the ray from target (tx,ty,tz) to eye (ex,ey,ez).
fx32 carma_camera_pullin(fx32 tx, fx32 ty, fx32 tz, fx32 ex, fx32 ey, fx32 ez, fx32 max_dist);

// Push circle (x, z, radius) out of overlapping wall triangles in [y+0.06, y+0.32].
// Returns true if a wall contact occurred.
bool carma_collide_walls(fx32 *x, fx32 y, fx32 *z, fx32 radius, fx32 *vx, fx32 *vz);

// Two-sphere (front/rear bumper) car-vs-wall collision with deflection and spin kick.
bool carma_collide_car_walls(fx32 *x, fx32 y, fx32 *z, f3d_angle yaw,
                             fx32 *vx, fx32 *vz, int32_t *yaw_vel);

// Integer 64-bit square root.
uint32_t carma_isqrt64(uint64_t n);

// Integer atan2 returning binary angle (0 = -Z, 0x4000 = -X, 0x8000 = +Z, 0xC000 = +X).
f3d_angle carma_atan2_negz(fx32 dx, fx32 dz);

#endif // CARMA_PHYSICS_H
