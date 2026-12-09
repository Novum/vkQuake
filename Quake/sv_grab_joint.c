/* SPDX-License-Identifier: GPL-2.0-or-later */
/* See sv_grab_joint.h. */
#include "sv_grab_joint.h"

#include <math.h>

sv_grab_apply_t SvGrabJoint_Applies (editor_joint_type_t type)
{
	switch (type)
	{
	case EDITOR_JOINT_REVOLUTE: return SV_GRAB_TORQUE;
	case EDITOR_JOINT_PRISMATIC: return SV_GRAB_FORCE;
	default: return SV_GRAB_NOTHING;
	}
}

float SvGrabJoint_Amount (editor_joint_type_t type, const float pivot[3], const float axis[3], const float held[3], const float pull[3], float strain,
	float strength, sv_grab_apply_t *applies, float *lever_out)
{
	const sv_grab_apply_t kind = SvGrabJoint_Applies (type);
	if (applies) *applies = kind;
	if (lever_out) *lever_out = 0;
	if (kind == SV_GRAB_NOTHING || !(strain > 0) || !(strength > 0)) return 0;
	const float force[3] = {pull[0] * strain * strength, pull[1] * strain * strength, pull[2] * strain * strength};
	if (kind == SV_GRAB_FORCE) return force[0] * axis[0] + force[1] * axis[1] + force[2] * axis[2];
	/* torque: from the axis to the held point, square to the axis */
	float lever[3] = {held[0] - pivot[0], held[1] - pivot[1], held[2] - pivot[2]};
	const float along = lever[0] * axis[0] + lever[1] * axis[1] + lever[2] * axis[2];
	for (int k = 0; k < 3; ++k) lever[k] -= along * axis[k];
	const float arm = sqrtf (lever[0] * lever[0] + lever[1] * lever[1] + lever[2] * lever[2]);
	if (lever_out) *lever_out = arm;
	if (arm < 1.0f) return 0; /* held on the axis: no purchase */
	const float turn[3] = {lever[1] * force[2] - lever[2] * force[1], lever[2] * force[0] - lever[0] * force[2], lever[0] * force[1] - lever[1] * force[0]};
	return turn[0] * axis[0] + turn[1] * axis[1] + turn[2] * axis[2];
}

void SvGrabJoint_Vector (sv_grab_apply_t applies, const float axis[3], float amount, float units_per_metre, float out[3])
{
	float scale = 0;
	if (applies == SV_GRAB_TORQUE && units_per_metre > 0) scale = amount / units_per_metre;
	else if (applies == SV_GRAB_FORCE) scale = amount;
	for (int k = 0; k < 3; ++k) out[k] = axis[k] * scale;
}
