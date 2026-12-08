/*
Copyright (C) 2026 Quiver contributors

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.
*/
/* Animation graphs: a graph's text (.mdxgraph) compiled to a definition (.mdxgraphc, QMDG), which characters share,
 * and each character's small instance of it. An update decides (parameters, value nodes, state machines, blend
 * weights, clip times) and lists tasks; executing the tasks makes the pose. See docs/animgraph.md. No engine
 * dependencies: clips come from a callback, the skeleton from the caller. */

#ifndef QUIVER_ANIMGRAPH_H
#define QUIVER_ANIMGRAPH_H

#include <stddef.h>
#include <stdint.h>

#include "anim_pose.h"
#include "mdxanim.h"

#define ANIMGRAPH_MAGIC	   "QMDG"
#define ANIMGRAPH_VERSION  1
#define ANIMGRAPH_NAME	   64	/* a graph's, parameter's, node's, state's name with its NUL */
#define ANIMGRAPH_TASKS	   96	/* most tasks one update lists */
#define ANIMGRAPH_CONTRIB  32	/* most clips one update samples */

typedef enum
{
	AG_PARAM_FLOAT = 0,
	AG_PARAM_BOOL = 1,
	AG_PARAM_ID = 2, /* a name, held as its 24-bit hash (AnimGraph_Id), so it compares exactly as a float */
	AG_PARAM_VECTOR = 3,
	AG_PARAM_TARGET = 4, /* a point the game keeps up to date: a vector for the graph */
	AG_PARAM_TYPES
} agparam_type_t;

/* value nodes: each makes one float a frame from parameters and other value nodes before it */
typedef enum
{
	AG_V_CONST = 0, /* k */
	AG_V_PARAM,		/* parameter a, component b (0 for a float, bool or ID) */
	AG_V_NEG,
	AG_V_NOT,
	AG_V_ABS,
	AG_V_ADD,
	AG_V_SUB,
	AG_V_MUL,
	AG_V_DIV,
	AG_V_LT,
	AG_V_LE,
	AG_V_GT,
	AG_V_GE,
	AG_V_EQ,
	AG_V_NE,
	AG_V_AND,
	AG_V_OR,
	AG_V_MIN,
	AG_V_MAX,
	AG_V_CLAMP, /* a between b and c */
	AG_V_LEN,	/* of vector parameter a, across the ground (x, y) */
	AG_V_YAW,	/* of vector parameter a: degrees from +x toward +y */
	AG_V_OPS
} agvalue_op_t;

/* pose nodes */
typedef enum
{
	AG_P_BIND = 0,	 /* the model's bind pose */
	AG_P_CLIP,		 /* i0 clip, i1 rate value or -1, f0 rate; flags AG_LOOP */
	AG_P_BLEND1D,	 /* i0 value; kids at x, rising */
	AG_P_BLEND2D,	 /* i0 x value, i1 y value; kids at (x, y); i2 first triangle, i3 how many */
	AG_P_LAYER,		 /* i0 base, i1 layer, i2 weight value or -1, i3 mask or -1; flags AG_ADDITIVE */
	AG_P_TIMESCALE,	 /* i0 child, i1 rate value */
	AG_P_MACHINE,	 /* i0 machine */
	AG_P_TYPES
} agpose_type_t;

#define AG_LOOP		1 /* a clip node: loop (else the clip's own flag says) */
#define AG_ONCE		2 /* a clip node: play once and hold, though the clip loops */
#define AG_ADDITIVE 1 /* a layer node: add the layer over the base, rather than blend it */
#define AG_NOSYNC	2 /* a blend node: its inputs play at their own pace */

/* root motion of a state */
typedef enum
{
	AG_ROOT_IGNORE = 0,	 /* the clips' root motion is thrown away: gameplay moves the character */
	AG_ROOT_EXTRACT = 1, /* given to gameplay (AnimGraph_Root), which decides */
	AG_ROOT_DRIVE = 2,	 /* moves the character: scripted moves */
} agroot_mode_t;

/* transition flags */
#define AG_T_SYNC	1 /* the target starts at the source's place on its sync track, and keeps to it while blending */
#define AG_T_MATCH	2 /* the target starts at the source's fraction of its length */
#define AG_T_SMOOTH 4 /* ease in and out rather than a straight line */

typedef struct
{
	uint32_t op;
	int32_t	 a, b, c;
	float	 k;
} agvalue_t;

typedef struct
{
	uint32_t type, name;
	int32_t	 i[4];
	float	 f[2];
	uint32_t flags, first_kid, numkids;
} agpose_t;

typedef struct
{
	int32_t node;
	float	x, y;
} agkid_t;

typedef struct
{
	uint32_t name, type;
	float	 value[3];
} agparam_t;

typedef struct
{
	uint32_t name;
	int32_t	 pose;
	uint32_t root; /* agroot_mode_t */
	uint32_t flags;
} agstate_t;

typedef struct
{
	int32_t	 from; /* a state of the machine, or -1: from any (a global transition) */
	uint32_t to;
	int32_t	 condition; /* a value node, or -1: always */
	float	 duration;	/* seconds */
	uint32_t flags;		/* AG_T_ */
	float	 after;		/* seconds the source must have been in, at least */
} agtrans_t;

typedef struct
{
	uint32_t name, first_state, numstates, first_trans, numtrans, start; /* start: a state of its, from 0 */
} agmachine_t;

typedef struct
{
	uint32_t name, spec;
} agmask_t;

