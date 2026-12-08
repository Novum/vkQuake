/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The Faceposer's parts that are not its screen: a .lipsync opened whole, edited, undone and redone, written back so
 * that the engine reads it and nothing it did not change is lost, and the mouth made again from changed phonemes. */
#include "lipsync_edit.h"
#include "lipsync_mouth.h"

#include <assert.h>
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

typedef struct
{
	uint8_t data[8192];
	size_t	size;
} buf_t;

static void Put (buf_t *b, const void *p, size_t n)
{
	assert (b->size + n <= sizeof (b->data));
	memcpy (b->data + b->size, p, n);
	b->size += n;
}
static void P32 (buf_t *b, uint32_t v)
{
	Put (b, &v, 4); /* little-endian hosts only, as the engine */
}
static void P16 (buf_t *b, uint16_t v)
{
	Put (b, &v, 2);
}
static void PF (buf_t *b, float f)
{
	Put (b, &f, 4);
}
static void Chunk (buf_t *out, const char *kind, const buf_t *body)
{
	static const uint8_t zero[4] = {0};
	Put (out, kind, 4);
	P32 (out, (uint32_t)body->size);
	Put (out, body->data, body->size);
	Put (out, zero, (4 - (body->size & 3)) & 3);
}

/* A file as the bake writes one, with a caption and a chunk of a kind not known, which names a string. */
static size_t MakeFile (uint8_t *out_data)
{
	/* the string table: offsets are fixed by hand */
	static const char strs[] = "\0tool\0test\0vo/t.wav\0jawOpen\0browDownLeft\0mop\0M\0AA\0P\0Hello there.\0Gus\0secret\0";
	enum
	{
		S_TOOL = 1,
		S_TEST = 6,
		S_SOUND = 11,
		S_JAW = 20,
		S_BROW = 28,
		S_MOP = 41,
		S_M = 45,
		S_AA = 47,
		S_P = 50,
		S_CAPTION = 52,
		S_GUS = 65,
		S_SECRET = 69
	};
	static buf_t s, info, head, shap, curv, word, phon, capt, xtra, out;
	memset (&out, 0, sizeof (out));
	s.size = info.size = head.size = shap.size = curv.size = word.size = phon.size = capt.size = xtra.size = 0;
	Put (&s, strs, sizeof (strs) - 1);
	P32 (&info, 1), P32 (&info, S_TOOL), P32 (&info, S_TEST);
	PF (&head, 60.0f), P32 (&head, 60), P32 (&head, 16000), PF (&head, 1.0f), P32 (&head, S_SOUND);
	P32 (&shap, 2), P32 (&shap, S_JAW), P32 (&shap, S_BROW);
	P32 (&curv, 3), P16 (&curv, 0), P16 (&curv, 0), P16 (&curv, 30), P16 (&curv, 65535), P16 (&curv, 30), P16 (&curv, 0);
	P32 (&curv, 2), P16 (&curv, 10), P16 (&curv, 32768), P16 (&curv, 40), P16 (&curv, 32768);
	P32 (&word, 1), P32 (&word, S_MOP), PF (&word, 0.2f), PF (&word, 0.7f);
	P32 (&phon, 3), P32 (&phon, S_M), PF (&phon, 0.2f), PF (&phon, 0.3f), P32 (&phon, S_AA), PF (&phon, 0.3f), PF (&phon, 0.6f), P32 (&phon, S_P),
		PF (&phon, 0.6f), PF (&phon, 0.7f);
	P32 (&capt, S_CAPTION), P32 (&capt, S_GUS);
	const uint8_t colour[4] = {255, 128, 0, 1};
	Put (&capt, colour, 4);
	P32 (&xtra, S_SECRET), P32 (&xtra, 0xdeadbeef);
	Put (&out, "QLIP", 4), P32 (&out, 1), P32 (&out, 10), P32 (&out, 0);
	Chunk (&out, "STRS", &s);
	Chunk (&out, "INFO", &info);
	Chunk (&out, "HEAD", &head);
	Chunk (&out, "SHAP", &shap);
	Chunk (&out, "CURV", &curv);
	Chunk (&out, "WORD", &word);
	Chunk (&out, "PHON", &phon);
	Chunk (&out, "CAPT", &capt);
	Chunk (&out, "XTRA", &xtra);
	buf_t empty = {{0}, 0};
	Chunk (&out, "ZERO", &empty);
	memcpy (out_data, out.data, out.size);
	return out.size;
}

