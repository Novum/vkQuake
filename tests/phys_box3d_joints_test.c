/* Prismatic and fixed loose bodies by Box3D, in Quake's units: a slider
 * moves along its axis only, does not turn, stops at its limits (in units),
 * and hangs where it is against gravity across its axis; a weld does not
 * move under force or torque; both are refused what is not loose. */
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

static const float box_mins[3] = {-16, -16, -16}, box_maxs[3] = {16, 16, 16};
static const float box_at[3] = {100, 50, 100};

static void Run (physb3_t *w, physb3_body_t body, const float force[3], int frames)
{
	for (int i = 0; i < frames; ++i)
	{
		if (force) PhysB3_ApplyForce (w, body, force);
		PhysB3_Step (w, 1.0f / 60);
	}
}

static void TestRefused (void)
{
	const float force[3] = {10, 0, 0}, x[3] = {1, 0, 0}, zero[3] = {0, 0, 0};
	CHECK (!PhysB3_ApplyForce (NULL, 0, force), "force with no world");
	physb3_t *w = PhysB3_Create (800);
	CHECK (!PhysB3_ApplyForce (w, -1, force) && !PhysB3_ApplyForce (w, 9, force), "force on no body");
	const physb3_body_t mover = PhysB3_AddBox (w, box_mins, box_maxs, box_at, true);
	CHECK (!PhysB3_ApplyForce (w, mover, force), "force on a mover refused");
	CHECK (!PhysB3_CreateSlider (w, mover, box_at, x, 0, 0, false) && !PhysB3_CreateWeld (w, mover, box_at), "a mover is neither slid nor welded");
	const physb3_body_t loose = PhysB3_AddLooseBox (w, box_mins, box_maxs, box_at, NULL, 40, 0);
	CHECK (!PhysB3_CreateSlider (w, loose, box_at, zero, 0, 0, false), "no slider along no axis");
	CHECK (!PhysB3_ApplyForce (w, loose, NULL), "no force given");
	CHECK (PhysB3_CreateWeld (w, loose, box_at) && !PhysB3_CreateSlider (w, loose, box_at, x, 0, 0, false) && !PhysB3_CreateWeld (w, loose, box_at),
		"one joint a body");
	PhysB3_Free (w);
}

/* A slider along `axis`, limits -16 to 40 units, pushed along it and across it. */
static void TestSlider (const float axis[3], int along, int across)
{
	physb3_t		   *w = PhysB3_Create (800);
	const physb3_body_t body = PhysB3_AddLooseBox (w, box_mins, box_maxs, box_at, NULL, 40, 0.5f);
	CHECK (PhysB3_CreateSlider (w, body, box_at, axis, -16, 40, true), "slider made");
	float origin[3], angles[3];
	Run (w, body, NULL, 60);
	PhysB3_Place (w, body, origin, angles, NULL);
	/* the axis horizontal: gravity across it does not take it down */
	if (along != 2) CHECK (fabsf (origin[2] - box_at[2]) < 1.5f, "it hangs where it is, at %.2f", origin[2]);

	float push[3] = {axis[0] * 300, axis[1] * 300, axis[2] * 300};
	if (along == 2) push[2] += 800 * 40 / 32.0f / 1; /* hold its weight up (newtons: 40 kg x 25 m/s^2) */
	Run (w, body, push, 120);
	PhysB3_Place (w, body, origin, angles, NULL);
	const float slid = origin[along] - box_at[along];
	CHECK (slid > 36 && slid < 44, "it stopped at its +40 unit limit, slid %.2f", slid);
	CHECK (fabsf (origin[across] - box_at[across]) < 0.5f, "no sideways drift: %.2f", origin[across] - box_at[across]);
	CHECK (fabsf (angles[0]) < 1 && fabsf (angles[1]) < 1 && fabsf (angles[2]) < 1, "it did not turn: %.2f %.2f %.2f", angles[0], angles[1], angles[2]);

	/* pushed across the axis it does not move across */
	const int	other = across;
	float		side[3] = {0, 0, 0};
	side[other] = 500;
	Run (w, body, side, 60);
	PhysB3_Place (w, body, origin, angles, NULL);
	CHECK (fabsf (origin[across] - box_at[across]) < 0.5f, "pushed across, it stays: %.2f", origin[across] - box_at[across]);

	/* pushed back, it stops at its -16 unit limit */
	push[0] = -axis[0] * 300; push[1] = -axis[1] * 300; push[2] = -axis[2] * 300;
	if (along == 2) push[2] += 800 * 40 / 32.0f;
	Run (w, body, push, 240);
	PhysB3_Place (w, body, origin, angles, NULL);
	const float back = origin[along] - box_at[along];
	CHECK (back < -12 && back > -20, "it stopped at its -16 unit limit, at %.2f", back);
	PhysB3_Free (w);
}

