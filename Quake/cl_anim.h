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

/* Animation graphs (docs/animgraph.md): float animgraph_set (entity e, string graph), float animgraph_param (entity e,
 * string name, float value), float animgraph_paramv (entity e, string name, vector value), float animgraph_paramid
 * (entity e, string name, string id), float animgraph_get (entity e, string name), string animgraph_state (entity e,
 * string machine), vector animgraph_rootmotion (entity e). */
void PF_animgraph_set (void);
void PF_animgraph_param (void);
void PF_animgraph_paramv (void);
void PF_animgraph_paramid (void);
void PF_animgraph_get (void);
void PF_animgraph_state (void);
void PF_animgraph_rootmotion (void);

/* the states and weights of each graph, on screen with animgraph_debug 1 (gl_screen.c) */
struct cb_context_s;
void CL_Anim_DrawDebug (struct cb_context_s *cbx);

/* Graphs and the parameters game code set, in a saved game: lines "ag.g <entity> <graph>" and "ag.p <entity> <name>
 * <x> <y> <z>"; a load gives each back (the token, and the text after it), applied once the level is in. */
void CL_Anim_WriteSave (void (*write) (void *context, const char *line), void *context);
void CL_Anim_ReadSave (const char *token, const char *line);

/* root motion in drive mode moves entities on the server (sv_phys.c, once a server frame) */
void CL_Anim_DriveServer (void);

#endif
