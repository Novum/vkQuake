/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quiver lip sync: reading a .lipsync and sampling its curves. No engine dependencies.
 *
 * A .lipsync sits beside a voice sound (sound/vo/ada_hello.wav and
 * sound/vo/ada_hello.lipsync) and holds, for each face shape the line moves
 * (jawOpen, mouthFunnel, eyeBlinkLeft...), a curve of weights: keys at whole
 * frames of a fixed rate, straight lines between them. Tools/lipsync bakes it
 * from the sound and its transcript; docs/lipsync.md describes the layout.
 *
 * A file may also say what the line says, for closed captions (the CAPT chunk: the words, who says them, and their
 * colour), and Lipsync_Read gives it: the words of CAPT, or else the transcript the line was baked from, or else its
 * words put together. A file with none of them has no caption. See docs/captions.md.
 *
 * Lipsync_Read checks the whole file before anything uses it: chunks inside
 * the file, names inside the string table, keys in order, a rate above zero.
 * A file that fails is refused whole, with the reason.
 */
#ifndef QUIVER_LIPSYNC_H
#define QUIVER_LIPSYNC_H

#include <stddef.h>
#include <stdint.h>

#define LIPSYNC_MAGIC	"QLIP"
#define LIPSYNC_VERSION 1
#define LIPSYNC_NAME	32 /* a shape's name with its NUL, as an MDX morph's */
#define LIPSYNC_SOUND	64 /* MAX_QPATH */

typedef struct
{
	char	  name[LIPSYNC_NAME];
	uint32_t  numkeys;
	uint32_t *frames; /* rising */
	float	 *values; /* 0 to 1 */
} lipsync_curve_t;

typedef struct lipsync_s
{
	float			 rate;		   /* keys a second */
	uint32_t		 frames;	   /* length, in keys */
	uint32_t		 sample_rate;  /* of the sound it was baked from */
	float			 duration;	   /* seconds */
	char			 sound[LIPSYNC_SOUND];
	int				 numcurves;
	lipsync_curve_t *curves;
	char			*caption;	  /* what is said, UTF-8; "" says it is to have no caption; NULL: nothing is known */
	char			*speaker;	  /* who says it, or NULL */
	float			 color[3];	  /* the speaker's colour, 0 to 1, when has_color */
	int				 has_color;
} lipsync_t;

/* A lip sync from a file's bytes, or NULL with the reason in error. Free it with Lipsync_Free. */
lipsync_t *Lipsync_Read (const void *data, size_t size, char *error, size_t error_size);
void	   Lipsync_Free (lipsync_t *ls);

int	  Lipsync_FindCurve (const lipsync_t *ls, const char *name); /* -1 if it has none called that */
float Lipsync_Sample (const lipsync_t *ls, int curve, float seconds); /* the first key's value before it, the last's after */

/* For each curve, the index among names (count of them, each LIPSYNC_NAME long) of the shape it drives, or -1:
 * curve_to_shape takes numcurves ints. Returns how many curves found a shape. */
int Lipsync_Bind (const lipsync_t *ls, const char (*names)[LIPSYNC_NAME], int count, int *curve_to_shape);

/* Adds scale times each bound curve's weight at a time to weights (indexed as the names given to Lipsync_Bind). */
void Lipsync_AddWeights (const lipsync_t *ls, const int *curve_to_shape, float seconds, float scale, float *weights);

#endif
