/* The bridge protocol: its sizes, one of each message, and a mannequin
 * stepped by a trainer over the byte protocol. */
#include "mannequin_bridge.h"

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

/* The bind pose: every joint's quaternion the identity. */
static void IdentityStep (uint8_t *step)
{
	step[0] = MANNEQUIN_BRIDGE_STEP;
	for (int i = 0; i < MANNEQUIN_ACT_DIM; ++i)
		WriteF (step + 1 + (size_t)i * 4, 0);
	for (int j = 0; j < MANNEQUIN_JOINTS; ++j)
		WriteF (step + 1 + (MANNEQUIN_ACT_JOINT (j) + 3) * 4, 1.0f);
}

int main (void)
{
	mannequin_env_t env;
	MannequinEnv_Init (&env, 0, 1.0f / 60.0f);
	assert (env.mannequin.ragdoll.body.particle_count == MANNEQUIN_JOINTS);

	/* The sizes agree with the constants. */
	assert (MannequinBridge_StepRequestSize () == 1 + MANNEQUIN_ACT_DIM * 4);
	assert (MannequinBridge_StepResponseSize () == MANNEQUIN_OBS_DIM * 4 + 1);

	/* INFO. */
	uint8_t	 rsp[1 << 12];
	size_t	 rsp_len = 0;
	uint8_t	 info = MANNEQUIN_BRIDGE_INFO;
	assert (MannequinBridge_Handle (&env, &info, 1, rsp, sizeof (rsp), &rsp_len));
	assert (rsp_len == MannequinBridge_InfoResponseSize () && ReadU32 (rsp) == MANNEQUIN_OBS_DIM && ReadU32 (rsp + 4) == MANNEQUIN_ACT_DIM && ReadU32 (rsp + 8) == MANNEQUIN_JOINTS);
	assert (fabsf (ReadF (rsp + 12) - 1.0f / 60.0f) < 1e-6f && fabsf (ReadF (rsp + 16)) < 1e-6f);

	/* RESET. */
	uint8_t reset = MANNEQUIN_BRIDGE_RESET;
	assert (MannequinBridge_Handle (&env, &reset, 1, rsp, sizeof (rsp), &rsp_len) && rsp_len == 1 && rsp[0] == 1);
	assert (fabsf (env.mannequin.ragdoll.particles[MANNEQUIN_PELVIS].position[2] - 28.5) < 1e-3f);

	/* Step with the bind pose: the mannequin is a free body, so it settles
	 * and falls over, but it stays whole and the observation is finite. */
	uint8_t step[1 + MANNEQUIN_ACT_DIM * 4];
	IdentityStep (step);
	float lowest = 28.5, pelvis_z = 28.5;
	int	  fallen = 0;
	for (int i = 0; i < 120; ++i)
	{
		assert (MannequinBridge_Handle (&env, step, sizeof (step), rsp, sizeof (rsp), &rsp_len));
		assert (rsp_len == MannequinBridge_StepResponseSize ());
		for (int k = 0; k < MANNEQUIN_OBS_DIM; ++k)
			assert (isfinite (ReadF (rsp + (size_t)k * 4)));
		if (rsp[MANNEQUIN_OBS_DIM * 4]) ++fallen;
		for (int j = 0; j < MANNEQUIN_JOINTS; ++j)
			if (env.mannequin.ragdoll.particles[j].position[2] < lowest) lowest = env.mannequin.ragdoll.particles[j].position[2];
		pelvis_z = env.mannequin.ragdoll.particles[MANNEQUIN_PELVIS].position[2];
	}
	printf ("stepped: lowest %.2f, pelvis %.2f, fell %d times, worst link %.2f\n", lowest, pelvis_z, fallen, Mannequin_WorstLink (&env.mannequin));
	assert (lowest >= 0 && fallen == 0 && pelvis_z > 15 && pelvis_z < 30 && Mannequin_WorstLink (&env.mannequin) < 1.0f);

	/* A mannequin whose pelvis is under the fall height is done. */
	env.fall_height = 100.0f;
	uint8_t fallen_msg[1 + MANNEQUIN_ACT_DIM * 4];
	memcpy (fallen_msg, step, sizeof (step));
	assert (MannequinBridge_Handle (&env, fallen_msg, sizeof (fallen_msg), rsp, sizeof (rsp), &rsp_len));
	assert (rsp_len == MannequinBridge_StepResponseSize () && rsp[MANNEQUIN_OBS_DIM * 4] == 1);

	/* A request too short, of no command, or none at all is refused. */
	size_t n = 0;
	assert (!MannequinBridge_Handle (&env, NULL, 1, rsp, sizeof (rsp), &n) && n == 0);
	assert (!MannequinBridge_Handle (&env, (const uint8_t *)step, 4, rsp, sizeof (rsp), &n) && n == 0);
	const uint8_t bad = 0x7f;
	assert (!MannequinBridge_Handle (&env, &bad, 1, rsp, sizeof (rsp), &n) && n == 0);
	assert (MannequinBridge_Handle (NULL, &reset, 1, rsp, sizeof (rsp), &n) == false && n == 0);
	/* CLOSE. */
	uint8_t close = MANNEQUIN_BRIDGE_CLOSE;
	assert (MannequinBridge_Handle (&env, &close, 1, rsp, sizeof (rsp), &rsp_len) && rsp_len == 1 && rsp[0] == 1);

	puts ("PASS: the mannequin bridge");
	return 0;
}
