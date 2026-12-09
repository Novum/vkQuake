/* What a grab does by joint type: a torque, a force along the axis, or
 * nothing. The pure parts of sv_grab.c. */
#include "sv_grab_joint.h"

#include <math.h>
#include <stdio.h>

static int failures;
#define CHECK(cond, ...)                                 \
	do                                                   \
	{                                                    \
		if (!(cond))                                     \
		{                                                \
			++failures;                                  \
			printf ("FAIL %s:%d: ", __FILE__, __LINE__); \
			printf (__VA_ARGS__);                        \
			printf ("\n");                               \
		}                                                \
	} while (0)

#define NEAR(a, b) (fabsf ((a) - (b)) < 1e-3f)

static void TestApplies (void)
{
	CHECK (SvGrabJoint_Applies (EDITOR_JOINT_REVOLUTE) == SV_GRAB_TORQUE, "a hinge takes a torque");
	CHECK (SvGrabJoint_Applies (EDITOR_JOINT_PRISMATIC) == SV_GRAB_FORCE, "a slider takes a force");
	CHECK (SvGrabJoint_Applies (EDITOR_JOINT_FIXED) == SV_GRAB_NOTHING, "a fixed joint takes nothing");
	CHECK (SvGrabJoint_Applies ((editor_joint_type_t)99) == SV_GRAB_NOTHING, "an unknown joint takes nothing");
}

static void TestAmounts (void)
{
	const float pivot[3] = {0, 0, 0}, z[3] = {0, 0, 1}, x[3] = {1, 0, 0};
	const float held[3] = {32, 0, 0}; /* a lever of 32 units from the z axis */
	const float toward_y[3] = {0, 1, 0}, toward_neg_y[3] = {0, -1, 0}, toward_x[3] = {1, 0, 0};
	sv_grab_apply_t applies;
	float			lever;

	/* revolute: torque = lever x force, about the axis: 32 units x 100 N */
	float t = SvGrabJoint_Amount (EDITOR_JOINT_REVOLUTE, pivot, z, held, toward_y, 0.5f, 200, &applies, &lever);
	CHECK (applies == SV_GRAB_TORQUE && NEAR (lever, 32) && NEAR (t, 3200), "hinge torque %.3f, lever %.3f", t, lever);
	t = SvGrabJoint_Amount (EDITOR_JOINT_REVOLUTE, pivot, z, held, toward_neg_y, 0.5f, 200, &applies, NULL);
	CHECK (NEAR (t, -3200), "pulled the other way, the other way round: %.3f", t);
	t = SvGrabJoint_Amount (EDITOR_JOINT_REVOLUTE, pivot, z, held, toward_x, 1, 200, &applies, NULL);
	CHECK (NEAR (t, 0), "pulled along the lever there is no torque: %.3f", t);
	const float on_axis[3] = {0, 0, 20};
	t = SvGrabJoint_Amount (EDITOR_JOINT_REVOLUTE, pivot, z, on_axis, toward_y, 1, 200, &applies, &lever);
	CHECK (t == 0 && lever < 1, "held on the axis, no purchase");

	/* prismatic: the part of the pull along the axis, in newtons, whatever the lever */
	t = SvGrabJoint_Amount (EDITOR_JOINT_PRISMATIC, pivot, x, held, toward_x, 0.5f, 200, &applies, &lever);
	CHECK (applies == SV_GRAB_FORCE && NEAR (t, 100), "slider force %.3f", t);
	t = SvGrabJoint_Amount (EDITOR_JOINT_PRISMATIC, pivot, x, held, toward_y, 1, 200, NULL, NULL);
	CHECK (NEAR (t, 0), "pulled across the axis, no force: %.3f", t);
	const float diag[3] = {0.6f, 0.8f, 0};
	t = SvGrabJoint_Amount (EDITOR_JOINT_PRISMATIC, pivot, x, held, diag, 1, 100, NULL, NULL);
	CHECK (NEAR (t, 60), "the projection on the axis: %.3f", t);
	const float neg_x[3] = {-1, 0, 0};
	t = SvGrabJoint_Amount (EDITOR_JOINT_PRISMATIC, pivot, x, held, neg_x, 1, 100, NULL, NULL);
	CHECK (NEAR (t, -100), "pulled back: %.3f", t);

	/* fixed: nothing, however hard */
	t = SvGrabJoint_Amount (EDITOR_JOINT_FIXED, pivot, z, held, toward_y, 1, 1e6f, &applies, NULL);
	CHECK (applies == SV_GRAB_NOTHING && t == 0, "a fixed joint gives nothing");

	/* no effort, no strength */
	t = SvGrabJoint_Amount (EDITOR_JOINT_PRISMATIC, pivot, x, held, toward_x, 0, 200, NULL, NULL);
	CHECK (t == 0, "no strain, no force");
	t = SvGrabJoint_Amount (EDITOR_JOINT_REVOLUTE, pivot, z, held, toward_y, 1, 0, NULL, NULL);
	CHECK (t == 0, "no strength, no torque");
}

static void TestVectors (void)
{
	const float axis[3] = {0, 0, 1};
	float		v[3];
	SvGrabJoint_Vector (SV_GRAB_TORQUE, axis, 3200, 32, v);
	CHECK (NEAR (v[2], 100) && v[0] == 0 && v[1] == 0, "a torque of newton units is newton metres about the axis: %.3f", v[2]);
	SvGrabJoint_Vector (SV_GRAB_FORCE, axis, 100, 32, v);
	CHECK (NEAR (v[2], 100) && v[0] == 0 && v[1] == 0, "a force is newtons along it, not divided: %.3f", v[2]);
	SvGrabJoint_Vector (SV_GRAB_NOTHING, axis, 100, 32, v);
	CHECK (v[0] == 0 && v[1] == 0 && v[2] == 0, "nothing is zero");
}

int main (void)
{
	TestApplies ();
	TestAmounts ();
	TestVectors ();
	if (failures) printf ("%d failure(s)\n", failures);
	else printf ("grab joint: ok\n");
	return failures ? 1 : 0;
}