/* A chunk's body in a file, or NULL. */
static const uint8_t *Find (const uint8_t *data, size_t size, const char *kind, uint32_t *length)
{
	uint32_t count;
	memcpy (&count, data + 8, 4);
	size_t at = 16;
	for (uint32_t c = 0; c < count && at + 8 <= size; ++c)
	{
		uint32_t n;
		memcpy (&n, data + at + 4, 4);
		if (!memcmp (data + at, kind, 4))
		{
			*length = n;
			return data + at + 8;
		}
		at += 8 + n + ((4 - (n & 3)) & 3);
	}
	return NULL;
}

static lipsync_doc_t *Again (const lipsync_doc_t *doc)
{
	size_t	 size;
	char	 why[256];
	uint8_t *data = LSE_Write (doc, &size, why, sizeof (why));
	CHECK (data);
	lipsync_t *ls = Lipsync_Read (data, size, why, sizeof (why));
	if (!ls)
		fprintf (stderr, "%s\n", why);
	CHECK (ls);
	Lipsync_Free (ls);
	lipsync_doc_t *back = LSE_Read (data, size, why, sizeof (why));
	CHECK (back);
	free (data);
	return back;
}

static void TestRoundTrip (void)
{
	uint8_t		   file[8192];
	const size_t   size = MakeFile (file);
	char		   why[256];
	lipsync_doc_t *doc = LSE_Read (file, size, why, sizeof (why));
	if (!doc)
		fprintf (stderr, "%s\n", why);
	CHECK (doc);
	CHECK (doc->rate == 60.0f && doc->frames == 60 && doc->sample_rate == 16000 && !strcmp (doc->sound, "vo/t.wav"));
	CHECK (doc->numcurves == 2 && doc->curves[0].numkeys == 3 && doc->curves[0].keys[1].frame == 30 && doc->curves[0].keys[1].value == 1.0f);
	CHECK (doc->numspans[LSE_WORDS] == 1 && !strcmp (doc->spans[LSE_WORDS][0].text, "mop"));
	CHECK (doc->numspans[LSE_PHONES] == 3 && !strcmp (doc->spans[LSE_PHONES][1].text, "AA"));
	CHECK (!strcmp (LSE_Info (doc, "tool"), "test"));
	CHECK (doc->capt && !strcmp (doc->capt_text, "Hello there.") && !strcmp (doc->capt_speaker, "Gus"));
	CHECK (doc->numextra == 2 && !memcmp (doc->extra[0].kind, "XTRA", 4) && doc->extra[1].size == 0);
	CHECK (!LSM_Stale (doc));

	/* written and read back the same, and writing it again gives the same bytes */
	size_t		   n1, n2;
	uint8_t		  *a = LSE_Write (doc, &n1, why, sizeof (why));
	lipsync_doc_t *back = Again (doc);
	uint8_t		  *b = LSE_Write (back, &n2, why, sizeof (why));
	CHECK (a && b && n1 == n2 && !memcmp (a, b, n1));
	CHECK (LSE_Equal (doc, back));
	/* the engine plays it the same */
	lipsync_t *ls = Lipsync_Read (a, n1, why, sizeof (why)), *orig = Lipsync_Read (file, size, why, sizeof (why));
	CHECK (ls && orig && ls->numcurves == orig->numcurves);
	for (int c = 0; c < ls->numcurves; ++c)
		for (float t = 0.0f; t < 1.2f; t += 0.01f)
			NEAR (Lipsync_Sample (ls, c, t), Lipsync_Sample (orig, c, t), 1e-6);
	/* and shows the same caption */
	CHECK (ls->caption && !strcmp (ls->caption, "Hello there.") && ls->speaker && !strcmp (ls->speaker, "Gus"));
	CHECK (ls->has_color && ls->color[0] == 1.0f && ls->color[2] == 0.0f);
	Lipsync_Free (ls);
	Lipsync_Free (orig);
	/* the chunk not known is as it was, and the string it names is still at its offset */
	uint32_t	   len, strs_len, capt_len;
	const uint8_t *x = Find (a, n1, "XTRA", &len), *strs = Find (a, n1, "STRS", &strs_len), *capt = Find (a, n1, "CAPT", &capt_len);
	CHECK (x && len == 8 && strs && capt && capt_len == 12);
	uint32_t off, magic, ct, cs;
	memcpy (&off, x, 4), memcpy (&magic, x + 4, 4), memcpy (&ct, capt, 4), memcpy (&cs, capt + 4, 4);
	CHECK (magic == 0xdeadbeef && off < strs_len && !strcmp ((const char *)strs + off, "secret"));
	CHECK (!strcmp ((const char *)strs + ct, "Hello there.") && !strcmp ((const char *)strs + cs, "Gus"));
	CHECK (capt[8] == 255 && capt[9] == 128 && capt[10] == 0 && capt[11] == 1);
	CHECK (Find (a, n1, "ZERO", &len) && len == 0);
	free (a), free (b);
	LSE_Free (back);

	/* without chunks of unknown kinds the string table is made afresh, and holds only what is used */
	for (int i = 0; i < doc->numextra; ++i)
		free (doc->extra[i].data);
	doc->numextra = 0;
	a = LSE_Write (doc, &n1, why, sizeof (why));
	strs = Find (a, n1, "STRS", &strs_len);
	CHECK (strs && !memmem (strs, strs_len, "secret", 6));
	free (a);

	/* refused: a rate not above zero */
	doc->rate = 0.0f;
	CHECK (!LSE_Write (doc, &n1, why, sizeof (why)));
	LSE_Free (doc);
	/* and a broken file is not opened */
	CHECK (!LSE_Read (file, 40, why, sizeof (why)));
}

