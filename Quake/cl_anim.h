/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Animation clips played on .mdx entities in the game: see cl_anim.c and docs/mdxanim.md. */
#ifndef QUIVER_CL_ANIM_H
#define QUIVER_CL_ANIM_H

struct entity_s;
struct jointpose_s;
struct mdx_model_s;

void CL_Anim_Init (void);
void CL_Anim_Clear (void); /* a new level: every entity's clips are let go of */
void CL_Anim_Frame (void); /* once a frame, before drawing: each animated entity's pose and face */

/* this frame's joints for an entity that plays a clip, in the model's space as an animation's poses are; NULL if it
 * plays none, or not on a skeleton of numjoints */
const struct jointpose_s *CL_AnimPose (const struct entity_s *e, int numjoints);

/* adds the face shapes an entity's clips move this frame to weights (one a morph of mdx); false if they move none.
 */
int CL_AnimMorphWeights (const struct entity_s *e, const struct mdx_model_s *mdx, float *weights);

/* For game code (pr_ext.c): float anim_play (entity e, string clip, float blend), void anim_stop (entity e, float blend),
 * float anim_layer (entity e, string clip, string mask, float weight), float anim_length (string clip). */
void PF_anim_play (void);
void PF_anim_stop (void);
void PF_anim_layer (void);
void PF_anim_length (void);

#endif