/* the definition: what the file holds, read-only and shared */
typedef struct animgraph_def_s
{
	char		 name[ANIMGRAPH_NAME];
	char		*strings;
	uint32_t	 strings_size;
	int			 numparams, numvalues, numposes, numkids, numtris, numclips, nummasks, nummachines, numstates, numtrans;
	agparam_t	*params;
	agvalue_t	*values;
	agpose_t	*poses;
	agkid_t		*kids;
	int32_t		*tris; /* three kids each, from the node's first */
	uint32_t	*clips; /* paths */
	agmask_t	*masks;
	agmachine_t *machines;
	agstate_t	*states;
	agtrans_t	*trans;
	int			 root; /* the pose node that is the graph's output */
} animgraph_def_t;

const char *AnimGraph_String (const animgraph_def_t *def, uint32_t offset);
uint32_t	AnimGraph_Id (const char *name); /* 24-bit FNV-1a: what an ID parameter holds */

/* A definition from a .mdxgraphc's bytes, or NULL with the reason. */
animgraph_def_t *AnimGraph_Read (const void *data, size_t size, char *error, size_t error_size);
void			 AnimGraph_FreeDef (animgraph_def_t *def);

/* Compiles a graph's text to a .mdxgraphc's bytes (malloc'd), or returns 0 with "line N: reason". animgraph_compile.c */
int AnimGraph_Compile (const char *source, uint8_t **out, size_t *out_size, char *error, size_t error_size);

int AnimGraph_FindParam (const animgraph_def_t *def, const char *name); /* -1 if none */

/* The weights of a blendspace's inputs at a point: up to three kids (indexes into kids) and their weights, from the
 * triangle the point is in, or the nearest point on the edge of the space. 0 if it has no triangles. */
int AnimGraph_BlendspaceWeights (const agkid_t *kids, const int32_t *tris, int numtris, const float *at, int *kid, float *w);

/* ---- instances ---- */

typedef const mdxanim_t *(*animgraph_clip_fn) (void *context, const char *path);

typedef struct
{
	int				   numjoints;
	const char		  *names; /* numjoints names, stride apart */
	size_t			   stride;
	const int		  *parents;
	const animxform_t *bind; /* each joint from its parent */
} animgraph_skeleton_t;

typedef struct animgraph_s animgraph_t;

/* An instance of a definition on a skeleton: clips are asked of clip_fn (NULL: played as the bind pose, with a
 * warning in error), masks made for the skeleton (an unknown joint is an error: NULL). */
animgraph_t *AnimGraph_Create (const animgraph_def_t *def, const animgraph_skeleton_t *skeleton, animgraph_clip_fn clip_fn, void *context,
	char *error, size_t error_size);
void		 AnimGraph_Destroy (animgraph_t *g);
const animgraph_def_t *AnimGraph_Def (const animgraph_t *g);

void AnimGraph_SetParam (animgraph_t *g, int param, const float value[3]);
void AnimGraph_GetParam (const animgraph_t *g, int param, float value[3]);

/* Back to the start: every machine in its start state, every clip at its beginning; the next update snaps. */
void AnimGraph_Reset (animgraph_t *g);

/* The decision pass: values, state machines, weights and times move on by dt seconds, and the tasks are listed.
 * snap: transitions are taken at once and in a row until none fires (a character made, or a game loaded:
 * its pose is where its parameters put it, with nothing to blend from). The first update after Create or Reset
 * snaps whatever is asked. */
void AnimGraph_Update (animgraph_t *g, float dt, int snap);

/* The task pass: the tasks listed run, and the pose is written (each joint from its parent). Root motion over the
 * update comes with it. Not thread-safe: the task buffers are shared by all instances. */
void AnimGraph_Execute (animgraph_t *g, animxform_t *pose);

/* What the last execute's root motion was and the mode of the state it came from. */
void AnimGraph_Root (const animgraph_t *g, animxform_t *delta, agroot_mode_t *mode);

/* The clips the last update sampled, with the weight each has in the result, for face curves and events. */
typedef struct
{
	const mdxanim_t *clip;
	float			 from, to; /* clip times: events from < t <= to (to < from: it went round) */
	float			 weight;
	int				 loop;
} agcontrib_t;
int				   AnimGraph_Contributions (const animgraph_t *g, const agcontrib_t **out);

/* The task list of the last update (for tests and debugging). */
typedef enum
{
	AG_TASK_BIND = 0,
	AG_TASK_SAMPLE,
	AG_TASK_BLEND,	/* a and b by w */
	AG_TASK_MASK,	/* b over a by w under a mask */
	AG_TASK_ADD,	/* additive b over a by w, under a mask or not */
	AG_TASK_ROOT,	/* a, its root motion kept, passed on or dropped by mode */
	AG_TASK_CACHED, /* a state machine's pose from the last frame: what a transition cut short blends from */
	AG_TASK_TYPES
} agtask_type_t;

typedef struct
{
	uint8_t type;
	int16_t a, b;
	float	w;
	int16_t mask, clip;
	float	from, to; /* a sample: times; the clip's root motion is from from to to */
	uint8_t loop, mode;
	int16_t store; /* a machine whose cache this task's pose is kept in, or -1 */
} agtask_t;
int AnimGraph_Tasks (const animgraph_t *g, const agtask_t **out);

/* A machine's active state and blend, for debugging: the state and its weight, the one being left (-1 none). */
typedef struct
{
	int	  state, from;
	float blend, time; /* blend 0 to 1 toward state; seconds in state */
} agmachine_status_t;
void AnimGraph_MachineStatus (const animgraph_t *g, int machine, agmachine_status_t *out);

/* A line or more about what the graph is doing: machines, states and their weights, blends, parameters. */
void AnimGraph_Describe (const animgraph_t *g, char *out, size_t size);

#endif
