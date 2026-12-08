/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quiver closed captions: the parts that need no engine. Colours, the table of captions by sound name, text cut into
 * lines, and the captions on show with when each begins and fades. snd_caption.c is the engine's part (which sounds
 * start one, and drawing); docs/captions.md describes it all. */
#ifndef QUIVER_CAPTION_H
#define QUIVER_CAPTION_H

#include <stddef.h>

#define CC_TEXT	 512 /* bytes of a caption's words, with their NUL */
#define CC_NAME	 48	 /* a speaker's name */
#define CC_SOUND 64	 /* a sound's name, as MAX_QPATH */
#define CC_SLOTS 16	 /* captions held at once */

/* A colour: "#rrggbb", "#rgb", or three numbers ("1 0.8 0.4": from 0 to 1, or from 0 to 255 when any is above 1).
 * Returns 0 and leaves rgb as it was for anything else. */
int	 CC_ParseColor (const char *text, float rgb[3]);
/* A colour for a name that has none given: always the same one for the same name (case aside), from a small palette
 * of colours that read on a dark box. */
void CC_SpeakerColor (const char *speaker, float rgb[3]);

/* A sound as the table keys it: lower case, slashes forward, without "sound/" in front or an extension behind
 * ("Sound\VO\Ada_Hello.wav" is "vo/ada_hello"). */
void CC_SoundKey (const char *sound, char *out, size_t size);

/* A table of captions by sound, from files of lines: "sound" "words" ["speaker" ["colour"]], quoted or not when there
 * is no space in it; // begins a comment. In a quoted string, \n is a new line, \" a quote and \\ a backslash. A
 * sound in a table twice has what is said last. Empty words say that the sound has no caption. */
typedef struct
{
	char  sound[CC_SOUND]; /* as CC_SoundKey gives it */
	char *text;
	char  speaker[CC_NAME];
	float color[3];
	int	  has_color;
} cc_entry_t;

typedef struct
{
	cc_entry_t *entries;
	int			count, capacity;
} cc_table_t;

/* Adds the lines of a file to the table. Returns how many lines it took; a line it does not understand is passed over,
 * and the first of them is in error (as "line 3: ..."), if there is room. */
int				  CC_TableParse (cc_table_t *table, const char *text, size_t size, char *error, size_t error_size);
const cc_entry_t *CC_TableFind (const cc_table_t *table, const char *sound);
void			  CC_TableClear (cc_table_t *table);

/* Words cut into lines no wider than width, at spaces (and at a new line); a word wider than a line is cut where it
 * has to be. measure gives the width of text[0..length) in whatever the caller draws in; the first line is first_indent
 * narrower. Fills starts and lengths (the spaces a cut was made at left out) for at most max_lines; what does not fit
 * is left off. Returns the number of lines. */
typedef float (*cc_measure_fn) (const char *text, size_t length, void *user);
int CC_Wrap (const char *text, float width, float first_indent, cc_measure_fn measure, void *user, int starts[], int lengths[], int max_lines);

/* The captions on show. Times are the caller's (seconds, rising). */
typedef struct
{
	int	   used;
	int	   entnum, entchannel;
	char   text[CC_TEXT], speaker[CC_NAME];
	float  color[3];
	double start; /* when it is heard from */
	double end;	  /* when the sound ends */
	double stop;  /* when it was cut off, or 0 */
} cc_caption_t;

typedef struct
{
	cc_caption_t items[CC_SLOTS];
} cc_list_t;

/* Seconds a line without a known length is taken to last. */
float CC_Estimate (const char *text);
/* A caption heard from delay seconds on and lasting duration. Words that are on show already (the same line from
 * two characters, or twice) are not shown twice: the caption already there goes on to the new end. color is NULL for
 * the speaker's, or white without one. */
void  CC_Add (cc_list_t *list, double now, int entnum, int entchannel, const char *text, const char *speaker, const float *color, float delay, float duration);
/* The sound on an entity's channel was stopped or replaced: entchannel -1 is every sound of the entity, 0 none, as
 * in the mixer. Its captions begin to fade. */
void  CC_Stop (cc_list_t *list, double now, int entnum, int entchannel);
void  CC_Clear (cc_list_t *list);
/* How much of a caption shows: 0 before it, rising over fade_in, 1 until its sound ends and linger passes (nothing
 * after a cut-off sound), then falling over fade_out to 0. */
float CC_Alpha (const cc_caption_t *caption, double now, float fade_in, float linger, float fade_out);
/* The captions to draw now, oldest first and at most max of them (the newest, when more). Those long gone are let go. */
int	  CC_Visible (cc_list_t *list, double now, float fade_in, float linger, float fade_out, int max, const cc_caption_t **out);

#endif
