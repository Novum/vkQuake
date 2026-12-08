/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quiver animation poses: a skeleton's joints, each where it is from its parent, and what is done to them
 * before they are drawn: blended, masked, added to, turned into the joints of the model. No engine dependencies.
 *
 * A pose is numjoints animxform_t, in the order of the model's skeleton, each joint's turn, place and size from
 * its parent joint (from the model, for a joint with none). This is what clips are sampled into and what the
 * tasks of the animation graph will work on (docs/animgraph.md): blend two poses, blend under a bone mask, add
 * one that was made to be added. AnimPose_ToModel makes the joints the renderer skins with.
 */
#ifndef QUIVER_ANIM_POSE_H
#define QUIVER_ANIM_POSE_H

#include <stddef.h>

typedef struct
{
	float rotation[4]; /* x y z w, unit */
	float position[3];
	float scale; /* the same along each axis */
} animxform_t;

void AnimXform_Identity (animxform_t *x);

/* a joint's turn and place from its parent's, from the two in the model: local = inverse (parent) * joint */
void AnimXform_Relative (const animxform_t *parent, const animxform_t *joint, animxform_t *local);

/* the joint in the model from its parent's there and its own from the parent: parent * local */
void AnimXform_Concat (const animxform_t *parent, const animxform_t *local, animxform_t *out);

/* a 3x4 matrix, rows, the last column the place: as the engine's jointpose_t */
void AnimXform_ToMatrix (const animxform_t *x, float out[12]);

/* The way between two turns, w from a (0) to b (1), by the shorter way round. */
void AnimQuat_Blend (const float a[4], const float b[4], float w, float out[4]);

/* Each joint of out is a's blended toward b's by weight, times mask[j] if there is a mask (one weight a joint,
 * 0 to 1). out may be a or b. */
void AnimPose_Blend (animxform_t *out, const animxform_t *a, const animxform_t *b, int numjoints, float weight, const float *mask);

/* A pose made to be added (each joint's change from a reference pose, see AnimPose_MakeAdditive) added to base,
 * by weight and mask as AnimPose_Blend. out may be base. */
void AnimPose_Add (animxform_t *out, const animxform_t *base, const animxform_t *additive, int numjoints, float weight, const float *mask);

/* The change of each joint of pose from reference: what AnimPose_Add adds. */
void AnimPose_MakeAdditive (animxform_t *out, const animxform_t *pose, const animxform_t *reference, int numjoints);

/* Each joint in the model (parents come before their children; -1 for none) as a 3x4 matrix, 12 floats a joint. */
void AnimPose_ToModel (const animxform_t *local, const int *parents, int numjoints, float *matrices);

/* Each joint from its parent, from where joints are in the model (as an .mdx's bind pose gives them). */
void AnimPose_FromModel (const animxform_t *model, const int *parents, int numjoints, animxform_t *local);

/* For each joint (names, numjoints of them, each `stride` bytes apart), the index of the one of `names_of` (count
 * of them, each `stride_of` bytes apart) with its name, or -1: how a clip's tracks are found for a model's
 * joints. Returns how many joints found one. */
int AnimPose_BindNames (const char *names, size_t stride, int numjoints, const char *names_of, size_t stride_of, int count, int *index_for);

/* A bone mask: one weight for each joint, from a spec of joints divided by commas or blanks, each a name, with
 * a + after it for its children and theirs too, and =weight for a weight other than 1, as in
 * "neck=0.4, head+, jaw+=0". Later entries win where they overlap; joints not named are 0, or 1 if the spec
 * begins with "*". Returns 0, with the reason in error, for a name the skeleton has not got. */
int AnimMask_Build (float *mask, const char *names, size_t stride, const int *parents, int numjoints, const char *spec, char *error, size_t error_size);

#endif
