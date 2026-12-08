/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The Faceposer's document and mouth rules from the command line, for tests/faceposer_tool_test.py:
 *
 *   faceposer_tool info FILE.lipsync
 *   faceposer_tool roundtrip IN.lipsync OUT.lipsync
 *   faceposer_tool precise IN.lipsync LINE.wav OUT.txt           the precise layer of IN's phonemes, a line a shape
 *   faceposer_tool edit IN.lipsync LINE.wav OUT.lipsync [OPS]    edits, then the mouth made again
 *       move I DT | edge I EDGE T | retype I TEXT | delete I | insert T LENGTH TEXT | full
 */
#include "lipsync_edit.h"
#include "lipsync_mouth.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *Load (const char *path, size_t *size)
{
	FILE *f = fopen (path, "rb");
	if (!f)
		return NULL;
	fseek (f, 0, SEEK_END);
	const long n = ftell (f);
	fseek (f, 0, SEEK_SET);
	void *data = malloc (n > 0 ? (size_t)n : 1);
	if (data && fread (data, 1, (size_t)n, f) != (size_t)n)
		free (data), data = NULL;
	fclose (f);
	*size = (size_t)n;
	return data;
}

static int Save (const char *path, const void *data, size_t size)
{
	FILE *f = fopen (path, "wb");
	if (!f)
		return 0;
	const int ok = fwrite (data, 1, size, f) == size;
	return fclose (f) == 0 && ok;
}

static lipsync_doc_t *Open (const char *path)
{
	size_t size;
	void  *data = Load (path, &size);
	if (!data)
	{
		fprintf (stderr, "%s: cannot read\n", path);
		exit (1);
	}
	char		   why[256];
	lipsync_doc_t *doc = LSE_Read (data, size, why, sizeof (why));
	free (data);
	if (!doc)
	{
		fprintf (stderr, "%s: %s\n", path, why);
		exit (1);
	}
	return doc;
}

static lsm_voice_t *Voice (const char *wav, const lipsync_doc_t *doc)
{
	size_t size;
	void  *data = Load (wav, &size);
	if (!data)
	{
		fprintf (stderr, "%s: cannot read\n", wav);
		exit (1);
	}
	float *x;
	int	   n, rate;
	char   why[256];
	if (!LSM_ReadWav (data, size, &x, &n, &rate, why, sizeof (why)))
	{
		fprintf (stderr, "%s: %s\n", wav, why);
		exit (1);
	}
	free (data);
	lsm_voice_t *v = LSM_Measure (x, n, rate, doc->rate, (int)doc->frames);
	free (x);
	return v;
}

static void Write (const lipsync_doc_t *doc, const char *path)
{
	size_t	 size;
	char	 why[256];
	uint8_t *data = LSE_Write (doc, &size, why, sizeof (why));
	if (!data || !Save (path, data, size))
	{
		fprintf (stderr, "%s: %s\n", path, data ? "cannot write" : why);
		exit (1);
	}
	free (data);
}

