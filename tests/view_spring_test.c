/* The weapon on a spring: the spring itself, exact at any frame rate; blows
 * that reach the peak asked of them; the weapon left behind by a turn,
 * trailing movement and dipping on landing; and what firing does. */
#include "view_spring.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static view_weapon_params_t Defaults (void)
{
	view_weapon_params_t params = {.sway = 1.0f, .recoil = 1.0f, .fov_kick = 1.0f};
	return params;
}

static view_weapon_input_t Standing (float dt)
{
	view_weapon_input_t input = {.dt = dt, .on_ground = true, .active = true};
	return input;
}

/* Runs for a while with nothing changing, and reports the furthest each way the picked value went. */
static void Settle (view_weapon_state_t *state, const view_weapon_params_t *params, view_weapon_input_t input, float seconds, float dt, float *low, float *high,
	float (*pick) (const view_weapon_pose_t *))
{
	input.dt = dt;
	for (float t = 0; t < seconds; t += dt)
	{
		ViewWeapon_Step (state, params, &input);
		view_weapon_pose_t pose;
		ViewWeapon_Pose (state, &pose);
		if (pick)
		{
			const float value = pick (&pose);
			if (low && value < *low) *low = value;
			if (high && value > *high) *high = value;
		}
	}
}

static float GunPitch (const view_weapon_pose_t *p) { return p->gun_pitch; }
static float GunYaw (const view_weapon_pose_t *p) { return p->gun_yaw; }
static float GunForward (const view_weapon_pose_t *p) { return p->gun_forward; }
static float GunUp (const view_weapon_pose_t *p) { return p->gun_up; }
static float ViewPitch (const view_weapon_pose_t *p) { return p->view_pitch; }
static float Fov (const view_weapon_pose_t *p) { return p->fov; }

static bool Finite (const view_weapon_pose_t *p)
{
	return isfinite (p->gun_pitch) && isfinite (p->gun_yaw) && isfinite (p->gun_roll) && isfinite (p->gun_right) && isfinite (p->gun_up) && isfinite (p->gun_forward) &&
		   isfinite (p->view_pitch) && isfinite (p->view_roll) && isfinite (p->fov);
}

static float Largest (const view_weapon_pose_t *p)
{
	const float values[] = {p->gun_pitch, p->gun_yaw, p->gun_roll, p->gun_right, p->gun_up, p->gun_forward, p->view_pitch, p->view_roll, p->fov};
	float		most = 0;
	for (unsigned i = 0; i < sizeof (values) / sizeof (values[0]); ++i)
		if (fabsf (values[i]) > most) most = fabsf (values[i]);
	return most;
}

