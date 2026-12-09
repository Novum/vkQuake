/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quiver lip sync, editable: a .lipsync opened whole, changed, and written back. No engine dependencies.
 *
 * lipsync.h reads a file to play it and keeps only its curves. This keeps everything a file has, so that an editor
 * (the Faceposer, faceposer.c) can change the words, the phonemes and the keys of the curves and save a file that
 * still has the rest: its INFO, a caption (CAPT) and chunks of kinds it does not know, byte for byte. The string
 * table is written again; when a file has chunks of kinds this does not know, which may name strings, the old table
 * is kept whole at the start of the new one, so that their offsets still hold.
 *
 * Every change keeps a document valid: words and phonemes in order and not overlapping, keys on rising whole frames,
 * weights from 0 to 1. LSE_Write gives bytes that Lipsync_Read and Tools/lipsync read. See docs/faceposer.md.
 */
#ifndef QUIVER_LIPSYNC_EDIT_H
#define QUIVER_LIPSYNC_EDIT_H

#include "lipsync.h"

#define LSE_TEXT	  64	/* a word or a phoneme, with its NUL */
#define LSE_MIN_SPAN  0.01f /* seconds: the shortest a word or a phoneme may be */
#define LSE_UNDO_MOST 64

typedef enum
{
	LSE_WORDS,
	LSE_PHONES,
	LSE_TRACKS
} lse_track_t;

typedef struct
{
	char	text[LSE_TEXT];
	float	start, end; /* seconds */
	uint8_t unaligned;	/* a word whose phonemes are not an aligner's for this text (typed, retyped, or a guess): the next
						 * auto-align gives it new ones. Not written to the file; kept by undo. Words only. */
} lse_span_t;

typedef struct
{
	uint32_t frame;
	float	 value;
} lse_key_t;

typedef struct
{
	char	   name[LIPSYNC_NAME];
	int		   numkeys;
	lse_key_t *keys;
} lse_curve_t;

typedef struct
{
	char	 kind[4];
	uint32_t size;
	uint8_t *data;
} lse_chunk_t;

typedef struct
{
	char *key, *value;
} lse_info_t;

typedef struct lipsync_doc_s
{
	float		 rate; /* keys a second */
	uint32_t	 frames, sample_rate;
	char		 sound[LIPSYNC_SOUND];
	int			 numcurves;
	lse_curve_t *curves;
	int			 numspans[LSE_TRACKS];
	lse_span_t	*spans[LSE_TRACKS];
	int			 numinfo;
	lse_info_t	*info;
	/* CAPT, when the file has one: its bytes, with its two strings (the text and the speaker) read out of the table,
	 * so that they are written again into the new one. */
	uint8_t		*capt;
	uint32_t	 capt_size;
	char		*capt_text, *capt_speaker;
	/* Chunks of kinds not known here, as they were, and the string table they may point into. */
	int			 numextra;
	lse_chunk_t *extra;
	uint8_t		*old_strs;
	uint32_t	 old_strs_size;
	/* Not written: the phonemes the mouth curves were last made from (lipsync_mouth.h), so that making it again
	 * from changed phonemes moves only what they change. */
	int			 numderived;
	lse_span_t	*derived;
} lipsync_doc_t;

/* A document with no words, phonemes or curves, for a sound that has no file yet: frames keys at rate a second, the sound
 * as the game names it ("vo/line.wav"). NULL if out of memory. */
lipsync_doc_t *LSE_New (float rate, uint32_t frames, uint32_t sample_rate, const char *sound);
/* A document from a file's bytes, or NULL with the reason. Only a file Lipsync_Read takes is opened. */
lipsync_doc_t *LSE_Read (const void *data, size_t size, char *error, size_t error_size);
lipsync_doc_t *LSE_Clone (const lipsync_doc_t *doc);
void		   LSE_Free (lipsync_doc_t *doc);
/* The file's bytes (malloc'd), or NULL with the reason. */
uint8_t		  *LSE_Write (const lipsync_doc_t *doc, size_t *size, char *error, size_t error_size);
/* The document as the engine plays it (Lipsync_Read of LSE_Write), or NULL. */
lipsync_t	  *LSE_ToLipsync (const lipsync_doc_t *doc, char *error, size_t error_size);
/* Whether two documents would write the same file. */
int			   LSE_Equal (const lipsync_doc_t *a, const lipsync_doc_t *b);

