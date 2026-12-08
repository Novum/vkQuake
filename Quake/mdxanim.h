/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quiver MDX animation clips (.mdxanim): reading one, checking it, and sampling it. No engine dependencies.
 *
 * A clip is what a skeleton does over time, apart from any model: a track for
 * each joint it moves (a turn, a place and a size for each frame, kept in 16
 * bits a number), curves for the face shapes it moves (eyeBlinkLeft...), the
 * motion of the character as a whole (root motion), and events at times in
 * it: a foot coming down, a sound, a sync marker, a name for game code. It is
 * binary, little-endian and in chunks, as an .mdx and a .lipsync are; see
 * docs/mdxanim.md.
 *
 * Tracks are named for the joints they move, so a clip plays on any model
 * whose skeleton has joints of those names. A joint the clip has no track for
 * stays as the model has it.
 *
 * MDXAnim_Read checks the whole file before anything uses it, and refuses a
 * file that fails whole, with the reason.
 */
#ifndef QUIVER_MDXANIM_H
#define QUIVER_MDXANIM_H

#include <stddef.h>
#include <stdint.h>

#include "anim_pose.h"

#define MDXANIM_MAGIC	"QMDA"
#define MDXANIM_VERSION 1
#define MDXANIM_NAME	32 /* a joint's, curve's or event's name with its NUL, as MDX keeps them */

/* CLIP flags */
#define MDXANIM_LOOPS 1 /* made to be played over and over: its last frame is its first again */
/* its tracks are changes to add to a pose (a turn after the joint's own, a move, a size ratio), not a pose: a gesture
 * or a breath over whatever plays under it, through AnimPose_Add. A joint it has no track for is left as it is. */
#define MDXANIM_ADDITIVE 2

/* TRCK flags: what of a joint moves in the clip; what does not is the one value given */
#define MDXANIM_ROTATES	  1
#define MDXANIM_MOVES	  2
#define MDXANIM_SCALES	  4

typedef enum
{
	MDXANIM_EVENT_ID = 0,	/* a name for game code and the graph */
	MDXANIM_EVENT_FOOT = 1, /* a foot comes down: the name is "left" or "right" */
	MDXANIM_EVENT_SOUND = 2, /* the name is a sound, played from the entity */
	MDXANIM_EVENT_SYNC = 3, /* a sync marker: the clip's sync track is these, in time order */
	MDXANIM_EVENT_TAG = 4,	/* a range of the clip with a tag (its duration the range): "walk", "turn_left",
							 * "no_match"; what a motion-matching database is searched by (docs/animgraph.md) */
	MDXANIM_EVENT_KINDS
} mdxanim_event_kind_t;

typedef struct
{
	char	 name[MDXANIM_NAME];
	int		 parent;	/* the track of its parent joint as the clip was made, or -1; only for tools */
	uint32_t flags;		/* MDXANIM_ROTATES, _MOVES, _SCALES */
	float	 rotation[4]; /* what does not change: x y z w */
	float	 position_min[3], position_range[3];
	float	 scale_min, scale_range;
	uint32_t offset;	  /* where its numbers begin in each frame's, in 16-bit words */
} mdxanim_track_t;

typedef struct
{
	char	  name[MDXANIM_NAME];
	uint32_t  numkeys;
	uint32_t *frames; /* rising */
	float	 *values;
} mdxanim_curve_t;

typedef struct
{
	mdxanim_event_kind_t kind;
	char				 name[64];
	float				 time, duration; /* seconds */
} mdxanim_event_t;

typedef struct mdxanim_s
{
	char			 name[64];
	float			 rate;	   /* frames a second */
	uint32_t		 frames;   /* at least one */
	uint32_t		 flags;	   /* MDXANIM_LOOPS, MDXANIM_ADDITIVE */
	float			 duration; /* (frames - 1) / rate */
	int				 numtracks;
	mdxanim_track_t *tracks;
	uint32_t		 stride; /* 16-bit words of each frame */
	uint16_t		*keys;	 /* frames times stride */
	int				 numcurves;
	mdxanim_curve_t *curves;
	int				 numevents;
	mdxanim_event_t *events; /* in time order */
	int				 numsync;
	int				*sync;	   /* the sync markers among events, in time order */
	float			*root;	   /* frames of root motion, 7 floats each (position xyz, rotation xyzw), or NULL */
} mdxanim_t;

/* A clip from a file's bytes, or NULL with the reason in error. Free it with MDXAnim_Free. */
mdxanim_t *MDXAnim_Read (const void *data, size_t size, char *error, size_t error_size);
void	   MDXAnim_Free (mdxanim_t *clip);

int MDXAnim_FindTrack (const mdxanim_t *clip, const char *name); /* -1 if it has none called that */
int MDXAnim_FindCurve (const mdxanim_t *clip, const char *name);

/* A time in the clip from a time since it began: wrapped round for one that loops, else held at its ends. */
float MDXAnim_Wrap (const mdxanim_t *clip, float seconds, int loop);

/* One track at a time in the clip (0 to duration), between the two frames round it. */
void MDXAnim_SampleTrack (const mdxanim_t *clip, int track, float seconds, animxform_t *out);

/* A whole pose at a time in the clip: for each of numjoints joints, its track's (track_for_joint from
 * AnimPose_BindNames on the clip's track names), or bind[j] for one it has none for. An additive clip's joints
 * without a track are no change (identity), whatever bind is: add the result with AnimPose_Add. */
void MDXAnim_SamplePose (const mdxanim_t *clip, const int *track_for_joint, int numjoints, float seconds, const animxform_t *bind, animxform_t *out);

/* A curve's value at a time: straight lines between keys, the first key's value before it, the last's after. */
float MDXAnim_SampleCurve (const mdxanim_t *clip, int curve, float seconds);

/* The events a play from one time in the clip to a later one passes (from < time <= to; both 0 to duration).
 * For a clip that loops, to below from goes round the end. Fills up to most indexes; returns how many there are. */
int MDXAnim_EventsBetween (const mdxanim_t *clip, float from, float to, int loop, int *indexes, int most);

/* Where the character is at a time, as root motion has it (identity for a clip with none). */
void MDXAnim_RootAt (const mdxanim_t *clip, float seconds, animxform_t *out);

/* Where a time falls on the clip's sync track: which marker it is after (0 for before the first, which goes
 * round from the last for a clip that loops) and how far between it and the next, 0 to 1. With no markers the
 * track is one event as long as the clip. */
void MDXAnim_SyncTime (const mdxanim_t *clip, float seconds, int *event, float *percent);

#endif
