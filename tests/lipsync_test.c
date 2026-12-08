/* Quiver lip sync: sidecars read, checked and sampled, and broken files refused. No engine.
 * Given paths, it also reads those files and says what is in them (tests/lipsync_tool_test.py gives it what the bake
 * tool writes). */
#undef NDEBUG
#include "lipsync.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- A file put together in memory ---- */

typedef struct
{
	unsigned char *data;
	size_t		   size, capacity;
} buffer_t;

static void bytes (buffer_t *b, const void *p, size_t n)
{
	if (b->size + n > b->capacity)
	{
		b->capacity = (b->size + n) * 2 + 64;
		b->data = realloc (b->data, b->capacity);
		assert (b->data);
	}
	memcpy (b->data + b->size, p, n);
	b->size += n;
}
static void u32 (buffer_t *b, uint32_t v)
{
	unsigned char p[4] = {v & 255, (v >> 8) & 255, (v >> 16) & 255, v >> 24};
	bytes (b, p, 4);
}
static void u16 (buffer_t *b, uint16_t v)
{
	unsigned char p[2] = {v & 255, v >> 8};
	bytes (b, p, 2);
}
static void f32 (buffer_t *b, float f)
{
	uint32_t v;
	memcpy (&v, &f, 4);
	u32 (b, v);
}

typedef struct
{
	buffer_t file, strings;
	int		 chunks;
} writer_t;

static uint32_t str (writer_t *w, const char *s)
{
	if (!w->strings.size) bytes (&w->strings, "", 1);
	for (size_t at = 0; at < w->strings.size; at += strlen ((char *)w->strings.data + at) + 1)
		if (!strcmp ((char *)w->strings.data + at, s)) return (uint32_t)at;
	const uint32_t at = (uint32_t)w->strings.size;
	bytes (&w->strings, s, strlen (s) + 1);
	return at;
}

static void chunk (writer_t *w, const char *id, const buffer_t *payload)
{
	bytes (&w->file, id, 4);
	u32 (&w->file, (uint32_t)payload->size);
	bytes (&w->file, payload->data, payload->size);
	static const unsigned char zero[4];
	bytes (&w->file, zero, (4 - (payload->size & 3)) & 3);
	w->chunks++;
}

static buffer_t finish (writer_t *w, uint32_t version)
{
	buffer_t out = {0};
	bytes (&out, LIPSYNC_MAGIC, 4);
	u32 (&out, version);
	u32 (&out, (uint32_t)w->chunks + 1);
	u32 (&out, 0);
	bytes (&out, "STRS", 4);
	u32 (&out, (uint32_t)w->strings.size);
	bytes (&out, w->strings.data, w->strings.size);
	static const unsigned char zero[4];
	bytes (&out, zero, (4 - (w->strings.size & 3)) & 3);
	bytes (&out, w->file.data, w->file.size);
	free (w->file.data);
	free (w->strings.data);
	return out;
}

typedef struct
{
	float	 rate;
	int		 repeat_key;	/* two keys on one frame */
	int		 repeat_name;	/* a shape named twice */
	int		 unknown_chunk; /* a kind the engine does not know, before CURV */
	int		 short_curve;	/* CURV says more keys than it holds */
	uint32_t name_offset;	/* added to the second shape's name */
	int		 no_head;
	const char *transcript;	  /* INFO's, as the bake tool writes it */
	const char *capt_text;	  /* a CAPT chunk: its words ("" for none), */
	const char *capt_speaker; /* who says them, */
	int			capt_color;	  /* 0xRRGGBB when the high byte is 1, */
	int			capt_extra;	  /* and bytes a later version may have put after it */
	uint32_t	capt_offset;  /* added to its words' offset */
	int			capt_short;	  /* cut short */
	uint32_t	word_offset;  /* added to the first word's offset */
} variant_t;

