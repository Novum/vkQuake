/*
This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.
*/
// view_spring.c -- the weapon on a spring. See docs/view-motion.md.

#include "view_spring.h"

#include <math.h>
#include <string.h>

#define VS_PI  3.14159265358979323846f
#define VS_TAU (2.0f * VS_PI)

#define VS_MAX_STEP	 0.1f // longest time one step integrates, so a hitch cannot leap
#define VS_RUN_SPEED 320.0f

// The springs: cycles a second, and damping ratio. The weapon is loose enough
// to wobble; the camera and the field of view settle sooner.
#define VS_GUN_ANGLE_HZ	  3.2f
#define VS_GUN_ANGLE_DAMP 0.38f
#define VS_GUN_MOVE_HZ	  4.0f
#define VS_GUN_MOVE_DAMP  0.5f
#define VS_VIEW_HZ		  5.0f
#define VS_VIEW_DAMP	  0.6f
#define VS_FOV_HZ		  4.0f
#define VS_FOV_DAMP		  0.55f

// How the weapon is left behind by a turn of the view: degrees of lag for each
// degree turned, the roll and the sideways slide that go with a turn, and how
// far behind it may get.
#define VS_LAG		   0.45f
#define VS_LAG_ROLL	   0.12f
#define VS_LAG_SLIDE   0.03f // units a degree
#define VS_MAX_LAG	   14.0f
#define VS_MAX_ROLL	   10.0f
#define VS_MAX_SLIDE   2.0f
#define VS_LARGEST_TURN 60.0f // a turn greater than this in one step is a teleport or a new view, not a turn

// How the weapon trails the player's movement, units at run speed.
#define VS_TRAIL_BACK  0.9f
#define VS_TRAIL_SIDE  1.1f
#define VS_TRAIL_DROP  1.2f
#define VS_RISE_SPEED  270.0f // a jump's take-off
#define VS_MAX_DROP	   1.5f

// Landing: the fall speed that is felt, the one that is felt in full, and what
// it does to the weapon at that.
#define VS_LAND_FELT   100.0f
#define VS_LAND_FULL   600.0f
#define VS_LAND_MOST   1.5f
#define VS_LAND_DROP   2.2f // units
#define VS_LAND_DIP	   6.0f // degrees, nose down

// What a shot does, at its peak: the weapon's nose up, its slide back and up,
// its twist and turn to one side or the other, the camera's own kick and
// lean, and how far the field of view closes in. Degrees and units.
typedef struct
{
	float gun_pitch, gun_back, gun_up, gun_roll, gun_yaw, view_pitch, view_roll, fov;
} vs_kick_t;

static const vs_kick_t vs_kicks[] = {
	[VIEW_WEAPON_LIGHT] = {1.2f, 0.6f, 0.0f, 0.4f, 0.5f, 0.25f, 0.0f, 0.4f},
	[VIEW_WEAPON_HEAVY] = {7.0f, 3.0f, 0.5f, 2.0f, 1.5f, 1.5f, 0.5f, 3.0f},
	[VIEW_WEAPON_SHOTGUN] = {30.0f, 9.0f, 2.0f, 9.0f, 6.0f, 6.0f, 2.5f, 12.0f},
	[VIEW_WEAPON_SUPER_SHOTGUN] = {55.0f, 14.0f, 3.5f, 14.0f, 10.0f, 11.0f, 4.0f, 22.0f},
	[VIEW_WEAPON_PISTOL] = {4.0f, 1.6f, 0.2f, 1.0f, 0.6f, 1.2f, 0.35f, 1.5f},
};

static float VS_Clamp (float value, float low, float high)
{
	return value < low ? low : value > high ? high : value;
}

void ViewSpring_Step (view_spring_t *spring, float target, float frequency, float damping, float dt)
{
	if (!spring || !(dt > 0) || !(frequency > 0) || !isfinite (target)) return;
	if (!isfinite (spring->value) || !isfinite (spring->velocity))
	{
		spring->value = target;
		spring->velocity = 0;
		return;
	}
	const float w = VS_TAU * frequency, x = spring->value - target, v = spring->velocity;
	damping = VS_Clamp (damping, 0.0f, 1.0f);
	if (damping < 0.999f)
	{
		// under-damped: a decaying turn about the target
		const float wd = w * sqrtf (1.0f - damping * damping), decay = expf (-damping * w * dt);
		const float c = cosf (wd * dt), s = sinf (wd * dt);
		spring->value = target + decay * (x * c + (v + damping * w * x) / wd * s);
		spring->velocity = decay * (v * c - (damping * w * v + w * w * x) / wd * s);
	}
	else
	{
		// critically damped: the quickest way back without passing the target
		const float decay = expf (-w * dt), drive = v + w * x;
		spring->value = target + decay * (x + drive * dt);
		spring->velocity = decay * (v - w * drive * dt);
	}
}

