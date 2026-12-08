/* A skeleton for the ragdoll tests, tests/phys_ragdoll_test.c and
 * tests/phys_box3d_ragdoll_test.c. Include after phys_ragdoll.h. */
#ifndef QUIVER_TESTS_RAGDOLL_MAN_H
#define QUIVER_TESTS_RAGDOLL_MAN_H
#include <string.h>

/* A man of 24 joints, laid out as the game's soldier is: two joints that
 * carry no mesh at the top of the tree, a hip with two legs and a spine, a
 * chest with a neck and two arms, a flame that carries no mesh, and a gun
 * that hangs from the root and so from nothing simulated. */
enum { ROOT, CHARACTER, HIP, UPPER_LEG_L, LOWER_LEG_L, FOOT_L, UPPER_LEG_R, LOWER_LEG_R, FOOT_R, SPINE1, SPINE2, NECK, HEAD, SHOULDER_L, UPPER_ARM_L,
	LOWER_ARM_L, HAND_L, SHOULDER_R, UPPER_ARM_R, LOWER_ARM_R, HAND_R, FLAME, GUN, GUN_HANDLE, JOINTS };
static const int16_t parents[JOINTS] = {-1, 0, 1, 2, 3, 4, 2, 6, 7, 2, 9, 10, 11, 10, 13, 14, 15, 10, 17, 18, 19, 9, 0, 22};
static const float	 places[JOINTS][3] = {
	  {0, 0, 0},		 {0, -17, 5},	   {0, 0, 5},		  {-3.78f, -0.57f, 4.17f}, {-4.56f, 0.56f, -8.12f}, {-4.89f, -0.32f, -20.16f},
	  {3.78f, -0.57f, 4.17f}, {4.56f, 0.56f, -8.12f}, {4.89f, -0.32f, -20.16f}, {0, 0, 10},		   {0, -1.64f, 16.85f},	  {0, -1.86f, 23.65f},
	  {0, -0.88f, 25.62f},	 {-3.12f, -1.46f, 21.61f}, {-8.2f, -1.36f, 20.19f}, {-12.74f, -2.59f, 12.99f}, {-16.09f, -1.63f, 7.07f}, {3.12f, -1.46f, 21.61f},
	  {8.2f, -1.36f, 20.19f}, {12.74f, -2.59f, 12.99f}, {16.09f, -1.63f, 7.07f},  {0, -0.46f, 9.68f},	   {26.78f, 0, 1.23f},		 {23.51f, 0, 1.32f}};
static uint8_t skinned[JOINTS], kinds[JOINTS];
static float   bind[JOINTS][12];

static ragdoll_skeleton_t Man (void)
{
	for (int j = 0; j < JOINTS; ++j)
	{
		skinned[j] = j != ROOT && j != CHARACTER && j != FLAME;
		memset (bind[j], 0, sizeof (bind[j]));
		bind[j][0] = bind[j][5] = bind[j][10] = 1;
		bind[j][3] = places[j][0];
		bind[j][7] = places[j][1];
		bind[j][11] = places[j][2];
	}
	/* One joint is bound turned a quarter about z, as bones in a model are. */
	bind[HEAD][0] = 0; bind[HEAD][1] = -1; bind[HEAD][4] = 1; bind[HEAD][5] = 0;
	/* What its joints are called says which are hinges: the joint a lower
	 * leg or a lower arm begins at is, and the one an upper arm begins at,
	 * behind its collarbone, is not. */
	memset (kinds, RAGDOLL_JOINT_UNKNOWN, sizeof (kinds));
	kinds[LOWER_LEG_L] = kinds[LOWER_LEG_R] = kinds[LOWER_ARM_L] = kinds[LOWER_ARM_R] = RAGDOLL_JOINT_HINGE;
	kinds[UPPER_ARM_L] = kinds[UPPER_ARM_R] = kinds[UPPER_LEG_L] = kinds[UPPER_LEG_R] = kinds[HEAD] = kinds[NECK] = RAGDOLL_JOINT_BALL;
	ragdoll_skeleton_t s = {JOINTS, parents, (const float (*)[12])bind, skinned, kinds};
	return s;
}
#endif
