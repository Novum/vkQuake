/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Giving words phonemes in the engine (lipsync_align.c): a transcript's words, a guess at a word's sound, a transcript
 * set on a line (an empty one too) so that only the words that changed are new, the windows the aligner is asked to do
 * and its answer taken back, leaving the rest of the line as it was. */
#include "lipsync_align.h"
#include "lipsync_mouth.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x)                                                             \
	do                                                                       \
	{                                                                        \
		if (!(x))                                                            \
		{                                                                    \
			fprintf (stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #x); \
			exit (1);                                                        \
		}                                                                    \
	} while (0)
#define NEAR(a, b, eps) CHECK (fabs ((double)(a) - (double)(b)) <= (eps))

static lipsync_doc_t *Empty (void)
{
	lipsync_doc_t *doc = LSE_New (100.0f, 600, 16000, "vo/line.wav");
	CHECK (doc);
	return doc;
}

/* Every span in order and not overlapping, inside the line, none shorter than the least. */
static void Valid (const lipsync_doc_t *doc)
{
	for (int t = 0; t < LSE_TRACKS; ++t)
		for (int i = 0; i < doc->numspans[t]; ++i)
		{
			const lse_span_t *s = &doc->spans[t][i];
			CHECK (s->start >= -1e-5f && s->end <= LSE_Duration (doc) + 1e-4f);
			CHECK (s->end - s->start >= LSE_MIN_SPAN * 0.98f);
			CHECK (!i || doc->spans[t][i - 1].end <= s->start + 1e-5f);
		}
	for (int i = 0; i < doc->numspans[LSE_PHONES]; ++i)
		CHECK (LSM_KnownPhone (doc->spans[LSE_PHONES][i].text));
}

static char *Said (const lipsync_doc_t *doc, int word, char *out)
{
	int first, count;
	LSE_PhonesOfWord (doc, word, &first, &count);
	out[0] = 0;
	for (int i = 0; i < count; ++i)
		strcat (out, i ? " " : ""), strcat (out, doc->spans[LSE_PHONES][first + i].text);
	return out;
}

static void TestWords (void)
{
	char w[16][LSE_TEXT];
	CHECK (LSA_Words ("Hello, there! It's  \"Gordon\" - 42 times.", w, 16) == 5);
	CHECK (!strcmp (w[0], "hello") && !strcmp (w[1], "there") && !strcmp (w[2], "it's") && !strcmp (w[3], "gordon") && !strcmp (w[4], "times"));
	CHECK (LSA_Words ("don\xE2\x80\x99t stop", w, 16) == 2 && !strcmp (w[0], "don't"));
	CHECK (LSA_Words ("  ... 123 ", w, 16) == 0 && LSA_Words (NULL, w, 16) == 0);
	CHECK (LSA_Words ("a b c d e", w, 3) == 3);
}

static void TestPronounce (void)
{
	char ph[32][LSE_TEXT], line[256];
	static const struct
	{
		const char *word, *said;
	} known[] = {{"the", "DH AH"},		  {"cat", "K AE T"},		  {"make", "M EY K"},		 {"ship", "SH IH P"},
				 {"going", "G OW IH NG"}, {"boxes", "B AA K S IH Z"}, {"stopped", "S T AA P T"}, {"don't", "D OW N T"},
				 {"it's", "IH T S"},	  {"quake", "K W EY K"},	  {"night", "N AY T"},		 {"phone", "F OW N"}};
	for (size_t i = 0; i < sizeof (known) / sizeof (known[0]); ++i)
	{
		const int n = LSA_Pronounce (known[i].word, ph, 32);
		line[0] = 0;
		for (int j = 0; j < n; ++j)
			strcat (line, j ? " " : ""), strcat (line, ph[j]);
		if (strcmp (line, known[i].said))
			fprintf (stderr, "%s: got \"%s\", want \"%s\"\n", known[i].word, line, known[i].said);
		CHECK (!strcmp (line, known[i].said));
	}
	/* anything at all gives phonemes the mouth knows, at least one, and no more than asked for */
	static const char *const words[] = {
		"supercalifragilistic",
		"xyzzy",
		"rhythm",
		"queue",
		"schedule",
		"aaaa",
		"bcdfg",
		"i",
		"'",
		"o'clock",
		"the",
		"strengths",
		"knight",
		"wrote",
		"though",
		"vowel",
		"ZZZ"};
	for (size_t i = 0; i < sizeof (words) / sizeof (words[0]); ++i)
	{
		const int n = LSA_Pronounce (words[i], ph, 32);
		CHECK (n >= 1 && n <= 32);
		for (int j = 0; j < n; ++j)
			CHECK (LSM_KnownPhone (ph[j]));
	}
	CHECK (LSA_Pronounce ("elephant", ph, 3) == 3);
	NEAR (LSA_PhoneLength ("AA"), 0.11f, 1e-6);
	NEAR (LSA_PhoneLength ("T"), 0.06f, 1e-6);
}

static void TestNewLine (void)
{
	lipsync_doc_t *doc = Empty ();
	char		   why[128], text[256];
	size_t		   size;
	uint8_t		  *bytes = LSE_Write (doc, &size, why, sizeof (why));
	CHECK (bytes);
	lipsync_t *play = Lipsync_Read (bytes, size, why, sizeof (why));
	CHECK (play);
	Lipsync_Free (play);
	lipsync_doc_t *back = LSE_Read (bytes, size, why, sizeof (why));
	CHECK (back && back->numspans[LSE_WORDS] == 0 && LSE_Equal (doc, back));
	LSE_Free (back);
	free (bytes);
	CHECK (!LSE_New (0.0f, 10, 8000, "x.wav"));

	/* no words yet: the caption's text, when it has one, is where to start */
	LSA_Transcript (doc, text, sizeof (text));
	CHECK (!text[0]);
	LSE_SetInfo (doc, "transcript", "Hello world");
	LSA_Transcript (doc, text, sizeof (text));
	CHECK (!strcmp (text, "Hello world"));

	/* a transcript on it: every word is new, in the speech of the line */
	CHECK (LSA_SetTranscript (doc, "Hello there, Gordon Freeman.", 0.5f, 3.5f, why, sizeof (why)) == 4);
	CHECK (doc->numspans[LSE_WORDS] == 4);
	for (int i = 0; i < 4; ++i)
		CHECK (doc->spans[LSE_WORDS][i].unaligned);
	NEAR (doc->spans[LSE_WORDS][0].start, 0.5f, 1e-4);
	NEAR (doc->spans[LSE_WORDS][3].end, 3.5f, 1e-4);
	Valid (doc);
	LSA_Transcript (doc, text, sizeof (text));
	CHECK (!strcmp (text, "hello there gordon freeman"));
	CHECK (!LSA_SetTranscript (doc, "  ...  ", -1.0f, -1.0f, why, sizeof (why)) + 1 && strstr (why, "no words"));
	CHECK (doc->numspans[LSE_WORDS] == 4);

	/* the guess gives each word phonemes inside its time, and the flag stays until an aligner has been */
	CHECK (LSA_Guess (doc, 0) == 4);
	Valid (doc);
	CHECK (doc->numspans[LSE_PHONES] > 8);
	for (int i = 0; i < 4; ++i)
	{
		int first, count;
		LSE_PhonesOfWord (doc, i, &first, &count);
		CHECK (count >= 2 && doc->spans[LSE_WORDS][i].unaligned);
		NEAR (doc->spans[LSE_PHONES][first].start, doc->spans[LSE_WORDS][i].start, 1e-4);
		NEAR (doc->spans[LSE_PHONES][first + count - 1].end, doc->spans[LSE_WORDS][i].end, 1e-4);
	}
	CHECK (LSA_Guess (doc, 1) == 4);
	for (int i = 0; i < 4; ++i)
		CHECK (!doc->spans[LSE_WORDS][i].unaligned);
	CHECK (LSA_Guess (doc, 1) == 0);
	LSE_Free (doc);
}

/* "one two three four five" at 0.2 s a word from 1.0, phonemes by hand (K, AA each side of the word's middle) */
static lipsync_doc_t *Aligned (void)
{
	lipsync_doc_t			*doc = Empty ();
	static const char *const words[] = {"one", "two", "three", "four", "five"};
	char					 why[64];
	CHECK (LSA_SetTranscript (doc, "one two three four five", 1.0f, 2.0f, why, sizeof (why)) == 5);
	for (int i = 0; i < 5; ++i)
	{
		lse_span_t *w = &doc->spans[LSE_WORDS][i];
		CHECK (!strcmp (w->text, words[i]));
		w->start = 1.0f + 0.2f * (float)i;
		w->end = w->start + 0.2f;
	}
	for (int i = 0; i < 5; ++i)
	{
		const float a = 1.0f + 0.2f * (float)i;
		CHECK (LSE_SpanInsert (doc, LSE_PHONES, a + 0.05f, 0.05f, "K") >= 0);
		CHECK (LSE_SpanInsert (doc, LSE_PHONES, a + 0.12f, 0.06f, "AA") >= 0);
	}
	for (int i = 0; i < 5; ++i)
		doc->spans[LSE_WORDS][i].unaligned = 0;
	Valid (doc);
	CHECK (doc->numspans[LSE_PHONES] == 10);
	return doc;
}

static void TestRetype (void)
{
	char		   why[128], a[128], b[128];
	lipsync_doc_t *doc = Aligned ();
	lipsync_doc_t *orig = LSE_Clone (doc);

	/* the same words with other capitals and punctuation: nothing is new */
	CHECK (LSA_SetTranscript (doc, "One, two! Three four FIVE.", 1.0f, 2.0f, why, sizeof (why)) == 0);
	CHECK (LSE_Equal (doc, orig));

	/* one word retyped: only it is new, its time is its own, the phonemes of the others stay */
	CHECK (LSA_SetTranscript (doc, "one two seven four five", 1.0f, 2.0f, why, sizeof (why)) == 1);
	CHECK (doc->spans[LSE_WORDS][2].unaligned && !strcmp (doc->spans[LSE_WORDS][2].text, "seven"));
	NEAR (doc->spans[LSE_WORDS][2].start, 1.4f, 1e-4);
	NEAR (doc->spans[LSE_WORDS][2].end, 1.6f, 1e-4);
	CHECK (doc->numspans[LSE_PHONES] == 8);
	CHECK (!strcmp (Said (doc, 0, a), "K AA") && !strcmp (Said (doc, 4, b), "K AA") && !Said (doc, 2, a)[0]);
	lsa_window_t win[8];
	CHECK (LSA_Windows (doc, win, 8) == 1);
	CHECK (win[0].first == 2 && win[0].count == 1);
	NEAR (win[0].start, 1.4f, 1e-4);
	NEAR (win[0].end, 1.6f, 1e-4);
	LSA_WindowText (doc, &win[0], a, sizeof (a));
	CHECK (!strcmp (a, "seven"));
	CHECK (LSA_Guess (doc, 1) == 1);
	Valid (doc);
	CHECK (!strcmp (Said (doc, 2, a), "S EH V AH N") && !strcmp (Said (doc, 1, b), "K AA"));
	for (int i = 0; i < 5; ++i)
		CHECK (!doc->spans[LSE_WORDS][i].unaligned);

	/* a word added in the middle of a tight line takes room from the nearer neighbour, who is done again with it */
	LSE_Free (doc);
	doc = Aligned ();
	CHECK (LSA_SetTranscript (doc, "one two and three four five", 1.0f, 2.0f, why, sizeof (why)) == 2);
	CHECK (doc->numspans[LSE_WORDS] == 6);
	CHECK (doc->spans[LSE_WORDS][1].unaligned && doc->spans[LSE_WORDS][2].unaligned);
	CHECK (!doc->spans[LSE_WORDS][0].unaligned && !doc->spans[LSE_WORDS][3].unaligned && !doc->spans[LSE_WORDS][5].unaligned);
	NEAR (doc->spans[LSE_WORDS][1].start, 1.2f, 1e-4);
	NEAR (doc->spans[LSE_WORDS][2].end, 1.4f, 1e-4);
	CHECK (doc->numspans[LSE_PHONES] == 8);
	Valid (doc);
	CHECK (!strcmp (Said (doc, 4, a), "K AA") && !strcmp (Said (doc, 0, a), "K AA") && !strcmp (Said (doc, 3, a), "K AA"));
	CHECK (LSA_Windows (doc, win, 8) == 1 && win[0].first == 1 && win[0].count == 2);
	LSE_Free (doc);

	/* a word added where the speech has ended has no room, so the word before it is done again with it */
	doc = Aligned ();
	CHECK (LSA_SetTranscript (doc, "one two three four five six", 1.0f, 2.0f, why, sizeof (why)) == 2);
	CHECK (doc->spans[LSE_WORDS][4].unaligned && doc->spans[LSE_WORDS][5].unaligned && !doc->spans[LSE_WORDS][3].unaligned);
	NEAR (doc->spans[LSE_WORDS][4].start, 1.8f, 1e-4);
	NEAR (doc->spans[LSE_WORDS][5].end, 2.0f, 1e-4);
	Valid (doc);
	LSE_Free (doc);

	/* words taken out: their phonemes go, the others keep theirs and their places */
	doc = Aligned ();
	CHECK (LSA_SetTranscript (doc, "one three five", 1.0f, 2.0f, why, sizeof (why)) == 0);
	CHECK (doc->numspans[LSE_WORDS] == 3 && doc->numspans[LSE_PHONES] == 6);
	NEAR (doc->spans[LSE_WORDS][1].start, 1.4f, 1e-4);
	Valid (doc);
	LSE_Free (doc);

	/* words added past either end go in the speech after or before it */
	doc = Aligned ();
	CHECK (LSA_SetTranscript (doc, "well one two three four five now", 0.5f, 2.6f, why, sizeof (why)) == 2);
	NEAR (doc->spans[LSE_WORDS][0].start, 0.5f, 1e-4);
	NEAR (doc->spans[LSE_WORDS][0].end, 1.0f, 1e-4);
	NEAR (doc->spans[LSE_WORDS][6].start, 2.0f, 1e-4);
	NEAR (doc->spans[LSE_WORDS][6].end, 2.6f, 1e-4);
	Valid (doc);
	LSE_Free (doc);
	LSE_Free (orig);
}

static void TestEditFlags (void)
{
	lipsync_doc_t *doc = Aligned ();
	CHECK (LSE_SpanSetText (doc, LSE_WORDS, 1, "TWO") && !doc->spans[LSE_WORDS][1].unaligned);
	CHECK (LSE_SpanSetText (doc, LSE_WORDS, 1, "ten") && doc->spans[LSE_WORDS][1].unaligned);
	/* splitting a word that is new makes two new words; one that is not makes two that are not */
	const int s = LSE_SpanSplit (doc, LSE_WORDS, 3, 1.7f, "more");
	CHECK (s == 4 && !doc->spans[LSE_WORDS][3].unaligned && !doc->spans[LSE_WORDS][4].unaligned);
	const int ins = LSE_SpanInsert (doc, LSE_WORDS, 0.5f, 0.2f, "hey");
	CHECK (ins == 0 && doc->spans[LSE_WORDS][0].unaligned);
	/* undo keeps the flags: a clone has them */
	lipsync_doc_t *c = LSE_Clone (doc);
	CHECK (c->spans[LSE_WORDS][0].unaligned && c->spans[LSE_WORDS][2].unaligned && !c->spans[LSE_WORDS][1].unaligned);
	LSE_Free (c);
	/* a word with its phonemes taken away is stale though it is not flagged */
	lipsync_doc_t *d = Aligned ();
	CHECK (LSE_SpanDelete (d, LSE_PHONES, 4) && LSE_SpanDelete (d, LSE_PHONES, 4));
	lsa_window_t win[4];
	CHECK (LSA_Windows (d, win, 4) == 1 && win[0].first == 2 && win[0].count == 1);
	LSE_Free (d);
	/* nothing stale: no windows */
	d = Aligned ();
	CHECK (LSA_Windows (d, win, 4) == 0 && LSA_Guess (d, 1) == 0);
	LSE_Free (d);
	LSE_Free (doc);
}

/* What an aligner gives for "seven" in the window of the retyped word: a word and phonemes at times of its own. */
static lipsync_doc_t *Answer (int give_word, int give_phones, const char *word)
{
	lipsync_doc_t *a = Empty ();
	if (give_word)
		CHECK (LSE_SpanInsert (a, LSE_WORDS, 1.41f, 0.17f, word) == 0);
	if (give_word)
	{
		a->spans[LSE_WORDS][0].start = 1.43f;
		a->spans[LSE_WORDS][0].end = 1.57f;
	}
	if (give_phones)
	{
		static const char *const p[] = {"S", "EH", "V", "AH", "N"};
		for (int i = 0; i < 5; ++i)
			CHECK (LSE_SpanInsert (a, LSE_PHONES, 1.43f + 0.028f * (float)i + 0.001f, 0.026f, p[i]) >= 0);
	}
	return a;
}

static void TestMerge (void)
{
	char		   why[128], s[128];
	lipsync_doc_t *doc = Aligned ();
	lsa_window_t   win[4];
	CHECK (LSA_SetTranscript (doc, "one two seven four five", 1.0f, 2.0f, why, sizeof (why)) == 1);
	CHECK (LSA_Windows (doc, win, 4) == 1);
	lipsync_doc_t *ans = Answer (1, 1, "seven");
	CHECK (LSA_Merge (doc, win, 1, ans, why, sizeof (why)) == 0);
	LSE_Free (ans);
	Valid (doc);
	NEAR (doc->spans[LSE_WORDS][2].start, 1.43f, 1e-4);
	NEAR (doc->spans[LSE_WORDS][2].end, 1.57f, 1e-4);
	CHECK (!doc->spans[LSE_WORDS][2].unaligned);
	CHECK (!strcmp (Said (doc, 2, s), "S EH V AH N"));
	CHECK (doc->numspans[LSE_PHONES] == 8 + 5 && !strcmp (Said (doc, 1, s), "K AA") && !strcmp (Said (doc, 3, s), "K AA"));
	NEAR (doc->spans[LSE_PHONES][4].start, 1.43f, 2e-3);
	LSE_Free (doc);

	/* the aligner gave no phonemes: the word is guessed in the time it gave; no word at all: guessed between the others */
	doc = Aligned ();
	LSA_SetTranscript (doc, "one two seven four five", 1.0f, 2.0f, why, sizeof (why));
	LSA_Windows (doc, win, 4);
	ans = Answer (1, 0, "seven");
	CHECK (LSA_Merge (doc, win, 1, ans, why, sizeof (why)) == 1);
	LSE_Free (ans);
	CHECK (!strcmp (Said (doc, 2, s), "S EH V AH N"));
	NEAR (doc->spans[LSE_WORDS][2].start, 1.43f, 1e-4);
	LSE_Free (doc);
	doc = Aligned ();
	LSA_SetTranscript (doc, "one two seven four five", 1.0f, 2.0f, why, sizeof (why));
	LSA_Windows (doc, win, 4);
	ans = Answer (0, 0, "");
	CHECK (LSA_Merge (doc, win, 1, ans, why, sizeof (why)) == 1);
	LSE_Free (ans);
	Valid (doc);
	NEAR (doc->spans[LSE_WORDS][2].start, 1.4f, 1e-4);
	CHECK (!strcmp (Said (doc, 2, s), "S EH V AH N") && !doc->spans[LSE_WORDS][2].unaligned);
	LSE_Free (doc);

	/* a window that does not fit the line changes nothing */
	doc = Aligned ();
	lipsync_doc_t *same = LSE_Clone (doc);
	win[0] = (lsa_window_t){4, 3, 1.0f, 2.0f};
	ans = Answer (1, 1, "seven");
	CHECK (LSA_Merge (doc, win, 1, ans, why, sizeof (why)) == -1 && why[0] && LSE_Equal (doc, same));
	LSE_Free (ans);
	LSE_Free (same);
	LSE_Free (doc);

	/* a whole new line: the aligner's words in the window of the whole line */
	doc = Empty ();
	CHECK (LSA_SetTranscript (doc, "seven", 1.0f, 2.0f, why, sizeof (why)) == 1);
	CHECK (LSA_Windows (doc, win, 4) == 1 && win[0].first == 0 && win[0].count == 1);
	NEAR (win[0].start, 0.0f, 1e-6);
	NEAR (win[0].end, 6.0f, 1e-4);
	ans = Answer (1, 1, "Seven");
	CHECK (LSA_Merge (doc, win, 1, ans, why, sizeof (why)) == 0);
	CHECK (!strcmp (Said (doc, 0, s), "S EH V AH N"));
	LSE_Free (ans);
	LSE_Free (doc);
}

int main (void)
{
	TestWords ();
	TestPronounce ();
	TestNewLine ();
	TestRetype ();
	TestEditFlags ();
	TestMerge ();
	puts ("lipsync_align: ok");
	return 0;
}