void ViewSpring_Kick (view_spring_t *spring, float peak, float frequency, float damping)
{
	if (!spring || !(frequency > 0) || !isfinite (peak)) return;
	const float w = VS_TAU * frequency;
	damping = VS_Clamp (damping, 0.0f, 1.0f);
	// A spring struck at rest with speed v reaches v / w * exp (-gain) at its furthest.
	float gain = 1.0f;
	if (damping < 0.999f)
	{
		const float root = sqrtf (1.0f - damping * damping);
		gain = damping > 0 ? damping / root * atan2f (root, damping) : 0.0f;
	}
	spring->velocity += peak * w * expf (gain);
}

void ViewWeapon_Reset (view_weapon_state_t *state)
{
	if (state) memset (state, 0, sizeof (*state));
}

// One of -1 and 1, and a size from a half to one, that differ from shot to shot.
static float VS_Side (unsigned shot, unsigned salt)
{
	unsigned h = (shot + 1u) * 2654435761u ^ (salt * 0x9e3779b9u);
	h ^= h >> 15;
	h *= 2246822519u;
	h ^= h >> 13;
	const float size = 0.5f + 0.5f * (float)(h & 0xffffu) / 65535.0f;
	return (h & 0x10000u) ? size : -size;
}

void ViewWeapon_Fire (view_weapon_state_t *state, const view_weapon_params_t *params, view_weapon_kind_t kind)
{
	if (!state || !params || (unsigned)kind >= sizeof (vs_kicks) / sizeof (vs_kicks[0])) return;
	const vs_kick_t *kick = &vs_kicks[kind];
	const float		 recoil = isfinite (params->recoil) ? VS_Clamp (params->recoil, 0.0f, 4.0f) : 0.0f;
	const float		 fov = isfinite (params->fov_kick) ? VS_Clamp (params->fov_kick, -4.0f, 4.0f) : 0.0f;
	const unsigned	 shot = state->shots++;
	// positive pitch looks down: a nose that kicks up goes negative
	ViewSpring_Kick (&state->pitch, -kick->gun_pitch * recoil, VS_GUN_ANGLE_HZ, VS_GUN_ANGLE_DAMP);
	ViewSpring_Kick (&state->roll, kick->gun_roll * recoil * VS_Side (shot, 1), VS_GUN_ANGLE_HZ, VS_GUN_ANGLE_DAMP);
	ViewSpring_Kick (&state->yaw, kick->gun_yaw * recoil * VS_Side (shot, 2), VS_GUN_ANGLE_HZ, VS_GUN_ANGLE_DAMP);
	ViewSpring_Kick (&state->forward, -kick->gun_back * recoil, VS_GUN_MOVE_HZ, VS_GUN_MOVE_DAMP);
	ViewSpring_Kick (&state->up, kick->gun_up * recoil, VS_GUN_MOVE_HZ, VS_GUN_MOVE_DAMP);
	ViewSpring_Kick (&state->view_pitch, -kick->view_pitch * recoil, VS_VIEW_HZ, VS_VIEW_DAMP);
	ViewSpring_Kick (&state->view_roll, kick->view_roll * recoil * VS_Side (shot, 3), VS_VIEW_HZ, VS_VIEW_DAMP);
	// the view punches in: a narrower field of view is a closer look
	ViewSpring_Kick (&state->fov, -kick->fov * fov, VS_FOV_HZ, VS_FOV_DAMP);
}

// Leaves a spring behind by `change`, but no further out than `limit`: a turn
// alone never takes it past that, and never pulls back one that a blow has
// thrown further.
static float VS_Lag (float value, float change, float limit)
{
	const float moved = value + change;
	if (fabsf (moved) <= limit || fabsf (moved) <= fabsf (value)) return moved;
	if (fabsf (value) >= limit) return value;
	return moved > 0 ? limit : -limit;
}

static float VS_Turn (float now, float before)
{
	float turn = fmodf (now - before, 360.0f);
	if (turn > 180.0f) turn -= 360.0f;
	if (turn < -180.0f) turn += 360.0f;
	return turn;
}

