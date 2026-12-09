/* Hinged loose bodies by Box3D, in Quake's units: a door of a box held to
 * the world by a revolute joint stays on its hinge under gravity, turns
 * about the hinge's axis when torque is applied, stops at its limits, and
 * torque is refused for what is not loose. */
#include "phys_box3d_torque.h"

#include <math.h>
#include <stdio.h>

static int failures;
#define CHECK(cond, ...)                                    \
	do                                                      \
	{                                                       \
		if (!(cond))                                        \
		{                                                   \
			++failures;                                     \
			printf ("FAIL %s:%d: ", __FILE__, __LINE__);    \
			printf (__VA_ARGS__);                           \
			printf ("\n");                                  \
		}                                                   \
	} while (0)

/* A door 48 wide, 8 thick and 96 tall, its hinge edge at its origin. */
static const float door_mins[3] = {0, -4, -48}, door_maxs[3] = {48, 4, 48};
static const float door_at[3] = {100, 0, 100};
static const float up[3] = {0, 0, 1};

static float Yaw (physb3_t *w, physb3_body_t body, float origin[3])
{
	float angles[3];
	PhysB3_Place (w, body, origin, angles, NULL);
	return angles[1];
}

static void TestRefused (void)
{
	const float torque[3] = {0, 0, 10};
	CHECK (!PhysB3_ApplyTorque (NULL, 0, torque), "torque with no world");
	physb3_t *w = PhysB3_Create (800);
	CHECK (!PhysB3_ApplyTorque (w, -1, torque), "torque on no body");
	CHECK (!PhysB3_ApplyTorque (w, 7, torque), "torque on a body that is not there");
	const physb3_body_t box = PhysB3_AddBox (w, door_mins, door_maxs, door_at, true);
	CHECK (box >= 0, "a mover box is made");
	CHECK (!PhysB3_ApplyTorque (w, box, torque), "torque on a mover is refused");
	CHECK (!PhysB3_CreateHinge (w, box, door_at, up, 0, 0, false), "a mover is not hinged");
	CHECK (PhysB3_AddLooseBox (w, door_mins, door_maxs, door_at, NULL, 0, 0) < 0, "no box of no mass");
	const physb3_body_t door = PhysB3_AddLooseBox (w, door_mins, door_maxs, door_at, NULL, 40, 0);
	const float zero[3] = {0, 0, 0};
	CHECK (!PhysB3_CreateHinge (w, door, door_at, zero, 0, 0, false), "no hinge about no axis");
	PhysB3_Free (w);
}

static void TestDoor (void)
{
	physb3_t		   *w = PhysB3_Create (800);
	const physb3_body_t door = PhysB3_AddLooseBox (w, door_mins, door_maxs, door_at, NULL, 40, 0.5f);
	CHECK (door >= 0, "the door is made");
	CHECK (fabsf (PhysB3_Mass (w, door) - 40) < 0.01f, "the door weighs 40 kg, not %.3f", PhysB3_Mass (w, door));
	CHECK (PhysB3_CreateHinge (w, door, door_at, up, -90, 90, true), "the door is hinged");
	CHECK (!PhysB3_CreateHinge (w, door, door_at, up, -90, 90, true), "a second hinge is refused");

	/* Left alone it hangs on its hinge: gravity does not take it down. */
	float at[3];
	for (int i = 0; i < 60; ++i)
		PhysB3_Step (w, 1.0f / 60);
	const float still = Yaw (w, door, at);
	CHECK (fabsf (at[2] - door_at[2]) < 2, "it hangs on its hinge, at %.2f", at[2]);
	CHECK (fabsf (still) < 2, "it does not turn of itself, %.2f degrees", still);

	/* Turned about +z, it swings that way about the hinge and no other. */
	const float torque[3] = {0, 0, 60};
	for (int i = 0; i < 30; ++i)
	{
		CHECK (PhysB3_ApplyTorque (w, door, torque), "torque is applied");
		PhysB3_Step (w, 1.0f / 60);
	}
	float spin[3];
	PhysB3_AngularVelocity (w, door, spin);
	const float yaw = Yaw (w, door, at);
	CHECK (yaw > 10, "the door swung, %.2f degrees", yaw);
	CHECK (spin[2] > 0 && fabsf (spin[0]) < 0.1f && fabsf (spin[1]) < 0.1f, "it turns about z alone: %.3f %.3f %.3f", spin[0], spin[1], spin[2]);
	CHECK (fabsf (at[0] - door_at[0]) < 1 && fabsf (at[1] - door_at[1]) < 1, "its hinge stayed put: %.2f %.2f", at[0], at[1]);

	/* Pushed on, it stops at its limit. */
	for (int i = 0; i < 240; ++i)
	{
		PhysB3_ApplyTorque (w, door, torque);
		PhysB3_Step (w, 1.0f / 60);
	}
	const float opened = Yaw (w, door, at);
	CHECK (opened > 80 && opened < 95, "it stops at its 90 degree limit, at %.2f", opened);

	PhysB3_Remove (w, door);
	CHECK (!PhysB3_Exists (w, door), "the door is gone");
	CHECK (!PhysB3_ApplyTorque (w, door, torque), "and takes no torque");
	PhysB3_Free (w);
}

int main (void)
{
	TestRefused ();
	TestDoor ();
	if (failures) printf ("%d failures\n", failures);
	else printf ("hinged bodies: all good\n");
	return failures ? 1 : 0;
}