static lipsync_doc_t *Open (void)
{
	uint8_t		 file[8192];
	const size_t size = MakeFile (file);
	char		 why[256];
	return LSE_Read (file, size, why, sizeof (why));
}

static void TestSpans (void)
{
	lipsync_doc_t *doc = Open ();
	CHECK (doc);
	lse_span_t *p = doc->spans[LSE_PHONES];
	CHECK (LSE_SpanAt (doc, LSE_PHONES, 0.45f) == 1 && LSE_SpanAt (doc, LSE_PHONES, 0.1f) == -1);
	/* moving is held by the neighbours: M, AA and P touch, so AA cannot move */
	CHECK (!LSE_SpanMove (doc, LSE_PHONES, 1, 0.05f));
	/* an edge, linked: AA's start goes back and M's end with it */
	CHECK (LSE_SpanSetEdge (doc, LSE_PHONES, 1, 0, 0.25f, 1));
	NEAR (p[1].start, 0.25f, 1e-6);
	NEAR (p[0].end, 0.25f, 1e-6);
	/* not past the neighbour's own start */
	CHECK (LSE_SpanSetEdge (doc, LSE_PHONES, 1, 0, -1.0f, 1));
	NEAR (p[1].start, p[0].start + LSE_MIN_SPAN, 1e-6);
	NEAR (p[0].end, p[1].start, 1e-6);
	/* M can move left, as far as the start of the line */
	CHECK (LSE_SpanMove (doc, LSE_PHONES, 0, -0.5f));
	NEAR (p[0].start, 0.0f, 1e-6);
	NEAR (p[0].end, LSE_MIN_SPAN, 1e-6);
	/* and back no further than AA */
	CHECK (LSE_SpanMove (doc, LSE_PHONES, 0, 0.5f));
	NEAR (p[0].end, p[1].start, 1e-6);
	/* not linked: AA's end comes in and P stays */
	CHECK (LSE_SpanSetEdge (doc, LSE_PHONES, 1, 1, 0.5f, 0));
	NEAR (p[1].end, 0.5f, 1e-6);
	NEAR (p[2].start, 0.6f, 1e-6);
	/* and not linked it cannot go past P's start */
	CHECK (LSE_SpanSetEdge (doc, LSE_PHONES, 1, 1, 0.9f, 0));
	NEAR (p[1].end, 0.6f, 1e-6);
	CHECK (LSE_SpanSetEdge (doc, LSE_PHONES, 1, 1, 0.5f, 0));
	/* a gap takes a new one, in time order */
	const int at = LSE_SpanInsert (doc, LSE_PHONES, 0.55f, 0.08f, "N");
	CHECK (at == 2);
	p = doc->spans[LSE_PHONES];
	CHECK (doc->numspans[LSE_PHONES] == 4 && !strcmp (p[2].text, "N") && p[2].start >= p[1].end - 1e-6f && p[2].end <= p[3].start + 1e-6f);
	NEAR (p[2].end - p[2].start, 0.08f, 1e-5);
	/* inside one there is no room; nor in a gap too small */
	CHECK (LSE_SpanInsert (doc, LSE_PHONES, 0.4f, 0.08f, "N") == -1);
	CHECK (LSE_SpanInsert (doc, LSE_PHONES, 0.95f, 0.5f, "S") == 4);
	NEAR (doc->spans[LSE_PHONES][4].end, 1.0f, 1e-6);
	/* split, retype, delete */
	const int second = LSE_SpanSplit (doc, LSE_PHONES, 1, 0.3f, "AE");
	CHECK (second == 2 && !strcmp (doc->spans[LSE_PHONES][2].text, "AE"));
	NEAR (doc->spans[LSE_PHONES][1].end, 0.3f, 1e-6);
	NEAR (doc->spans[LSE_PHONES][2].start, 0.3f, 1e-6);
	CHECK (LSE_SpanSplit (doc, LSE_PHONES, 1, 0.051f, "X") == -1);
	CHECK (LSE_SpanSetText (doc, LSE_PHONES, 2, "IY") && !strcmp (doc->spans[LSE_PHONES][2].text, "IY"));
	CHECK (!LSE_SpanSetText (doc, LSE_PHONES, 2, ""));
	CHECK (LSE_SpanDelete (doc, LSE_PHONES, 0) && doc->numspans[LSE_PHONES] == 5 && !strcmp (doc->spans[LSE_PHONES][0].text, "AA"));
	CHECK (!LSE_SpanDelete (doc, LSE_PHONES, 9));
	int first, count;
	LSE_PhonesOfWord (doc, 0, &first, &count);
	CHECK (first == 0 && count == 4);
	CHECK (LSM_Stale (doc));
	/* all of it written and read back */
	lipsync_doc_t *back = Again (doc);
	CHECK (back->numspans[LSE_PHONES] == 5 && !strcmp (back->spans[LSE_PHONES][1].text, "IY"));
	CHECK (LSE_Equal (doc, back));
	LSE_Free (back);
	LSE_Free (doc);
}