void ViewWeapon_Step (view_weapon_state_t *state, const view_weapon_params_t *params, const view_weapon_input_t *input)
{
	if (!state || !params || !input) return;
	const float dt = isfinite (input->dt) ? VS_Clamp (input->dt, 0.0f, VS_MAX_STEP) : 0.0f;
	const float sway = input->active && isfinite (params->sway) ? VS_Clamp (params->sway, 0.0f, 4.0f) : 0.0f;
	const bool	aim_known = isfinite (input->view_pitch) && isfinite (input->view_yaw);
	if (state->primed && aim_known && sway > 0)
	{
		// The weapon has weight: when the view turns it stays where it was,
		// and so falls behind by the turn, slides out and leans with it.
		const float yaw = VS_Turn (input->view_yaw, state->last_yaw), pitch = VS_Turn (input->view_pitch, state->last_pitch);
		if (fabsf (yaw) <= VS_LARGEST_TURN && fabsf (pitch) <= VS_LARGEST_TURN)
		{
			state->yaw.value = VS_Lag (state->yaw.value, -yaw * VS_LAG * sway, VS_MAX_LAG);
			state->pitch.value = VS_Lag (state->pitch.value, -pitch * VS_LAG * sway, VS_MAX_LAG);
			state->roll.value = VS_Lag (state->roll.value, yaw * VS_LAG_ROLL * sway, VS_MAX_ROLL);
			state->right.value = VS_Lag (state->right.value, yaw * VS_LAG_SLIDE * sway, VS_MAX_SLIDE);
		}
	}
	if (aim_known)
	{
		state->last_yaw = input->view_yaw;
		state->last_pitch = input->view_pitch;
		state->primed = true;
	}
	// Coming down, it carries on a little after the feet have stopped.
	const float vertical = isfinite (input->vertical_speed) ? input->vertical_speed : 0.0f;
	if (input->on_ground && !state->was_on_ground && sway > 0 && state->last_vertical_speed < -VS_LAND_FELT)
	{
		const float impact = VS_Clamp (-state->last_vertical_speed / VS_LAND_FULL, 0.0f, VS_LAND_MOST) * sway;
		ViewSpring_Kick (&state->up, -VS_LAND_DROP * impact, VS_GUN_MOVE_HZ, VS_GUN_MOVE_DAMP);
		ViewSpring_Kick (&state->pitch, VS_LAND_DIP * impact, VS_GUN_ANGLE_HZ, VS_GUN_ANGLE_DAMP);
	}
	state->was_on_ground = input->on_ground;
	state->last_vertical_speed = vertical;
	// It trails the way the player goes: back when running on, to the side
	// away from a strafe, down on the way up and up on the way down.
	const float forward = isfinite (input->forward_speed) ? VS_Clamp (input->forward_speed / VS_RUN_SPEED, -1.5f, 1.5f) : 0.0f;
	const float side = isfinite (input->right_speed) ? VS_Clamp (input->right_speed / VS_RUN_SPEED, -1.5f, 1.5f) : 0.0f;
	const float rise = input->on_ground ? 0.0f : VS_Clamp (vertical / VS_RISE_SPEED, -VS_MAX_DROP, VS_MAX_DROP);
	ViewSpring_Step (&state->pitch, 0, VS_GUN_ANGLE_HZ, VS_GUN_ANGLE_DAMP, dt);
	ViewSpring_Step (&state->yaw, 0, VS_GUN_ANGLE_HZ, VS_GUN_ANGLE_DAMP, dt);
	ViewSpring_Step (&state->roll, 0, VS_GUN_ANGLE_HZ, VS_GUN_ANGLE_DAMP, dt);
	ViewSpring_Step (&state->forward, -forward * VS_TRAIL_BACK * sway, VS_GUN_MOVE_HZ, VS_GUN_MOVE_DAMP, dt);
	ViewSpring_Step (&state->right, -side * VS_TRAIL_SIDE * sway, VS_GUN_MOVE_HZ, VS_GUN_MOVE_DAMP, dt);
	ViewSpring_Step (&state->up, -rise * VS_TRAIL_DROP * sway, VS_GUN_MOVE_HZ, VS_GUN_MOVE_DAMP, dt);
	ViewSpring_Step (&state->view_pitch, 0, VS_VIEW_HZ, VS_VIEW_DAMP, dt);
	ViewSpring_Step (&state->view_roll, 0, VS_VIEW_HZ, VS_VIEW_DAMP, dt);
	ViewSpring_Step (&state->fov, 0, VS_FOV_HZ, VS_FOV_DAMP, dt);
}

void ViewWeapon_Pose (const view_weapon_state_t *state, view_weapon_pose_t *pose)
{
	if (!pose) return;
	memset (pose, 0, sizeof (*pose));
	if (!state) return;
	pose->gun_pitch = state->pitch.value;
	pose->gun_yaw = state->yaw.value;
	pose->gun_roll = state->roll.value;
	pose->gun_right = state->right.value;
	pose->gun_up = state->up.value;
	pose->gun_forward = state->forward.value;
	pose->view_pitch = state->view_pitch.value;
	pose->view_roll = state->view_roll.value;
	pose->fov = state->fov.value;
}