float		LSE_Duration (const lipsync_doc_t *doc);
const char *LSE_Info (const lipsync_doc_t *doc, const char *key); /* NULL if it has none */
void		LSE_SetInfo (lipsync_doc_t *doc, const char *key, const char *value);

/* Words and phonemes. Indices are in time order; each returns 0 and changes nothing when it cannot. */
int	 LSE_SpanAt (const lipsync_doc_t *doc, lse_track_t track, float t); /* the one t is in, or -1 */
/* Puts a span in the gap about t, as long as length or as the gap lets it be; its index, or -1 if there is no room. */
int	 LSE_SpanInsert (lipsync_doc_t *doc, lse_track_t track, float t, float length, const char *text);
int	 LSE_SpanDelete (lipsync_doc_t *doc, lse_track_t track, int index);
int	 LSE_SpanSetText (lipsync_doc_t *doc, lse_track_t track, int index, const char *text);
/* Moves a span by dt, as far as its neighbours and the line let it go. */
int	 LSE_SpanMove (lipsync_doc_t *doc, lse_track_t track, int index, float dt);
/* Moves its start (edge 0) or end (edge 1) to t. Linked, a neighbour that touches that edge moves with it. */
int	 LSE_SpanSetEdge (lipsync_doc_t *doc, lse_track_t track, int index, int edge, float t, int linked);
/* Splits a span at t into two, the second with text; the index of the second, or -1. */
int	 LSE_SpanSplit (lipsync_doc_t *doc, lse_track_t track, int index, float t, const char *text);
/* The phonemes inside a word, as first and count. */
void LSE_PhonesOfWord (const lipsync_doc_t *doc, int word, int *first, int *count);

/* Curves and their keys. */
int	  LSE_FindCurve (const lipsync_doc_t *doc, const char *name);	   /* -1 if it has none called that */
int	  LSE_AddCurve (lipsync_doc_t *doc, const char *name);			   /* its index; an empty curve if it is new */
float LSE_Sample (const lipsync_doc_t *doc, int curve, float frame);   /* as Lipsync_Sample, in frames */
int	  LSE_KeyAt (const lipsync_doc_t *doc, int curve, uint32_t frame); /* -1 if none is on that frame */
/* Puts a key on a frame, or changes the one there; its index, or -1. */
int	  LSE_KeySet (lipsync_doc_t *doc, int curve, uint32_t frame, float value);
int	  LSE_KeyDelete (lipsync_doc_t *doc, int curve, int key);
/* Moves a key to a frame between its neighbours' and a value; its index (unchanged), or -1. */
int	  LSE_KeyMove (lipsync_doc_t *doc, int curve, int key, int frame, float value);
/* Replaces a curve's keys with the fewest that keep within tolerance of a weight a frame (values, frames of them),
 * as Tools/lipsync does; a curve that never rises above tolerance is left with no keys. */
void  LSE_SetDense (lipsync_doc_t *doc, int curve, const float *values, int frames, float tolerance);
/* Drops curves with no keys, as the files have none. */
void  LSE_DropEmpty (lipsync_doc_t *doc);

/* Undo and redo: a stack of whole documents (a line's file is some kilobytes). */
typedef struct
{
	lipsync_doc_t *undo[LSE_UNDO_MOST], *redo[LSE_UNDO_MOST];
	char		   undo_what[LSE_UNDO_MOST][32], redo_what[LSE_UNDO_MOST][32];
	int			   numundo, numredo;
} lse_history_t;

/* Before a change: keeps the document as it is, and forgets what could be redone. */
void		LSE_HistoryPush (lse_history_t *h, const lipsync_doc_t *doc, const char *what);
/* Swaps *doc for the one before (or after) it; what it was, or NULL when there is nothing to undo (redo). */
const char *LSE_Undo (lse_history_t *h, lipsync_doc_t **doc);
const char *LSE_Redo (lse_history_t *h, lipsync_doc_t **doc);
void		LSE_HistoryClear (lse_history_t *h);
/* Forgets the last kept, for a change that turned out to change nothing. */
void		LSE_HistoryDrop (lse_history_t *h);

#endif