/* Two shapes at 60 keys a second over a second: jawOpen up to 1 at frame 30 and back, mouthPucker held at a half. */
static buffer_t sidecar (variant_t v, uint32_t version)
{
	writer_t w = {0};
	buffer_t p = {0};
	if (!v.no_head)
	{
		f32 (&p, v.rate ? v.rate : 60.0f);
		u32 (&p, 60);
		u32 (&p, 48000);
		f32 (&p, 1.0f);
		u32 (&p, str (&w, "vo/ada_hello.wav"));
		chunk (&w, "HEAD", &p);
	}
	if (v.unknown_chunk)
	{
		p.size = 0;
		bytes (&p, "later", 5); /* an odd length, padded */
		chunk (&w, "EMOT", &p);
	}
	p.size = 0;
	u32 (&p, 2);
	u32 (&p, str (&w, "jawOpen"));
	u32 (&p, str (&w, v.repeat_name ? "jawOpen" : "mouthPucker") + v.name_offset);
	chunk (&w, "SHAP", &p);
	p.size = 0;
	u32 (&p, v.short_curve ? 40 : 3); /* jawOpen: 0 at 0, 1 at 30, 0 at 60 */
	u16 (&p, 0), u16 (&p, 0);
	u16 (&p, 30), u16 (&p, 65535);
	u16 (&p, v.repeat_key ? 0 : 30), u16 (&p, 0);
	u32 (&p, 1); /* mouthPucker: one key, half */
	u16 (&p, 10), u16 (&p, 32768);
	chunk (&w, "CURV", &p);
	p.size = 0;
	u32 (&p, 2); /* words, for captions when nothing else says what is said */
	u32 (&p, str (&w, "hello") + v.word_offset), f32 (&p, 0.1f), f32 (&p, 0.6f);
	u32 (&p, str (&w, "there")), f32 (&p, 0.6f), f32 (&p, 0.9f);
	chunk (&w, "WORD", &p);
	if (v.transcript)
	{
		p.size = 0;
		u32 (&p, 2);
		u32 (&p, str (&w, "tool")), u32 (&p, str (&w, "test"));
		u32 (&p, str (&w, "transcript")), u32 (&p, str (&w, v.transcript));
		chunk (&w, "INFO", &p);
	}
	if (v.capt_text)
	{
		p.size = 0;
		u32 (&p, str (&w, v.capt_text) + v.capt_offset);
		u32 (&p, str (&w, v.capt_speaker ? v.capt_speaker : ""));
		const unsigned char rgb[4] = {(v.capt_color >> 16) & 255, (v.capt_color >> 8) & 255, v.capt_color & 255, (v.capt_color >> 24) & 1};
		bytes (&p, rgb, 4);
		if (v.capt_extra) bytes (&p, "later!", 6);
		if (v.capt_short) p.size = 11;
		chunk (&w, "CAPT", &p);
	}
	free (p.data);
	return finish (&w, version);
}

static int near (float a, float b)
{
	return fabsf (a - b) < 1e-3f;
}

static void test_reads_and_samples (void)
{
	buffer_t   b = sidecar ((variant_t){0}, LIPSYNC_VERSION);
	char	   why[256] = "";
	lipsync_t *ls = Lipsync_Read (b.data, b.size, why, sizeof (why));
	if (!ls) printf ("refused: %s\n", why);
	assert (ls);
	assert (ls->rate == 60.0f && ls->frames == 60 && ls->sample_rate == 48000 && near (ls->duration, 1.0f));
	assert (!strcmp (ls->sound, "vo/ada_hello.wav"));
	assert (ls->numcurves == 2);
	const int jaw = Lipsync_FindCurve (ls, "jawOpen"), pucker = Lipsync_FindCurve (ls, "mouthPucker");
	assert (jaw == 0 && pucker == 1 && Lipsync_FindCurve (ls, "eyeBlinkLeft") == -1);
	assert (ls->curves[jaw].numkeys == 3 && ls->curves[jaw].frames[2] == 60);
	/* straight lines between keys, held before the first and after the last */
	assert (near (Lipsync_Sample (ls, jaw, 0.0f), 0.0f));
	assert (near (Lipsync_Sample (ls, jaw, 0.25f), 0.5f));
	assert (near (Lipsync_Sample (ls, jaw, 0.5f), 1.0f));
	assert (near (Lipsync_Sample (ls, jaw, 0.625f), 0.75f));
	assert (near (Lipsync_Sample (ls, jaw, 5.0f), 0.0f));
	assert (near (Lipsync_Sample (ls, jaw, -1.0f), 0.0f));
	assert (near (Lipsync_Sample (ls, pucker, 0.0f), 32768.0f / 65535.0f));
	assert (near (Lipsync_Sample (ls, pucker, 9.0f), 32768.0f / 65535.0f));
	assert (Lipsync_Sample (ls, 7, 0.5f) == 0.0f && Lipsync_Sample (ls, -1, 0.5f) == 0.0f);
	assert (near (Lipsync_Sample (ls, jaw, NAN), 0.0f));

	/* bound to a model's morphs by name: a model without mouthPucker gets only the jaw */
	const char names[3][LIPSYNC_NAME] = {"eyeBlinkLeft", "jawOpen", "cheekPuff"};
	int		   map[2];
	assert (Lipsync_Bind (ls, names, 3, map) == 1);
	assert (map[0] == 1 && map[1] == -1);
	float weights[3] = {0.25f, 0.0f, 0.0f};
	Lipsync_AddWeights (ls, map, 0.25f, 2.0f, weights);
	assert (near (weights[0], 0.25f) && near (weights[1], 1.0f) && weights[2] == 0.0f);
	Lipsync_Free (ls);
	free (b.data);
}

