/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Optional torque helper. Implement in phys_box3d.c when ready. */
#ifndef QUIVER_PHYS_BOX3D_TORQUE_H
#define QUIVER_PHYS_BOX3D_TORQUE_H

#include "phys_box3d.h"

/* Apply a world-space torque (N·m) to a body. Returns false if the body is invalid. */
bool PhysB3_ApplyTorque (physb3_t *world, physb3_body_t body, const float torque[3]);

#endif

