/* The articulated humanoid: it stands on its feet under gravity for several
 * seconds without falling through the ground, sinking away, or tipping over.
 * Without a balancing policy it is an inverted pendulum and eventually tips,
 * so the test covers the window in which it holds. */
#include "articulated_humanoid.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

int main (void)
{
	humanoid_t	h;
	const float root[3] = {0, 0, 30.0f};
	Humanoid_Init (&h, root, 0.0f);

	const float h0 = h.body.root_pos[2];
	float		minz = h0, maxlean = 0.0f;
	for (int i = 0; i < 1000; ++i)
	{
		Humanoid_Step (&h, 0.005f);
		assert (isfinite (h.body.root_pos[2]));
		if (h.body.root_pos[2] < minz) minz = h.body.root_pos[2];
		/* The world z of the pelvis's up axis: 1 - 2(x^2 + y^2). */
		const float zz = 1.0f - 2.0f * (h.body.root_quat[0] * h.body.root_quat[0] + h.body.root_quat[1] * h.body.root_quat[1]);
		const float lean = acosf (zz > 1.0f ? 1.0f : (zz < -1.0f ? -1.0f : zz));
		if (lean > maxlean) maxlean = lean;
		if (i % 200 == 199)
			printf ("  step %d: root_z %.3f lean %.3f\n", i + 1, h.body.root_pos[2], lean);
	}

	printf ("humanoid: root_z %.3f (start %.3f, min %.3f), max lean %.3f rad\n", h.body.root_pos[2], h0, minz, maxlean);
	/* It must not sink or fall, nor tip over, within the window. */
	assert (minz > h0 - 3.0f);
	assert (maxlean < 0.5f);

	/* The knees answer their targets: a deeper bend lowers the body. */
	{
		humanoid_t s;
		Humanoid_Init (&s, root, 0.0f);
		for (int i = 0; i < 200; ++i)
			Humanoid_Step (&s, 0.005f);
		const float before = s.body.root_pos[2];
		Humanoid_SetTargetAngle (&s, HUMAN_SHIN_L, 0.5f);
		Humanoid_SetTargetAngle (&s, HUMAN_SHIN_R, 0.5f);
		for (int i = 0; i < 100; ++i)
			Humanoid_Step (&s, 0.005f);
		printf ("squat: root_z %.3f -> %.3f, knee %.3f rad\n", before, s.body.root_pos[2], s.body.q[HUMAN_SHIN_L]);
		assert (s.body.q[HUMAN_SHIN_L] > 0.3f);		 /* the knee bent */
		assert (s.body.root_pos[2] < before);		 /* the body lowered */
	}

	puts ("PASS: the articulated humanoid stands");
	return 0;
}