static void TestKeys (void)
{
	lipsync_doc_t *doc = Open ();
	const int	   jaw = LSE_FindCurve (doc, "jawOpen");
	CHECK (jaw == 0 && LSE_FindCurve (doc, "nope") == -1);
	NEAR (LSE_Sample (doc, jaw, 15.0f), 0.5f, 1e-6);
	CHECK (LSE_KeySet (doc, jaw, 15, 0.9f) == 1 && doc->curves[jaw].numkeys == 4);
	CHECK (LSE_KeySet (doc, jaw, 15, 2.0f) == 1 && doc->curves[jaw].keys[1].value == 1.0f); /* the same frame: changed, and kept to 1 */
	CHECK (LSE_KeyAt (doc, jaw, 15) == 1 && LSE_KeyAt (doc, jaw, 16) == -1);
	/* moved no further than its neighbours */
	CHECK (LSE_KeyMove (doc, jaw, 1, 100, 0.25f) == 1 && doc->curves[jaw].keys[1].frame == 29);
	CHECK (LSE_KeyMove (doc, jaw, 1, -5, -1.0f) == 1 && doc->curves[jaw].keys[1].frame == 1 && doc->curves[jaw].keys[1].value == 0.0f);
	CHECK (LSE_KeyDelete (doc, jaw, 1) && doc->curves[jaw].numkeys == 3 && !LSE_KeyDelete (doc, jaw, 7));
	CHECK (LSE_KeySet (doc, jaw, 61, 0.5f) == -1); /* past the end of the line */
	/* a new curve, written once it has keys, and not before */
	const int smile = LSE_AddCurve (doc, "mouthSmileLeft");
	CHECK (smile == 2 && LSE_AddCurve (doc, "mouthSmileLeft") == 2);
	lipsync_doc_t *back = Again (doc);
	CHECK (back->numcurves == 2);
	LSE_Free (back);
	CHECK (LSE_KeySet (doc, smile, 20, 0.3f) == 0);
	back = Again (doc);
	CHECK (back->numcurves == 3 && LSE_FindCurve (back, "mouthSmileLeft") == 2);
	LSE_Free (back);
	/* a dense curve to keys within the tolerance, as the bake does it */
	float dense[200];
	for (int i = 0; i < 200; ++i)
		dense[i] = 0.5f + 0.4f * sinf ((float)i * 0.07f);
	LSE_SetDense (doc, smile, dense, 200, 0.004f);
	CHECK (doc->curves[smile].numkeys > 2 && doc->curves[smile].numkeys < 70);
	for (int i = 0; i < 200; ++i)
		NEAR (LSE_Sample (doc, smile, (float)i), dense[i], 0.004 + 1.0 / 65535 + 1e-5);
	float flat[50] = {0};
	LSE_SetDense (doc, smile, flat, 50, 0.004f);
	CHECK (doc->curves[smile].numkeys == 0);
	LSE_DropEmpty (doc);
	CHECK (doc->numcurves == 2);
	LSE_Free (doc);
}