int main (void)
{
	/* A spring let go away from its target goes to it. Loosely damped it goes
	 * past and comes back; damped to the limit it never passes. */
	for (int critical = 0; critical < 2; ++critical)
	{
		const float	  damping = critical ? 1.0f : 0.4f;
		view_spring_t spring = {10, 0};
		float		  lowest = 10;
		for (int i = 0; i < 3000; ++i)
		{
			ViewSpring_Step (&spring, 2, 3, damping, 0.001f);
			if (spring.value < lowest) lowest = spring.value;
		}
		assert (fabsf (spring.value - 2) < 1e-3f && fabsf (spring.velocity) < 1e-2f);
		assert (critical ? lowest > 2 - 1e-4f : lowest < 1 && lowest > -1);
		/* However the time is cut up, the spring is in the same place after it. */
		view_spring_t once = {10, -40}, many = {10, -40}, uneven = {10, -40};
		ViewSpring_Step (&once, 2, 3, damping, 0.5f);
		for (int i = 0; i < 500; ++i) ViewSpring_Step (&many, 2, 3, damping, 0.001f);
		ViewSpring_Step (&uneven, 2, 3, damping, 0.37f);
		ViewSpring_Step (&uneven, 2, 3, damping, 0.13f);
		assert (fabsf (once.value - many.value) < 2e-3f && fabsf (once.velocity - many.velocity) < 5e-2f);
		assert (fabsf (once.value - uneven.value) < 1e-4f && fabsf (once.velocity - uneven.velocity) < 1e-3f);
	}
	/* No time, no spring, or a target that is no number: nothing happens. A
	 * spring that has come to hold no number is put at its target. */
	{
		view_spring_t spring = {3, 4};
		ViewSpring_Step (&spring, 0, 3, 0.5f, 0);
		ViewSpring_Step (&spring, 0, 0, 0.5f, 0.1f);
		ViewSpring_Step (&spring, NAN, 3, 0.5f, 0.1f);
		ViewSpring_Step (NULL, 0, 3, 0.5f, 0.1f);
		assert (spring.value == 3 && spring.velocity == 4);
		spring.value = NAN;
		ViewSpring_Step (&spring, 7, 3, 0.5f, 0.1f);
		assert (spring.value == 7 && spring.velocity == 0);
	}
	/* A blow carries a spring at rest out to the peak asked for and no
	 * further, whatever its damping; a second blow adds to the first. */
	{
		const float dampings[] = {0.0f, 0.2f, 0.55f, 0.9f, 1.0f};
		for (unsigned d = 0; d < sizeof (dampings) / sizeof (dampings[0]); ++d)
		{
			view_spring_t spring = {0, 0}, twice = {0, 0};
			ViewSpring_Kick (&spring, -12, 4, dampings[d]);
			ViewSpring_Kick (&twice, -12, 4, dampings[d]);
			ViewSpring_Kick (&twice, -12, 4, dampings[d]);
			float furthest = 0, furthest_twice = 0;
			for (int i = 0; i < 20000; ++i)
			{
				ViewSpring_Step (&spring, 0, 4, dampings[d], 0.0001f);
				ViewSpring_Step (&twice, 0, 4, dampings[d], 0.0001f);
				if (spring.value < furthest) furthest = spring.value;
				if (twice.value < furthest_twice) furthest_twice = twice.value;
			}
			assert (fabsf (furthest + 12) < 0.03f && fabsf (furthest_twice + 24) < 0.06f);
		}
		view_spring_t still = {0, 0};
		ViewSpring_Kick (&still, NAN, 4, 0.5f);
		ViewSpring_Kick (&still, 5, 0, 0.5f);
		assert (still.velocity == 0);
	}

	const view_weapon_params_t params = Defaults ();
	view_weapon_state_t		   state;
	view_weapon_pose_t		   pose;
	/* Standing and looking one way, the weapon is where it always was. */
	ViewWeapon_Reset (&state);
	Settle (&state, &params, Standing (0), 2, 0.01f, NULL, NULL, NULL);
	ViewWeapon_Pose (&state, &pose);
	assert (Largest (&pose) == 0);

	/* The view turns 10 degrees to the left in a step: the weapon is left
	 * behind to the right by 4.5, leaning and sliding with the turn. Then it
	 * comes after, swings past the middle and settles. */
	{
		view_weapon_input_t input = Standing (0.01f);
		input.view_yaw = 10;
		ViewWeapon_Step (&state, &params, &input);
		ViewWeapon_Pose (&state, &pose);
		assert (pose.gun_yaw < -3.5f && pose.gun_yaw > -4.6f && pose.gun_roll > 0.9f && pose.gun_right > 0.2f && pose.gun_pitch == 0);
		float low = 0, high = 0;
		Settle (&state, &params, input, 4, 0.01f, &low, &high, GunYaw);
		ViewWeapon_Pose (&state, &pose);
		assert (high > 0.5f && high < 3 && Largest (&pose) < 0.01f);
		/* Looking down leaves it up; across the turn from 359 to 1 it is a turn of 2. */
		input.view_pitch = 8;
		ViewWeapon_Step (&state, &params, &input);
		ViewWeapon_Pose (&state, &pose);
		assert (pose.gun_pitch < -2.8f && pose.gun_pitch > -3.7f);
		Settle (&state, &params, input, 4, 0.01f, NULL, NULL, NULL);
		input.view_yaw = 359;
		ViewWeapon_Step (&state, &params, &input);
		Settle (&state, &params, input, 4, 0.01f, NULL, NULL, NULL);
		input.view_yaw = 1;
		ViewWeapon_Step (&state, &params, &input);
		ViewWeapon_Pose (&state, &pose);
		assert (pose.gun_yaw < -0.7f && pose.gun_yaw > -0.95f);
		Settle (&state, &params, input, 4, 0.01f, NULL, NULL, NULL);
		/* However fast the view spins, the weapon is no further behind than 14 degrees. */
		for (int i = 0; i < 40; ++i)
		{
			input.view_yaw += 30;
			ViewWeapon_Step (&state, &params, &input);
			ViewWeapon_Pose (&state, &pose);
			assert (pose.gun_yaw >= -14.001f && pose.gun_roll <= 10.001f && pose.gun_right <= 2.2f);
		}
		assert (pose.gun_yaw < -10);
		Settle (&state, &params, input, 5, 0.01f, NULL, NULL, NULL);
		/* A view that is suddenly somewhere else has not turned: a teleport, a new level. */
		input.view_yaw += 170;
		input.view_pitch = -70;
		ViewWeapon_Step (&state, &params, &input);
		ViewWeapon_Pose (&state, &pose);
		assert (Largest (&pose) < 0.01f);
		/* With no sway asked for, or while the view is not the player's own, it is not left behind. */
		view_weapon_params_t rigid = params;
		rigid.sway = 0;
		input.view_yaw += 10;
		ViewWeapon_Step (&state, &rigid, &input);
		ViewWeapon_Pose (&state, &pose);
		assert (Largest (&pose) < 0.01f);
		input.active = false;
		input.view_yaw += 10;
		ViewWeapon_Step (&state, &params, &input);
		ViewWeapon_Pose (&state, &pose);
		assert (Largest (&pose) < 0.01f);
	}

	/* It trails the player: back when running forward, away from a strafe,
	 * down on the way up; and comes back when the player stops. */
	{
		ViewWeapon_Reset (&state);
		view_weapon_input_t input = Standing (0.01f);
		input.forward_speed = 320;
		input.right_speed = 320;
		Settle (&state, &params, input, 3, 0.01f, NULL, NULL, NULL);
		ViewWeapon_Pose (&state, &pose);
		assert (fabsf (pose.gun_forward + 0.9f) < 0.01f && fabsf (pose.gun_right + 1.1f) < 0.01f && fabsf (pose.gun_up) < 0.01f);
		input.forward_speed = -160;
		input.right_speed = 0;
		input.on_ground = false;
		input.vertical_speed = 270;
		Settle (&state, &params, input, 3, 0.01f, NULL, NULL, NULL);
		ViewWeapon_Pose (&state, &pose);
		assert (fabsf (pose.gun_forward - 0.45f) < 0.01f && fabsf (pose.gun_right) < 0.01f && fabsf (pose.gun_up + 1.2f) < 0.01f);
		/* Landing from a fall, the weapon carries on down and its nose dips, and then it is still. */
		input.vertical_speed = -600;
		Settle (&state, &params, input, 0.5f, 0.01f, NULL, NULL, NULL);
		input = Standing (0.01f);
		float low = 0, high = 0, nose = 0;
		ViewWeapon_Step (&state, &params, &input);
		Settle (&state, &params, input, 3, 0.005f, &low, &high, GunUp);
		/* From 1.8 above its place, where falling held it, to well below it. */
		assert (low < -1.2f && low > -2.3f);
		ViewWeapon_Reset (&state);
		input.on_ground = false;
		input.vertical_speed = -600;
		Settle (&state, &params, input, 0.3f, 0.01f, NULL, NULL, NULL);
		input = Standing (0.01f);
		Settle (&state, &params, input, 3, 0.005f, NULL, &nose, GunPitch);
		ViewWeapon_Pose (&state, &pose);
		assert (nose > 5.5f && nose < 6.5f && Largest (&pose) < 0.01f);
		/* Stepping off a kerb is not a landing. */
		ViewWeapon_Reset (&state);
		input.on_ground = false;
		input.vertical_speed = -60;
		Settle (&state, &params, input, 0.1f, 0.01f, NULL, NULL, NULL);
		ViewWeapon_Pose (&state, &pose);
		const float before = pose.gun_pitch;
		input = Standing (0.01f);
		nose = 0;
		Settle (&state, &params, input, 1, 0.005f, NULL, &nose, GunPitch);
		assert (before == 0 && nose < 0.01f);
	}

	/* Firing. A shotgun throws its nose up 30 degrees and itself back 9
	 * units, kicks the camera up 6 degrees and closes the field of view in
	 * by 12; the double-barrelled one does all of it harder, a nail hardly
	 * at all. Everything is back where it was a few seconds on. */
	{
		const struct
		{
			view_weapon_kind_t kind;
			float			   nose, back, camera, fov;
		} expected[] = {
			{VIEW_WEAPON_LIGHT, 1.2f, 0.6f, 0.25f, 0.4f},
			{VIEW_WEAPON_HEAVY, 7, 3, 1.5f, 3},
			{VIEW_WEAPON_SHOTGUN, 30, 9, 6, 12},
			{VIEW_WEAPON_SUPER_SHOTGUN, 55, 14, 11, 22},
			{VIEW_WEAPON_PISTOL, 4, 1.6f, 1.2f, 1.5f},
		};
		for (unsigned i = 0; i < sizeof (expected) / sizeof (expected[0]); ++i)
		{
			float nose = 0, back = 0, camera = 0, fov = 0, unused = 0;
			for (int which = 0; which < 4; ++which)
			{
				ViewWeapon_Reset (&state);
				ViewWeapon_Fire (&state, &params, expected[i].kind);
				ViewWeapon_Pose (&state, &pose);
				assert (Largest (&pose) == 0); /* a blow is a speed: nothing has moved yet */
				Settle (&state, &params, Standing (0), 5, 0.001f, which == 0 ? &nose : which == 1 ? &back : which == 2 ? &camera : &fov, &unused,
					which == 0 ? GunPitch : which == 1 ? GunForward : which == 2 ? ViewPitch : Fov);
				ViewWeapon_Pose (&state, &pose);
				assert (Largest (&pose) < 0.01f);
			}
			assert (fabsf (nose + expected[i].nose) < expected[i].nose * 0.01f && fabsf (back + expected[i].back) < expected[i].back * 0.01f);
			assert (fabsf (camera + expected[i].camera) < expected[i].camera * 0.01f && fabsf (fov + expected[i].fov) < expected[i].fov * 0.01f);
		}
		/* Twice the recoil is twice the throw; none is none, though the field
		 * of view still closes in; with none of that asked for it does not
		 * move, and with less than none it opens out instead. */
		view_weapon_params_t hard = params, none = params, narrow = params;
		hard.recoil = 2;
		none.recoil = 0;
		narrow.fov_kick = 0;
		float nose = 0, fov = 0;
		ViewWeapon_Reset (&state);
		ViewWeapon_Fire (&state, &hard, VIEW_WEAPON_SHOTGUN);
		Settle (&state, &hard, Standing (0), 2, 0.001f, &nose, NULL, GunPitch);
		assert (fabsf (nose + 60) < 0.6f);
		ViewWeapon_Reset (&state);
		ViewWeapon_Fire (&state, &none, VIEW_WEAPON_SHOTGUN);
		nose = 0;
		Settle (&state, &none, Standing (0), 2, 0.001f, &nose, NULL, GunPitch);
		ViewWeapon_Reset (&state);
		ViewWeapon_Fire (&state, &none, VIEW_WEAPON_SHOTGUN);
		Settle (&state, &none, Standing (0), 2, 0.001f, &fov, NULL, Fov);
		assert (nose == 0 && fabsf (fov + 12) < 0.2f);
		ViewWeapon_Reset (&state);
		ViewWeapon_Fire (&state, &narrow, VIEW_WEAPON_SUPER_SHOTGUN);
		fov = 0;
		float narrowest = 0;
		Settle (&state, &narrow, Standing (0), 2, 0.001f, &narrowest, &fov, Fov);
		assert (fov == 0 && narrowest == 0);
		view_weapon_params_t outward = params;
		outward.fov_kick = -1;
		ViewWeapon_Reset (&state);
		ViewWeapon_Fire (&state, &outward, VIEW_WEAPON_SHOTGUN);
		Settle (&state, &outward, Standing (0), 2, 0.001f, NULL, &fov, Fov);
		assert (fabsf (fov - 12) < 0.2f);
		/* Shot after shot, the weapon is thrown now to one side and now to the other. */
		int left = 0, right = 0;
		for (int shot = 0; shot < 32; ++shot)
		{
			const unsigned shots = state.shots;
			ViewWeapon_Reset (&state);
			state.shots = shots;
			ViewWeapon_Fire (&state, &params, VIEW_WEAPON_SHOTGUN);
			assert (state.shots == shots + 1 && state.roll.velocity != 0 && state.pitch.velocity < 0);
			if (state.roll.velocity < 0) ++left;
			else
				++right;
		}
		assert (left >= 8 && right >= 8);
		/* A turn of the view does not hold back a weapon its own recoil has
		 * thrown further than a turn could: the nose still gets to 55. */
		{
			ViewWeapon_Reset (&state);
			view_weapon_input_t input = Standing (0.001f);
			ViewWeapon_Step (&state, &params, &input);
			ViewWeapon_Fire (&state, &params, VIEW_WEAPON_SUPER_SHOTGUN);
			float furthest = 0;
			for (int i = 0; i < 2000; ++i)
			{
				input.view_pitch += 0.002f; /* looking slowly down, which leaves the nose up */
				ViewWeapon_Step (&state, &params, &input);
				if (state.pitch.value < furthest) furthest = state.pitch.value;
			}
			assert (furthest < -54.5f && furthest > -57);
		}
		/* A kind there is none of does nothing. */
		ViewWeapon_Reset (&state);
		ViewWeapon_Fire (&state, &params, (view_weapon_kind_t)99);
		ViewWeapon_Fire (NULL, &params, VIEW_WEAPON_SHOTGUN);
		ViewWeapon_Fire (&state, NULL, VIEW_WEAPON_SHOTGUN);
		assert (state.shots == 0 && state.pitch.velocity == 0);
	}

	/* The same shot, turn and run look the same at 30 frames a second as at 240. */
	{
		view_weapon_pose_t slow, fast;
		for (int rate = 0; rate < 2; ++rate)
		{
			const float dt = rate ? 1.0f / 240 : 1.0f / 30;
			ViewWeapon_Reset (&state);
			view_weapon_input_t input = Standing (dt);
			ViewWeapon_Step (&state, &params, &input);
			ViewWeapon_Fire (&state, &params, VIEW_WEAPON_SUPER_SHOTGUN);
			input.view_yaw = 12;
			input.forward_speed = 300;
			for (int i = 0; i < (rate ? 96 : 12); ++i) ViewWeapon_Step (&state, &params, &input);
			ViewWeapon_Pose (&state, rate ? &fast : &slow);
		}
		assert (fabsf (slow.gun_pitch - fast.gun_pitch) < 0.05f && fabsf (slow.gun_yaw - fast.gun_yaw) < 0.05f && fabsf (slow.fov - fast.fov) < 0.05f);
		assert (fabsf (slow.gun_forward - fast.gun_forward) < 0.02f && fabsf (slow.view_pitch - fast.view_pitch) < 0.02f && fabsf (slow.gun_pitch) > 1);
	}

	/* A hitch of a second moves the springs a tenth of one, and nothing that is no number gets in. */
	{
		ViewWeapon_Reset (&state);
		ViewWeapon_Fire (&state, &params, VIEW_WEAPON_SHOTGUN);
		view_weapon_state_t hitch = state;
		view_weapon_input_t input = Standing (1.0f);
		ViewWeapon_Step (&hitch, &params, &input);
		input.dt = 0.1f;
		ViewWeapon_Step (&state, &params, &input);
		assert (hitch.pitch.value == state.pitch.value && hitch.fov.value == state.fov.value);
		input.dt = NAN;
		input.view_yaw = NAN;
		input.forward_speed = INFINITY;
		input.vertical_speed = NAN;
		ViewWeapon_Step (&state, &params, &input);
		view_weapon_params_t odd = {NAN, NAN, NAN};
		ViewWeapon_Fire (&state, &odd, VIEW_WEAPON_SHOTGUN);
		input = Standing (0.01f);
		ViewWeapon_Step (&state, &odd, &input);
		ViewWeapon_Pose (&state, &pose);
		assert (Finite (&pose));
		ViewWeapon_Step (NULL, &params, &input);
		ViewWeapon_Step (&state, NULL, &input);
		ViewWeapon_Step (&state, &params, NULL);
		ViewWeapon_Pose (NULL, &pose);
		assert (Largest (&pose) == 0);
		ViewWeapon_Pose (&state, NULL);
		ViewWeapon_Reset (NULL);
	}
	puts ("PASS: the weapon on a spring");
	return 0;
}