int main (int argc, char **argv)
{
	if (argc >= 3 && !strcmp (argv[1], "info"))
	{
		lipsync_doc_t *doc = Open (argv[2]);
		printf ("rate %g frames %u sound %s\n", doc->rate, doc->frames, doc->sound);
		printf (
			"curves %d words %d phones %d info %d capt %d extra %d\n", doc->numcurves, doc->numspans[LSE_WORDS], doc->numspans[LSE_PHONES], doc->numinfo,
			doc->capt != NULL, doc->numextra);
		for (int i = 0; i < doc->numspans[LSE_PHONES]; ++i)
			printf ("phone %s %.4f %.4f\n", doc->spans[LSE_PHONES][i].text, doc->spans[LSE_PHONES][i].start, doc->spans[LSE_PHONES][i].end);
		LSE_Free (doc);
		return 0;
	}
	if (argc == 4 && !strcmp (argv[1], "roundtrip"))
	{
		lipsync_doc_t *doc = Open (argv[2]);
		Write (doc, argv[3]);
		LSE_Free (doc);
		return 0;
	}
	if (argc == 5 && !strcmp (argv[1], "precise"))
	{
		lipsync_doc_t *doc = Open (argv[2]);
		lsm_voice_t	  *voice = Voice (argv[3], doc);
		lsm_settings_t s;
		LSM_Settings (doc, &s);
		const int n = (int)doc->frames;
		float	 *out = (float *)malloc (sizeof (float) * (size_t)n * (size_t)LSM_NumMouth ());
		float	 *ja = (float *)malloc (sizeof (float) * (size_t)n), *li = (float *)malloc (sizeof (float) * (size_t)n);
		if (!out || !ja || !li || !LSM_Precise (doc->spans[LSE_PHONES], doc->numspans[LSE_PHONES], voice, &s, n, out, ja, li))
			return 1;
		FILE *f = fopen (argv[4], "w");
		if (!f)
			return 1;
		for (int m = 0; m < LSM_NumMouth (); ++m)
		{
			fprintf (f, "%s", LSM_MouthName (m));
			for (int i = 0; i < n; ++i)
				fprintf (f, " %.5f", out[(size_t)m * (size_t)n + (size_t)i]);
			fprintf (f, "\n");
		}
		fprintf (f, "JA");
		for (int i = 0; i < n; ++i)
			fprintf (f, " %.5f", ja[i]);
		fprintf (f, "\nLI");
		for (int i = 0; i < n; ++i)
			fprintf (f, " %.5f", li[i]);
		fprintf (f, "\nf0");
		for (int i = 0; i < n; ++i)
			fprintf (f, " %.3f", voice ? voice->f0[i] : 0.0f);
		fprintf (f, "\nlevel");
		for (int i = 0; i < n; ++i)
			fprintf (f, " %.3f", voice ? voice->level_db[i] : 0.0f);
		fprintf (f, "\n");
		fclose (f);
		free (out), free (ja), free (li);
		LSM_FreeVoice (voice);
		LSE_Free (doc);
		return 0;
	}
	if (argc >= 5 && !strcmp (argv[1], "edit"))
	{
		lipsync_doc_t *doc = Open (argv[2]);
		lsm_voice_t	  *voice = Voice (argv[3], doc);
		int			   full = 0;
		for (int a = 5; a < argc; ++a)
		{
			const char *op = argv[a];
			int			ok = 1;
			if (!strcmp (op, "move") && a + 2 < argc)
				ok = LSE_SpanMove (doc, LSE_PHONES, atoi (argv[a + 1]), (float)atof (argv[a + 2])), a += 2;
			else if (!strcmp (op, "edge") && a + 3 < argc)
				ok = LSE_SpanSetEdge (doc, LSE_PHONES, atoi (argv[a + 1]), atoi (argv[a + 2]), (float)atof (argv[a + 3]), 1), a += 3;
			else if (!strcmp (op, "retype") && a + 2 < argc)
				ok = LSE_SpanSetText (doc, LSE_PHONES, atoi (argv[a + 1]), argv[a + 2]), a += 2;
			else if (!strcmp (op, "delete") && a + 1 < argc)
				ok = LSE_SpanDelete (doc, LSE_PHONES, atoi (argv[a + 1])), a += 1;
			else if (!strcmp (op, "insert") && a + 3 < argc)
				ok = LSE_SpanInsert (doc, LSE_PHONES, (float)atof (argv[a + 1]), (float)atof (argv[a + 2]), argv[a + 3]) >= 0, a += 3;
			else if (!strcmp (op, "full"))
				full = 1;
			else
			{
				fprintf (stderr, "edit: what is %s?\n", op);
				return 2;
			}
			if (!ok)
			{
				fprintf (stderr, "edit: %s did nothing\n", op);
				return 3;
			}
		}
		lsm_settings_t s;
		LSM_Settings (doc, &s);
		char why[256];
		if (!LSM_Rederive (doc, voice, &s, 0.004f, full, why, sizeof (why)))
		{
			fprintf (stderr, "%s\n", why);
			return 1;
		}
		Write (doc, argv[4]);
		LSM_FreeVoice (voice);
		LSE_Free (doc);
		return 0;
	}
	fprintf (stderr, "faceposer_tool info|roundtrip|precise|edit ...\n");
	return 2;
}