static void TestUnlimited (void)
{
	physb3_t		   *w = PhysB3_Create (800);
	const physb3_body_t body = PhysB3_AddLooseBox (w, box_mins, box_maxs, box_at, NULL, 40, 0);
	const float			x[3] = {1, 0, 0}, push[3] = {200, 0, 0};
	CHECK (PhysB3_CreateSlider (w, body, box_at, x, -16, 40, false), "slider without limits");
	Run (w, body, push, 120);
	float origin[3];
	PhysB3_Place (w, body, origin, NULL, NULL);
	CHECK (origin[0] - box_at[0] > 100, "limits off: it goes on, %.2f", origin[0] - box_at[0]);
	PhysB3_Free (w);
}

static void TestDamped (void)
{
	physb3_t		   *w = PhysB3_Create (800);
	const physb3_body_t body = PhysB3_AddLooseBox (w, box_mins, box_maxs, box_at, NULL, 40, 0);
	const float			x[3] = {1, 0, 0}, push[3] = {200, 0, 0};
	CHECK (PhysB3_CreateSlider (w, body, box_at, x, 0, 0, false) && PhysB3_SetLinearDamping (w, body, 4), "a damped slider");
	Run (w, body, push, 30);
	float going[3], at[3];
	PhysB3_Place (w, body, at, NULL, going);
	Run (w, body, NULL, 300);
	float later[3];
	PhysB3_Place (w, body, later, NULL, going);
	const float far = later[0] - at[0];
	Run (w, body, NULL, 300);
	PhysB3_Place (w, body, at, NULL, going);
	CHECK (far > 0 && fabsf (at[0] - later[0]) < 2, "damped, it comes to rest: still moving %.2f", at[0] - later[0]);
	CHECK (!PhysB3_SetLinearDamping (w, -1, 1), "damping no body");
	PhysB3_Free (w);
}

static void TestWeld (void)
{
	physb3_t		   *w = PhysB3_Create (800);
	const physb3_body_t body = PhysB3_AddLooseBox (w, box_mins, box_maxs, box_at, NULL, 40, 0.5f);
	CHECK (PhysB3_CreateWeld (w, body, box_at), "welded");
	const float force[3] = {400, 300, 200}, torque[3] = {50, 40, 60};
	for (int i = 0; i < 240; ++i)
	{
		PhysB3_ApplyForce (w, body, force);
		PhysB3_ApplyTorque (w, body, torque);
		PhysB3_Step (w, 1.0f / 60);
	}
	float origin[3], angles[3];
	PhysB3_Place (w, body, origin, angles, NULL);
	float moved = 0;
	for (int k = 0; k < 3; ++k) moved = fmaxf (moved, fabsf (origin[k] - box_at[k]));
	CHECK (moved < 2, "a weld holds: moved %.2f units", moved);
	CHECK (fabsf (angles[0]) < 2 && fabsf (angles[1]) < 2 && fabsf (angles[2]) < 2, "and does not turn: %.2f %.2f %.2f", angles[0], angles[1], angles[2]);
	PhysB3_Remove (w, body);
	CHECK (!PhysB3_Exists (w, body), "removed");
	PhysB3_Free (w);
}

int main (void)
{
	TestRefused ();
	const float x[3] = {1, 0, 0}, y[3] = {0, 1, 0}, z[3] = {0, 0, 1}, diag[3] = {0.6f, 0.8f, 0};
	TestSlider (x, 0, 1);
	TestSlider (y, 1, 0);
	TestSlider (z, 2, 0);
	(void)diag;
	TestUnlimited ();
	TestDamped ();
	TestWeld ();
	if (failures) printf ("%d failure(s)\n", failures);
	else printf ("joints: ok\n");
	return failures ? 1 : 0;
}
