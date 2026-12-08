/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quiver lip sync: the mouth made again from phonemes, in the engine. No engine dependencies.
 *
 * The same rules as Tools/lipsync/quiver_lipsync/visemes.py (the bake's precise layer), done again in C so that the
 * Faceposer can move a phoneme and see the mouth follow at once: each phoneme a viseme of the add-on's and a jaw
 * target, blended by Cohen-Massaro dominance; the JALI jaw and lip axes from the loudness and pitch of each phrase;
 * then the lips shut for M, B and P and the lower lip at the teeth for F and V. tests/faceposer_tool_test.py checks it
 * against the Python, frame by frame.
 *
 * Making the mouth again keeps what the bake added to it: what Audio2Face gave the mouth, and keys changed by hand,
 * are what the curves have beyond the precise layer of the phonemes they were made from. So the new mouth is the old
 * curves, less the precise layer of the old phonemes, plus that of the new: only what the phonemes change moves.
 * The rest of the face (brows, eyes, cheeks, nose) is not touched.
 */
#ifndef QUIVER_LIPSYNC_MOUTH_H
#define QUIVER_LIPSYNC_MOUTH_H

#include "lipsync_edit.h"

typedef struct
{
	float fps;		  /* frames a second: the file's key rate */
	float lead;		  /* the mouth this far ahead of the sound, seconds (0.035) */
	float pause;	  /* a gap between phonemes this long lets the mouth rest (0.14) */
	float jaw, lip;	  /* JALI multipliers (1) */
	float jali_range; /* how much the voice moves them (1) */
	float shape;	  /* dominance falloff's power (1.5) */
} lsm_settings_t;

/* The bake's defaults, with what the file's INFO says it was baked with (lead, jaw, lip, jali_range) over them. */
void LSM_Settings (const lipsync_doc_t *doc, lsm_settings_t *s);

/* A WAV's samples as mono floats from -1 to 1 (malloc'd), or 0 with the reason: 8, 16, 24 or 32-bit PCM, or 32-bit float. */
int LSM_ReadWav (const void *data, size_t size, float **samples, int *count, int *rate, char *error, size_t error_size);

/* What the JALI axes want from the voice: loudness (dB) and pitch (Hz, 0 unvoiced) a frame, as audio.py has them. */
typedef struct
{
	int	   frames;
	float *level_db, *f0;
} lsm_voice_t;
lsm_voice_t *LSM_Measure (const float *samples, int count, int rate, float fps, int frames);
void		 LSM_FreeVoice (lsm_voice_t *v);

/* The face shapes the precise layer drives, in the bake's order (visemes.MOUTH). */
int			LSM_NumMouth (void);
const char *LSM_MouthName (int i);
int			LSM_IsMouth (const char *name);

/* The precise layer for phonemes: out takes LSM_NumMouth () * frames weights, shape by shape; ja and li (frames each,
 * or NULL) the JALI axes. voice may be NULL: the axes are then just jaw and lip. Returns 0 when out of memory. */
int LSM_Precise (const lse_span_t *phones, int numphones, const lsm_voice_t *voice, const lsm_settings_t *s, int frames, float *out, float *ja, float *li);

/* Makes the mouth curves of doc again for its phonemes, from those it was made from (doc->derived), keeping what the
 * curves have beyond them; afterwards doc->derived is its phonemes. Keys within tolerance, as the bake (0.004).
 * full: the precise layer alone, dropping what was beyond it. Returns 0 with the reason. */
int LSM_Rederive (lipsync_doc_t *doc, const lsm_voice_t *voice, const lsm_settings_t *s, float tolerance, int full, char *error, size_t error_size);

/* Whether the phonemes differ from those the mouth was made from. */
int LSM_Stale (const lipsync_doc_t *doc);

/* The ARPAbet phonemes the rules know (without stress), for checking what is typed. */
int LSM_KnownPhone (const char *arpabet);

#endif