static void TestUndo (void)
{
	lipsync_doc_t *doc = Open (), *start = LSE_Clone (doc);
	lse_history_t  h;
	memset (&h, 0, sizeof (h));
	CHECK (!LSE_Undo (&h, &doc));
	LSE_HistoryPush (&h, doc, "retype");
	LSE_SpanSetText (doc, LSE_PHONES, 1, "UW");
	lipsync_doc_t *changed = LSE_Clone (doc);
	LSE_HistoryPush (&h, doc, "key");
	LSE_KeySet (doc, 0, 5, 0.7f);
	CHECK (!strcmp (LSE_Undo (&h, &doc), "key") && LSE_Equal (doc, changed));
	CHECK (!strcmp (LSE_Undo (&h, &doc), "retype") && LSE_Equal (doc, start));
	CHECK (!LSE_Undo (&h, &doc));
	CHECK (!strcmp (LSE_Redo (&h, &doc), "retype") && LSE_Equal (doc, changed));
	/* a new change forgets what could be redone */
	LSE_HistoryPush (&h, doc, "delete");
	LSE_SpanDelete (doc, LSE_PHONES, 0);
	CHECK (!LSE_Redo (&h, &doc));
	CHECK (!strcmp (LSE_Undo (&h, &doc), "delete") && LSE_Equal (doc, changed));
	/* dropped: a change that did nothing */
	LSE_HistoryPush (&h, doc, "nothing");
	LSE_HistoryDrop (&h);
	CHECK (h.numundo == 1);
	/* no more than it keeps; the oldest go */
	for (int i = 0; i < LSE_UNDO_MOST + 10; ++i)
	{
		LSE_HistoryPush (&h, doc, "key");
		LSE_KeySet (doc, 0, 1 + (uint32_t)i % 50, 0.1f);
	}
	CHECK (h.numundo == LSE_UNDO_MOST);
	int undone = 0;
	while (LSE_Undo (&h, &doc))
		++undone;
	CHECK (undone == LSE_UNDO_MOST);
	LSE_HistoryClear (&h);
	LSE_Free (doc), LSE_Free (start), LSE_Free (changed);
}

static float At (const lipsync_doc_t *doc, const char *name, float seconds)
{
	const int c = LSE_FindCurve (doc, name);
	return c < 0 ? 0.0f : LSE_Sample (doc, c, seconds * doc->rate);
}