static void test_passes_over_what_it_does_not_know (void)
{
	buffer_t   b = sidecar ((variant_t){.unknown_chunk = 1}, LIPSYNC_VERSION);
	lipsync_t *ls = Lipsync_Read (b.data, b.size, NULL, 0);
	assert (ls && ls->numcurves == 2 && near (Lipsync_Sample (ls, 0, 0.5f), 1.0f));
	Lipsync_Free (ls);
	free (b.data);
}

static void refused (variant_t v, uint32_t version, const char *expect);

static void test_captions (void)
{
	char	   why[256] = "";
	lipsync_t *ls;
	buffer_t   b;
#define READ(...)                                                              \
	b = sidecar ((variant_t){__VA_ARGS__}, LIPSYNC_VERSION);                   \
	ls = Lipsync_Read (b.data, b.size, why, sizeof (why));                     \
	if (!ls) printf ("refused: %s\n", why);                                    \
	assert (ls);                                                               \
	free (b.data)
	/* a file from before captions: its words put together */
	READ (0);
	assert (ls->caption && !strcmp (ls->caption, "hello there") && !ls->speaker && !ls->has_color);
	Lipsync_Free (ls);
	/* the transcript it was baked from is what it says, before its words */
	READ (.transcript = "Hello, there.");
	assert (!strcmp (ls->caption, "Hello, there.") && !ls->speaker);
	Lipsync_Free (ls);
	/* a CAPT is what it says, with who and in what colour; the curves are as they were */
	READ (.transcript = "Hello, there.", .capt_text = "Well, hello there!", .capt_speaker = "Ada", .capt_color = 0x01ffd166);
	assert (!strcmp (ls->caption, "Well, hello there!") && !strcmp (ls->speaker, "Ada") && ls->has_color);
	assert (near (ls->color[0], 1.0f) && near (ls->color[1], 209.0f / 255.0f) && near (ls->color[2], 102.0f / 255.0f));
	assert (ls->numcurves == 2 && near (Lipsync_Sample (ls, 0, 0.5f), 1.0f));
	Lipsync_Free (ls);
	/* no colour flag: no colour, whatever the bytes are; bytes after the twelve are for a later version */
	READ (.capt_text = "Hi.", .capt_color = 0x00ffffff, .capt_extra = 1);
	assert (!strcmp (ls->caption, "Hi.") && !ls->speaker && !ls->has_color);
	Lipsync_Free (ls);
	/* empty words: this line has no caption, though it has a transcript */
	READ (.transcript = "Hello, there.", .capt_text = "");
	assert (ls->caption && !ls->caption[0]);
	Lipsync_Free (ls);
	/* words with a name that is not in the string table: the line is refused, as for any chunk that does not hold */
	refused ((variant_t){.capt_text = "Hi.", .capt_offset = 4000}, LIPSYNC_VERSION, "CAPT");
	refused ((variant_t){.capt_text = "Hi.", .capt_short = 1}, LIPSYNC_VERSION, "CAPT");
	/* words that are damaged are only no caption: the line still plays */
	READ (.word_offset = 4000);
	assert (!ls->caption && ls->numcurves == 2);
	Lipsync_Free (ls);
#undef READ
}

static void refused (variant_t v, uint32_t version, const char *expect)
{
	buffer_t   b = sidecar (v, version);
	char	   why[256] = "";
	lipsync_t *ls = Lipsync_Read (b.data, b.size, why, sizeof (why));
	if (ls || !strstr (why, expect)) printf ("expected a refusal with \"%s\", got \"%s\"\n", expect, ls ? "(read)" : why);
	assert (!ls && strstr (why, expect));
	free (b.data);
}

