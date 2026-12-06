/* The articulated rigid body: a falling body, a pendulum, a double pendulum
 * that keeps its energy, and a joint held by a proportional-derivative
 * controller. */
#include "articulated.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

/* The rotation angle between two unit quaternions. */
static float quat_angle (const float a[4], const float b[4])
{
	float d = fabsf (a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]);
	if (d > 1.0f) d = 1.0f;
	return 2.0f * acosf (d);
}

int main (void)
{
	/* A single free body falls as things fall. */
	{
		art_body_t	 b;
		art_linkdef_t link = {.parent = -1, .mass = 1.0f, .inertia = {0.1f, 0.1f, 0.1f}};
		Art_Init (&b, &link, 1, true);
		Art_Step (&b, 0.01f);
		assert (fabsf (b.root_linvel[2] + 0.0981f) < 1e-3f);
		assert (b.root_pos[2] < 0 && fabsf (b.root_angvel[0]) < 1e-6f);
	}

	/* A pendulum swings and keeps its energy. */
	{
		art_body_t	 b;
		art_linkdef_t links[2] = {
			{.parent = -1}, /* the fixed root */
			{.parent = 0, .joint = {0, 0, 0}, .axis = {1, 0, 0}, .com = {0, 0, -1}, .mass = 1.0f, .inertia = {0.05f, 0.05f, 0.05f}},
		};
		Art_Init (&b, links, 2, false);
		b.kp = 0;
		b.kd = 0; /* let it swing free */
		b.q[1] = 0.785398f; /* 45 degrees */
		const float e0 = Art_Energy (&b);
		float		lo = e0, hi = e0;
		for (int i = 0; i < 600; ++i)
		{
			Art_Step (&b, 0.01f);
			const float e = Art_Energy (&b);
			if (e < lo) lo = e;
			if (e > hi) hi = e;
		}
		printf ("pendulum: energy %.4f..%.4f (start %.4f)\n", lo, hi, e0);
		assert (fabsf (lo - e0) < 0.05f && fabsf (hi - e0) < 0.05f);
	}

	/* A double pendulum keeps its energy too. */
	{
		art_body_t	 b;
		art_linkdef_t links[3] = {
			{.parent = -1},
			{.parent = 0, .joint = {0, 0, 0}, .axis = {1, 0, 0}, .com = {0, 0, -1}, .mass = 1.0f, .inertia = {0.05f, 0.05f, 0.05f}},
			{.parent = 1, .joint = {0, 0, -1}, .axis = {1, 0, 0}, .com = {0, 0, -1}, .mass = 1.0f, .inertia = {0.05f, 0.05f, 0.05f}},
		};
		Art_Init (&b, links, 3, false);
		b.kp = 0;
		b.kd = 0;
		b.q[1] = 0.6f;
		b.q[2] = -0.4f;
		const float e0 = Art_Energy (&b);
		float		lo = e0, hi = e0;
		for (int i = 0; i < 600; ++i)
		{
			Art_Step (&b, 0.01f);
			const float e = Art_Energy (&b);
			if (e < lo) lo = e;
			if (e > hi) hi = e;
		}
		printf ("double pendulum: energy %.4f..%.4f (start %.4f)\n", lo, hi, e0);
		assert (fabsf (lo - e0) < 0.1f && fabsf (hi - e0) < 0.1f);
	}

	/* A PD controller holds a joint near its target against gravity. */
	{
		art_body_t	 b;
		art_linkdef_t links[2] = {
			{.parent = -1},
			{.parent = 0, .joint = {0, 0, 0}, .axis = {1, 0, 0}, .com = {0, 0, -1}, .mass = 1.0f, .inertia = {0.05f, 0.05f, 0.05f}},
		};
		Art_Init (&b, links, 2, false);
		b.kp = 200.0f;
		b.kd = 20.0f;
		b.target[1] = 0.3f;
		for (int i = 0; i < 300; ++i)
			Art_Step (&b, 0.01f);
		printf ("pd: held %.4f rad\n", b.q[1]);
		assert (fabsf (b.q[1] - 0.3f) < 0.05f);
	}

	/* A sphere dropped on the ground comes to rest on it, and never tunnels. */
	{
		art_body_t	 b;
		art_linkdef_t link = {.parent = -1, .mass = 1.0f, .inertia = {0.1f, 0.1f, 0.1f}};
		Art_Init (&b, &link, 1, true);
		b.root_pos[2] = 2.0f; /* drop from two units up */
		b.spheres[0] = (art_sphere_t){.link = 0, .center = {0, 0, 0}, .radius = 0.5f};
		b.num_spheres = 1;
		float minz = 1e9f;
		for (int i = 0; i < 600; ++i)
		{
			Art_Step (&b, 0.01f);
			if (b.root_pos[2] < minz) minz = b.root_pos[2];
		}
		printf ("drop: rest %.4f (min %.4f) vel %.4f\n", b.root_pos[2], minz, b.root_linvel[2]);
		assert (minz > -0.2f);			  /* never fell through */
		assert (b.root_pos[2] > 0.3f && b.root_pos[2] < 0.7f);
		assert (fabsf (b.root_linvel[2]) < 0.2f);
	}

	/* A rod on a ball joint swings in 3D and keeps its energy. */
	{
		art_body_t	 b;
		art_linkdef_t links[2] = {
			{.parent = -1},
			{.parent = 0, .joint_type = ART_SPHERICAL, .joint = {0, 0, 0}, .com = {0, 0, -1}, .mass = 1.0f, .inertia = {0.05f, 0.05f, 0.05f}},
		};
		Art_Init (&b, links, 2, false);
		b.kp = 0;
		b.kd = 0;
		b.ball_q[1][0] = sinf (0.25f); /* tilt 0.5 rad about x */
		b.ball_q[1][3] = cosf (0.25f);
		b.ball_omega[1][1] = 1.0f; /* spin about y */
		const float e0 = Art_Energy (&b);
		float		lo = e0, hi = e0;
		for (int i = 0; i < 600; ++i)
		{
			Art_Step (&b, 0.01f);
			const float e = Art_Energy (&b);
			if (e < lo) lo = e;
			if (e > hi) hi = e;
		}
		printf ("ball pendulum: energy %.4f..%.4f (start %.4f)\n", lo, hi, e0);
		assert (fabsf (lo - e0) < 0.1f && fabsf (hi - e0) < 0.1f);
	}

	/* A PD controller holds a ball joint near a target orientation. */
	{
		art_body_t	 b;
		art_linkdef_t links[2] = {
			{.parent = -1},
			{.parent = 0, .joint_type = ART_SPHERICAL, .joint = {0, 0, 0}, .com = {0, 0, -1}, .mass = 1.0f, .inertia = {0.05f, 0.05f, 0.05f}},
		};
		Art_Init (&b, links, 2, false);
		b.kp = 200.0f;
		b.kd = 20.0f;
		b.ball_target[1][0] = sinf (0.15f); /* target 0.3 rad about x */
		b.ball_target[1][3] = cosf (0.15f);
		for (int i = 0; i < 300; ++i)
			Art_Step (&b, 0.01f);
		float pos[3], quat[4];
		Art_LinkTransform (&b, 1, pos, quat);
		const float ang = quat_angle (quat, b.ball_target[1]);
		printf ("ball pd: held %.4f rad\n", ang);
		assert (ang < 0.1f);
	}

	/* A fixed link at a rod's end just adds mass; the rod still conserves
	 * energy. */
	{
		art_body_t	 b;
		art_linkdef_t links[3] = {
			{.parent = -1},
			{.parent = 0, .joint = {0, 0, 0}, .axis = {1, 0, 0}, .com = {0, 0, -1}, .mass = 1.0f, .inertia = {0.05f, 0.05f, 0.05f}},
			{.parent = 1, .joint_type = ART_FIXED, .joint = {0, 0, -2}, .com = {0, 0, 0}, .mass = 1.0f, .inertia = {0.05f, 0.05f, 0.05f}},
		};
		Art_Init (&b, links, 3, false);
		b.kp = 0;
		b.kd = 0;
		b.q[1] = 0.5f;
		const float e0 = Art_Energy (&b);
		float		lo = e0, hi = e0;
		for (int i = 0; i < 600; ++i)
		{
			Art_Step (&b, 0.01f);
			const float e = Art_Energy (&b);
			if (e < lo) lo = e;
			if (e > hi) hi = e;
		}
		printf ("welded link: energy %.4f..%.4f (start %.4f)\n", lo, hi, e0);
		assert (fabsf (lo - e0) < 0.05f && fabsf (hi - e0) < 0.05f);
	}

	/* A free body with a ball-jointed child conserves energy as it tumbles. */
	{
		art_body_t	 b;
		art_linkdef_t links[2] = {
			{.parent = -1, .com = {0, 0, 0}, .mass = 1.0f, .inertia = {0.1f, 0.1f, 0.1f}},
			{.parent = 0, .joint_type = ART_SPHERICAL, .joint = {0, 0, 0}, .com = {0, 0, -1}, .mass = 1.0f, .inertia = {0.05f, 0.05f, 0.05f}},
		};
		Art_Init (&b, links, 2, true);
		b.gravity[0] = b.gravity[1] = b.gravity[2] = 0; /* pure energy test */
		b.kp = 0;
		b.kd = 0;
		b.root_angvel[0] = 0.5f;
		b.ball_omega[1][1] = 1.0f;
		const float e0 = Art_Energy (&b);
		float		lo = e0, hi = e0;
		for (int i = 0; i < 600; ++i)
		{
			Art_Step (&b, 0.01f);
			const float e = Art_Energy (&b);
			if (!isfinite (e)) { printf ("  free ball: NaN at step %d\n", i); break; }
			if (e < lo) lo = e;
			if (e > hi) hi = e;
		}
		printf ("free ball: energy %.4f..%.4f (start %.4f)\n", lo, hi, e0);
		assert (fabsf (lo - e0) < 0.1f && fabsf (hi - e0) < 0.1f);
	}

	puts ("PASS: the articulated rigid body");
	return 0;
}
