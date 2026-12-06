/* The humanoid bridge protocol: its sizes, one of each message, and the
 * humanoid stepped by a trainer over the byte protocol. */
#include "humanoid_bridge.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static uint32_t ReadU32 (const uint8_t *in)
{
	return (uint32_t)in[0] | ((uint32_t)in[1] << 8) | ((uint32_t)in[2] << 16) | ((uint32_t)in[3] << 24);
}

static float ReadF (const uint8_t *in)
{
	uint32_t u = ReadU32 (in);
	float	 f;
	memcpy (&f, &u, sizeof (f));
	return f;
}

static void WriteF (uint8_t *out, float v)
{
	uint32_t u;
	memcpy (&u, &v, sizeof (u));
	out[0] = (uint8_t)u;
	out[1] = (uint8_t)(u >> 8);
	out[2] = (uint8_t)(u >> 16);
	out[3] = (uint8_t)(u >> 24);
}

/* The bind pose: every rotation vector and angle zero. */
static void IdentityStep (uint8_t *step)
{
	step[0] = HUMANOID_BRIDGE_STEP;
	for (int i = 0; i < HUMAN_ACT_DIM; ++i)
		WriteF (step + 1 + (size_t)i * 4, 0);
}

int main (void)
{
	humanoid_env_t env;
	HumanoidEnv_Init (&env, 0, 1.0f / 60.0f);
	assert (env.humanoid.body.num_links == HUMAN_LINKS);

	/* The sizes agree with the constants. */
	assert (HumanoidBridge_StepRequestSize () == 1 + HUMAN_ACT_DIM * 4);
	assert (HumanoidBridge_StepResponseSize () == HUMAN_OBS_DIM * 4 + 1);

	/* INFO. */
	uint8_t rsp[1 << 13];
	size_t	rsp_len = 0;
	uint8_t info = HUMANOID_BRIDGE_INFO;
	assert (HumanoidBridge_Handle (&env, &info, 1, rsp, sizeof (rsp), &rsp_len));
	assert (rsp_len == HumanoidBridge_InfoResponseSize () && ReadU32 (rsp) == HUMAN_OBS_DIM && ReadU32 (rsp + 4) == HUMAN_ACT_DIM && ReadU32 (rsp + 8) == HUMAN_LINKS);
	assert (fabsf (ReadF (rsp + 12) - 1.0f / 60.0f) < 1e-6f && fabsf (ReadF (rsp + 16)) < 1e-6f);

	/* RESET. */
	uint8_t reset = HUMANOID_BRIDGE_RESET;
	assert (HumanoidBridge_Handle (&env, &reset, 1, rsp, sizeof (rsp), &rsp_len) && rsp_len == 1 && rsp[0] == 1);
	assert (fabsf (env.humanoid.body.root_pos[2] - 30.0f) < 1e-3f);

	/* Step with the bind pose: the humanoid stands, the observation finite. */
	uint8_t step[1 + HUMAN_ACT_DIM * 4];
	IdentityStep (step);
	float lowest = 30.0f;
	int	  fallen = 0;
	for (int i = 0; i < 120; ++i)
	{
		assert (HumanoidBridge_Handle (&env, step, sizeof (step), rsp, sizeof (rsp), &rsp_len));
		assert (rsp_len == HumanoidBridge_StepResponseSize ());
		for (int k = 0; k < HUMAN_OBS_DIM; ++k)
			assert (isfinite (ReadF (rsp + (size_t)k * 4)));
		if (rsp[HUMAN_OBS_DIM * 4]) ++fallen;
		if (env.humanoid.body.root_pos[2] < lowest) lowest = env.humanoid.body.root_pos[2];
	}
	printf ("stepped: lowest %.2f, root %.2f, fell %d times\n", lowest, env.humanoid.body.root_pos[2], fallen);
	assert (lowest > 20.0f && fallen == 0);

	/* A humanoid whose pelvis is under the fall height is done. */
	env.fall_height = 100.0f;
	assert (HumanoidBridge_Handle (&env, step, sizeof (step), rsp, sizeof (rsp), &rsp_len));
	assert (rsp_len == HumanoidBridge_StepResponseSize () && rsp[HUMAN_OBS_DIM * 4] == 1);

	/* A request too short, of no command, or none at all is refused. */
	size_t n = 0;
	assert (!HumanoidBridge_Handle (&env, NULL, 1, rsp, sizeof (rsp), &n) && n == 0);
	assert (!HumanoidBridge_Handle (&env, (const uint8_t *)step, 4, rsp, sizeof (rsp), &n) && n == 0);
	const uint8_t bad = 0x7f;
	assert (!HumanoidBridge_Handle (&env, &bad, 1, rsp, sizeof (rsp), &n) && n == 0);
	assert (HumanoidBridge_Handle (NULL, &reset, 1, rsp, sizeof (rsp), &n) == false && n == 0);

	/* CLOSE. */
	uint8_t close = HUMANOID_BRIDGE_CLOSE;
	assert (HumanoidBridge_Handle (&env, &close, 1, rsp, sizeof (rsp), &rsp_len) && rsp_len == 1 && rsp[0] == 1);

	puts ("PASS: the humanoid bridge");
	return 0;
}
