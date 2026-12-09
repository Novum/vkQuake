/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quiver lip sync: giving words their phonemes, in the engine. No engine dependencies.
 *
 * The Faceposer's auto-align (faceposer.c) puts phonemes under a line's words. The real work is the aligner in
 * Tools/lipsync (MFA, then MMS, then even spacing), run in the background; this is what the engine does itself:
 *
 * - the words of a transcript, as the aligner takes them (lower case, letters and apostrophes);
 * - a pronunciation for a word with no aligner to ask: a short table of irregular common words, then letter-to-sound
 *   rules, in ARPAbet as the rest of lip sync has it. A guess, but one that always gives something;
 * - a transcript set on a document: the words that are the same stay as they are, with their phonemes and times, and
 *   only the words that changed are new (flagged `unaligned`, with times shared out in the gap they fill);
 * - windows: the runs of such words, each with the time range around it, which is what the aligner is asked to
 *   align; and the merge of its answer back into the document, a window at a time, leaving all else alone;
 * - the guess: phonemes for the words flagged, spread over each word's time.
 *
 * Every change keeps the document valid (words and phonemes in order, not overlapping). See docs/faceposer.md.
 */
#ifndef QUIVER_LIPSYNC_ALIGN_H
#define QUIVER_LIPSYNC_ALIGN_H

#include "lipsync_edit.h"

#define LSA_WORDS_MOST	  1024
#define LSA_ROOM_PER_WORD 0.09f /* seconds a new word needs in its gap, below which the words round it are done again too */

/* A text's words: lower case, letters and apostrophes, as Tools/lipsync's words_of. Returns how many (at most max). */
int LSA_Words (const char *text, char (*out)[LSE_TEXT], int max);

/* ARPAbet phonemes (no stress) a word is said with, as many as fit in max, at least one for any word. */
int	  LSA_Pronounce (const char *word, char (*phones)[LSE_TEXT], int max);
/* How long a phoneme usually lasts, seconds (what a word's time is shared out by). */
float LSA_PhoneLength (const char *arpabet);

/* What a document says: its words joined by spaces; with no words, its INFO transcript, else its caption's text. */
void LSA_Transcript (const lipsync_doc_t *doc, char *out, size_t size);

/* Sets the words of the document to the words of text. Words that match (apart from capitals) in order keep their
 * spans and phonemes; the rest are put in the gaps between them, flagged unaligned, their times shared out by how long
 * they take to say, and the phonemes of words that went are dropped. A gap with too little room for its new words takes
 * in the words beside it (they are flagged too). With no words kept on a side, a gap runs to the line's start or end,
 * or to speech_a / speech_b when those are given (>= 0: where the voice starts and stops). Returns the number of words
 * flagged, or -1 with the reason (nothing changed). */
int LSA_SetTranscript (lipsync_doc_t *doc, const char *text, float speech_a, float speech_b, char *error, size_t error_size);

/* The words to align: a word is stale when flagged, or when it has no phoneme inside it (and some word has one, or the
 * line is new). Each window is a run of consecutive stale words: first, count, and the time range from the end of the
 * word before it (or the line's start) to the start of the one after (or the end). A window too short for its words
 * (LSA_ROOM_PER_WORD each) takes in the neighbours, which are flagged. Returns the number of windows (at most max). */
typedef struct
{
	int	  first, count;
	float start, end;
} lsa_window_t;
int	 LSA_Windows (lipsync_doc_t *doc, lsa_window_t *out, int max);
void LSA_WindowText (const lipsync_doc_t *doc, const lsa_window_t *w, char *out, size_t size);

/* Takes the aligner's answer: aligned has words and phonemes at times in the whole line (a window's worth of each, from
 * Tools/lipsync align --segment). Each window's words and the phonemes in its range are replaced by those the aligner
 * gave inside it, matched to the window's words in order by their letters; a word it did not give, or gave no phonemes,
 * is guessed between its neighbours. Clears the flags of the words. Returns the number of words that had to be guessed,
 * or -1 with the reason (nothing changed). */
int LSA_Merge (lipsync_doc_t *doc, const lsa_window_t *windows, int numwindows, const lipsync_doc_t *aligned, char *error, size_t error_size);

/* The in-engine guess: for each stale word (as LSA_Windows), phonemes by LSA_Pronounce spread over its time, replacing
 * those inside it; flags are cleared when clear is set. Returns how many words got phonemes. */
int	 LSA_Guess (lipsync_doc_t *doc, int clear);
/* The same for one word. */
void LSA_GuessWord (lipsync_doc_t *doc, int word, int clear);

#endif