static void test_refuses_broken_files (void)
{
	refused ((variant_t){0}, 2, "version 2");
	refused ((variant_t){.rate = -60.0f}, LIPSYNC_VERSION, "key rate");
	refused ((variant_t){.repeat_key = 1}, LIPSYNC_VERSION, "two keys on frame");
	refused ((variant_t){.repeat_name = 1}, LIPSYNC_VERSION, "named twice");
	refused ((variant_t){.short_curve = 1}, LIPSYNC_VERSION, "run past CURV");
	refused ((variant_t){.name_offset = 4000}, LIPSYNC_VERSION, "string table");
	refused ((variant_t){.no_head = 1}, LIPSYNC_VERSION, "HEAD");
	char why[256];
	assert (!Lipsync_Read ("RIFF0000WAVEfmt ", 16, why, sizeof (why)) && strstr (why, "not a lip sync"));
	assert (!Lipsync_Read (NULL, 0, why, sizeof (why)));

	/* every shorter file is refused or read whole, never read past; and so is every file with a bit flipped */
	buffer_t b = sidecar ((variant_t){0}, LIPSYNC_VERSION);
	for (size_t n = 0; n < b.size; ++n)
	{
		unsigned char *copy = malloc (n ? n : 1);
		memcpy (copy, b.data, n);
		lipsync_t *ls = Lipsync_Read (copy, n, why, sizeof (why));
		Lipsync_Free (ls);
		free (copy);
	}
	for (size_t bit = 0; bit < b.size * 8; ++bit)
	{
		unsigned char *copy = malloc (b.size);
		memcpy (copy, b.data, b.size);
		copy[bit / 8] ^= (unsigned char)(1u << (bit % 8));
		lipsync_t *ls = Lipsync_Read (copy, b.size, why, sizeof (why));
		if (ls)
			for (int c = 0; c < ls->numcurves; ++c)
			{
				for (uint32_t k = 1; k < ls->curves[c].numkeys; ++k)
					assert (ls->curves[c].frames[k] > ls->curves[c].frames[k - 1]);
				for (float t = -0.5f; t < 3.0f; t += 0.1f)
				{
					const float s = Lipsync_Sample (ls, c, t);
					assert (s >= 0.0f && s <= 1.0f);
				}
			}
		Lipsync_Free (ls);
		free (copy);
	}
	free (b.data);
}

/* What a file on disk holds, as the engine will see it. */
static int describe (const char *path)
{
	FILE *f = fopen (path, "rb");
	if (!f)
	{
		printf ("%s: cannot open\n", path);
		return 1;
	}
	fseek (f, 0, SEEK_END);
	const long size = ftell (f);
	fseek (f, 0, SEEK_SET);
	unsigned char *data = malloc (size > 0 ? (size_t)size : 1);
	const size_t   got = fread (data, 1, (size_t)size, f);
	fclose (f);
	char	   why[256];
	lipsync_t *ls = Lipsync_Read (data, got, why, sizeof (why));
	free (data);
	if (!ls)
	{
		printf ("%s: refused: %s\n", path, why);
		return 1;
	}
	printf ("%s: %s, %.2f s at %g keys a second, %d shapes\n", path, ls->sound, ls->duration, ls->rate, ls->numcurves);
	if (ls->caption) printf ("  caption: %s|%s|%s\n", ls->speaker ? ls->speaker : "", ls->has_color ? "colour" : "-", ls->caption);
	for (int c = 0; c < ls->numcurves; ++c)
	{
		float peak = 0;
		for (uint32_t k = 0; k < ls->curves[c].numkeys; ++k)
			peak = fmaxf (peak, ls->curves[c].values[k]);
		printf ("  %-22s %4u keys, peak %.3f, at 1 s %.4f\n", ls->curves[c].name, ls->curves[c].numkeys, peak, Lipsync_Sample (ls, c, 1.0f));
	}
	Lipsync_Free (ls);
	return 0;
}

int main (int argc, char **argv)
{
	test_reads_and_samples ();
	test_passes_over_what_it_does_not_know ();
	test_refuses_broken_files ();
	test_captions ();
	for (int i = 1; i < argc; ++i)
		if (describe (argv[i])) return 1;
	printf ("lipsync_test: all passed\n");
	return 0;
}
