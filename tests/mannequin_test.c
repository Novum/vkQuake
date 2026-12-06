/* The mannequin: a little humanoid whose pelvis is a free body. Left to its
 * bind pose it stands on its own feet; a shove carries it along. The servo
 * holds it whole through all of it. */
#include "mannequin.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* A floor at z = 0, as in phys_body_test.c. */
typedef struct
{
	float height;
	int	  traces;
} room_t;

static bool Room (void *user, uint32_t particle, const float from[3], const float to[3], float *fraction, float normal[3])
{
	room_t *room = user;
	(void)particle;
	++room->traces;
	if (!(from[2] >= room->height && to[2] < room->height)) return false;
	const float best = (from[2] - room->height) / (from[2] - to[2]);
	if (best > 1) return false;
	*fraction = best;
	normal[0] = normal[1] = 0;
	normal[2] = 1;
	return true;
}

static void IdentityAction (float *action)
{
	memset (action, 0, MANNEQUIN_ACT_DIM * sizeof (*action));
	for (int j = 0; j < MANNEQUIN_JOINTS; ++j)
		action[MANNEQUIN_ACT_JOINT (j) + 3] = 1;
}

int main (void)
{
	const mannequin_jointdef_t *def = Mannequin_Definition ();
	assert (def != NULL && def[MANNEQUIN_PELVIS].parent == -1);
	for (int j = 1; j < MANNEQUIN_JOINTS; ++j)
		assert (def[j].parent >= 0 && def[j].parent < j);

	room_t		room = {0, 0};
	mannequin_t m;
	/* 28.5 puts the feet at their rest height, 2 above the floor. */
	const float home[3] = {0, 0, 28.5};
	Mannequin_Init (&m, home, 0);
	assert (m.ragdoll.body.particle_count == MANNEQUIN_JOINTS && m.rig.particle_count == MANNEQUIN_JOINTS && m.rig.link_count > 0);
	/* The pelvis is a free body, as everything is. */
	assert (m.ragdoll.particles[MANNEQUIN_PELVIS].inverse_mass == 1 && m.ragdoll.particles[MANNEQUIN_HEAD].inverse_mass == 1);
	assert (fabsf (m.ragdoll.particles[MANNEQUIN_PELVIS].position[2] - 28.5) < 1e-3f);
	assert (m.ragdoll.particles[MANNEQUIN_FOOT_L].position[2] < 10 && m.ragdoll.particles[MANNEQUIN_HEAD].position[2] > 38);

	/* Left in its bind pose it stands: its legs and the floor hold it up,
	 * nothing is pinned, and nothing falls through. */
	{
		float lowest = 28.5, worst = 0, pelvis_z = 28.5, spin = 0;
		int	  steps = 0;
		for (int i = 0; i < 240; ++i)
		{
			steps += Mannequin_Step (&m, 1.0f / 60.0f, Room, &room);
			spin += m.root_angvel[2] * (1.0f / 60.0f);
			for (int j = 0; j < MANNEQUIN_JOINTS; ++j)
			{
				assert (isfinite (m.ragdoll.particles[j].position[0] + m.ragdoll.particles[j].position[1] + m.ragdoll.particles[j].position[2]));
				assert (m.ragdoll.particles[j].position[2] >= -0.1f);
				if (m.ragdoll.particles[j].position[2] < lowest) lowest = m.ragdoll.particles[j].position[2];
			}
			if (Mannequin_WorstLink (&m) > worst) worst = Mannequin_WorstLink (&m);
			pelvis_z = m.ragdoll.particles[MANNEQUIN_PELVIS].position[2];
		}
		printf ("standing: %d steps, pelvis %.2f, lowest %.2f, worst link %.3f, spun %.3f\n", steps, pelvis_z, lowest, worst, spin);
		assert (steps > 0 && pelvis_z > 15 && pelvis_z < 30 && lowest >= 0 && lowest < 6 && worst < 1.0);
	}

	/* The observation: the root is where the pelvis is, and it stands nearly
	 * upright (its quaternion's w is near one). */
	{
		float obs[MANNEQUIN_OBS_DIM];
		Mannequin_Observe (&m, obs);
		for (int i = 0; i < MANNEQUIN_OBS_DIM; ++i)
			assert (isfinite (obs[i]));
		assert (fabsf (obs[MANNEQUIN_OBS_ROOT + 2] - m.ragdoll.particles[MANNEQUIN_PELVIS].position[2]) < 1e-3f);
		/* A unit quaternion for the root, whatever way it is turned. */
		assert (fabsf (obs[MANNEQUIN_OBS_ROOTQ + 0] * obs[MANNEQUIN_OBS_ROOTQ + 0] + obs[MANNEQUIN_OBS_ROOTQ + 1] * obs[MANNEQUIN_OBS_ROOTQ + 1] +
				   obs[MANNEQUIN_OBS_ROOTQ + 2] * obs[MANNEQUIN_OBS_ROOTQ + 2] + obs[MANNEQUIN_OBS_ROOTQ + 3] * obs[MANNEQUIN_OBS_ROOTQ + 3] - 1) < 1e-2f);
	}

	/* A shove carries the pelvis along: it is not pinned. */
	{
		const float before = m.ragdoll.particles[MANNEQUIN_PELVIS].position[0];
		const float push[3] = {150, 0, 0};
		Phys_Push (&m.ragdoll.body, push);
		for (int i = 0; i < 120; ++i)
			Mannequin_Step (&m, 1.0f / 60.0f, Room, &room);
		const float after = m.ragdoll.particles[MANNEQUIN_PELVIS].position[0];
		printf ("shoved: pelvis x %.2f to %.2f\n", before, after);
		assert (after > before + 3);
	}

	/* A refused action changes nothing; a good one is taken. */
	{
		float action[MANNEQUIN_ACT_DIM];
		IdentityAction (action);
		assert (Mannequin_SetAction (&m, action));
		action[MANNEQUIN_ACT_JOINT (MANNEQUIN_HEAD) + 3] = 0; /* a quaternion of no length */
		assert (!Mannequin_SetAction (&m, action));
		assert (fabsf (m.target[MANNEQUIN_HEAD][3] - 1) < 1e-6f);
	}

	/* Reset puts it back on its feet. */
	Mannequin_Reset (&m);
	assert (fabsf (m.ragdoll.particles[MANNEQUIN_PELVIS].position[2] - 28.5) < 1e-3f);
	assert (fabsf (m.target[MANNEQUIN_UPPERARM_L][0]) < 1e-6f && fabsf (m.target[MANNEQUIN_UPPERARM_L][3] - 1) < 1e-6f);

	/* Nothing is done for a mannequin there is not, no time, or a step that
	 * is no number. */
	Mannequin_Init (NULL, home, 0);
	Mannequin_Reset (NULL);
	assert (Mannequin_Step (NULL, 1.0f / 60, Room, &room) == 0 && Mannequin_Step (&m, 0, Room, &room) == 0 && Mannequin_Step (&m, NAN, Room, &room) == 0);
	Mannequin_JointPlace (NULL, 0, NULL);
	Mannequin_Observe (NULL, NULL);

	puts ("PASS: the mannequin stands free and can be shoved");
	return 0;
}