static void TestDerive (void)
{
	lipsync_doc_t *doc = Open ();
	/* a line of its own: "mop", 1 s at 60 keys a second */
	lsm_settings_t s;
	LSM_Settings (doc, &s);
	CHECK (s.fps == 60.0f && s.lead > 0.03f && s.jaw == 1.0f);
	char why[256];
	CHECK (LSM_Rederive (doc, NULL, &s, 0.004f, 1, why, sizeof (why)));
	CHECK (!LSM_Stale (doc));
	/* lips shut for M and P, the jaw open for AA; the brow (not the mouth's) as it was */
	const float m = 0.25f - s.lead, aa = 0.45f - s.lead, pp = 0.65f - s.lead;
	CHECK (At (doc, "jawOpen", m) <= 0.06f && At (doc, "mouthPressLeft", m) >= 0.5f);
	CHECK (At (doc, "jawOpen", pp) <= 0.06f && At (doc, "mouthClose", pp) >= 2.0f * At (doc, "jawOpen", pp) - 0.01f);
	CHECK (At (doc, "jawOpen", aa) > 0.3f);
	NEAR (At (doc, "browDownLeft", 0.5f), 32768.0f / 65535.0f, 1e-6);

	/* what the bake added to the mouth stays when the phonemes change: here a smile held through the line */
	const int	smile = LSE_AddCurve (doc, "mouthSmileLeft");
	const float before_aa = At (doc, "mouthSmileLeft", aa);
	float	   *dense = (float *)malloc (sizeof (float) * (doc->frames + 1));
	for (uint32_t i = 0; i <= doc->frames; ++i)
		dense[i] = LSE_Sample (doc, smile, (float)i) + 0.2f;
	LSE_SetDense (doc, smile, dense, (int)doc->frames + 1, 0.004f);
	free (dense);
	const float brow = At (doc, "browDownLeft", 0.5f);
	LSE_SpanSetText (doc, LSE_PHONES, 1, "UW");
	CHECK (LSM_Stale (doc));
	CHECK (LSM_Rederive (doc, NULL, &s, 0.004f, 0, why, sizeof (why)));
	CHECK (!LSM_Stale (doc));
	/* rounded now, the jaw nearly shut; the smile's own 0.2 still there before the line; the brow not touched */
	CHECK (At (doc, "mouthPucker", aa) > 0.4f && At (doc, "jawOpen", aa) < 0.2f);
	NEAR (At (doc, "mouthSmileLeft", 0.0f), 0.2f, 0.01);
	CHECK (At (doc, "mouthSmileLeft", aa) <= before_aa + 0.2f + 0.01f);
	NEAR (At (doc, "browDownLeft", 0.5f), brow, 1e-6);
	/* and M still shut, whatever was added */
	CHECK (At (doc, "jawOpen", m) <= 0.06f);
	/* made again from the same phonemes, nothing moves */
	lipsync_doc_t *same = LSE_Clone (doc);
	CHECK (LSM_Rederive (doc, NULL, &s, 0.004f, 0, why, sizeof (why)));
	CHECK (LSE_Equal (doc, same));
	LSE_Free (same);
	/* an ARPAbet the rules do not know is AH's mouth, and is still kept as typed */
	CHECK (LSM_KnownPhone ("SH") && !LSM_KnownPhone ("XX"));
	LSE_SpanSetText (doc, LSE_PHONES, 1, "AH");
	CHECK (LSM_Rederive (doc, NULL, &s, 0.004f, 1, why, sizeof (why)));
	const float ah = At (doc, "jawOpen", aa);
	LSE_SpanSetText (doc, LSE_PHONES, 1, "XX");
	CHECK (LSM_Rederive (doc, NULL, &s, 0.004f, 1, why, sizeof (why)));
	CHECK (ah > 0.15f && At (doc, "jawOpen", aa) == ah && !strcmp (doc->spans[LSE_PHONES][1].text, "XX"));
	lipsync_doc_t *back = Again (doc);
	CHECK (!strcmp (back->spans[LSE_PHONES][1].text, "XX"));
	LSE_Free (back);
	LSE_Free (doc);
}

static void TestWav (void)
{
	/* 16-bit stereo: the mean of the two */
	uint8_t wav[44 + 8];
	memcpy (wav, "RIFF", 4);
	const uint32_t riff = 36 + 8, fmt = 16, rate = 8000, bytes = rate * 4, data = 8;
	const uint16_t pcm = 1, ch = 2, align = 4, bits = 16;
	memcpy (wav + 4, &riff, 4), memcpy (wav + 8, "WAVEfmt ", 8), memcpy (wav + 16, &fmt, 4), memcpy (wav + 20, &pcm, 2), memcpy (wav + 22, &ch, 2);
	memcpy (wav + 24, &rate, 4), memcpy (wav + 28, &bytes, 4), memcpy (wav + 32, &align, 2), memcpy (wav + 34, &bits, 2), memcpy (wav + 36, "data", 4);
	memcpy (wav + 40, &data, 4);
	const int16_t s[4] = {16384, 0, -32768, -32768};
	memcpy (wav + 44, s, 8);
	float *x;
	int	   n, r;
	char   why[128];
	CHECK (LSM_ReadWav (wav, sizeof (wav), &x, &n, &r, why, sizeof (why)));
	CHECK (n == 2 && r == 8000);
	NEAR (x[0], 0.25f, 1e-6);
	NEAR (x[1], -1.0f, 1e-6);
	free (x);
	CHECK (!LSM_ReadWav (wav, 20, &x, &n, &r, why, sizeof (why)));
}

int main (void)
{
	TestRoundTrip ();
	TestSpans ();
	TestKeys ();
	TestUndo ();
	TestDerive ();
	TestWav ();
	printf ("faceposer_test: all passed\n");
	return 0;
}
