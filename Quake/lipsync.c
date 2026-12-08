/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quiver lip sync: reading and sampling. See lipsync.h and docs/lipsync.md. */
#include "lipsync.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t U32 (const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t U16 (const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}
static float F32 (const uint8_t *p)
{
	uint32_t v = U32 (p);
	float	 f;
	memcpy (&f, &v, 4);
	return f;
}

static int Fail (char *error, size_t error_size, const char *fmt, ...)
{
	if (error && error_size)
	{
		va_list args;
		va_start (args, fmt);
		vsnprintf (error, error_size, fmt, args);
		va_end (args);
	}
	return 0;
}

/* The string at an offset into the table, or NULL if it is not wholly inside it. */
static const char *String (const uint8_t *strs, uint32_t size, uint32_t offset)
{
	if (!strs || offset >= size || !memchr (strs + offset, 0, size - offset)) return NULL;
	return (const char *)strs + offset;
}

void Lipsync_Free (lipsync_t *ls)
{
	if (!ls) return;
	for (int i = 0; i < ls->numcurves; ++i)
	{
		free (ls->curves[i].frames);
		free (ls->curves[i].values);
	}
	free (ls->curves);
	free (ls->caption);
	free (ls->speaker);
	free (ls);
}

static char *Copy (const char *s)
{
	const size_t n = strlen (s);
	char		*c = (char *)malloc (n + 1);
	if (c) memcpy (c, s, n + 1);
	return c;
}

/* What the line says. CAPT (u32 text, u32 speaker, u8 red, green, blue, flags; flag 1: it has a colour) is checked like
 * the rest. INFO's transcript and the WORDs are what the line was baked from, and are only used, never refused. */
static int ParseCaption (lipsync_t *ls, const uint8_t *strs, uint32_t strs_size, const uint8_t *capt, uint32_t capt_size, const uint8_t *info, uint32_t info_size,
	const uint8_t *word, uint32_t word_size, char *error, size_t error_size)
{
	if (capt)
	{
		if (capt_size < 12) return Fail (error, error_size, "CAPT is shorter than its 12 bytes");
		const char *text = String (strs, strs_size, U32 (capt)), *speaker = String (strs, strs_size, U32 (capt + 4));
		if (!text || !speaker) return Fail (error, error_size, "CAPT's text or speaker is not in the string table");
		ls->caption = Copy (text);
		ls->speaker = speaker[0] ? Copy (speaker) : NULL;
		if (!ls->caption || (speaker[0] && !ls->speaker)) return Fail (error, error_size, "out of memory");
		if (capt[11] & 1)
		{
			ls->has_color = 1;
			for (int i = 0; i < 3; ++i)
				ls->color[i] = (float)capt[8 + i] / 255.0f;
		}
		return 1;
	}
	if (info && info_size >= 4)
	{
		const uint32_t count = U32 (info);
		for (uint32_t i = 0; i < count && i < (info_size - 4) / 8; ++i)
		{
			const char *key = String (strs, strs_size, U32 (info + 4 + 8 * i)), *value = String (strs, strs_size, U32 (info + 8 + 8 * i));
			if (key && value && !strcmp (key, "transcript") && value[0])
			{
				ls->caption = Copy (value);
				return 1;
			}
		}
	}
	if (word && word_size >= 4)
	{
		const uint32_t count = U32 (word);
		size_t		   total = 1;
		uint32_t	   n = count < (word_size - 4) / 12 ? count : (word_size - 4) / 12;
		for (uint32_t i = 0; i < n; ++i)
		{
			const char *w = String (strs, strs_size, U32 (word + 4 + 12 * i));
			if (!w) return 1; /* damaged: no caption from it, and the line still plays */
			total += strlen (w) + 1;
		}
		if (!n) return 1;
		char *text = (char *)malloc (total);
		if (!text) return 1;
		text[0] = 0;
		for (uint32_t i = 0; i < n; ++i)
		{
			if (i) strcat (text, " ");
			strcat (text, String (strs, strs_size, U32 (word + 4 + 12 * i)));
		}
		ls->caption = text;
	}
	return 1;
}

static int Parse (lipsync_t *ls, const uint8_t *data, size_t size, char *error, size_t error_size)
{
	if (size < 16 || memcmp (data, LIPSYNC_MAGIC, 4)) return Fail (error, error_size, "not a lip sync file");
	const uint32_t version = U32 (data + 4), count = U32 (data + 8);
	if (version != LIPSYNC_VERSION) return Fail (error, error_size, "version %u; this engine reads %d", version, LIPSYNC_VERSION);

	const uint8_t *strs = NULL, *head = NULL, *shap = NULL, *curv = NULL, *capt = NULL, *info = NULL, *word = NULL;
	uint32_t	   strs_size = 0, head_size = 0, shap_size = 0, curv_size = 0, capt_size = 0, info_size = 0, word_size = 0;
	size_t		   at = 16;
	for (uint32_t c = 0; c < count; ++c)
	{
		if (size - at < 8) return Fail (error, error_size, "the file ends inside a chunk header");
		const uint8_t *kind = data + at;
		const uint32_t length = U32 (data + at + 4);
		if (length > size - at - 8) return Fail (error, error_size, "chunk %.4s runs past the end of the file", (const char *)kind);
		const uint8_t *body = data + at + 8;
		at += 8 + (size_t)length;
		at += (4 - (at & 3)) & 3;
		if (at > size) at = size; /* the last chunk's padding may be left off */
		if (!memcmp (kind, "STRS", 4)) strs = body, strs_size = length;
		else if (!memcmp (kind, "HEAD", 4)) head = body, head_size = length;
		else if (!memcmp (kind, "SHAP", 4)) shap = body, shap_size = length;
		else if (!memcmp (kind, "CURV", 4)) curv = body, curv_size = length;
		else if (!memcmp (kind, "CAPT", 4)) capt = body, capt_size = length;
		else if (!memcmp (kind, "INFO", 4)) info = body, info_size = length;
		else if (!memcmp (kind, "WORD", 4)) word = body, word_size = length;
		/* PHON and kinds to come are the tools' business */
	}
	if (!strs || !strs_size || strs[strs_size - 1]) return Fail (error, error_size, "no string table, or one not ended with a NUL");
	if (!head || head_size < 20) return Fail (error, error_size, "no HEAD chunk");
	if (!shap || shap_size < 4) return Fail (error, error_size, "no SHAP chunk");
	if (!curv) return Fail (error, error_size, "no CURV chunk");

	ls->rate = F32 (head);
	ls->frames = U32 (head + 4);
	ls->sample_rate = U32 (head + 8);
	ls->duration = F32 (head + 12);
	if (!(ls->rate > 0.0f) || !isfinite (ls->rate) || ls->rate > 10000.0f) return Fail (error, error_size, "a key rate of %g", ls->rate);
	if (!isfinite (ls->duration) || ls->duration < 0.0f) return Fail (error, error_size, "a length of %g s", ls->duration);
	const char *sound = String (strs, strs_size, U32 (head + 16));
	if (!sound) return Fail (error, error_size, "the sound's name is not in the string table");
	if (strlen (sound) >= LIPSYNC_SOUND) return Fail (error, error_size, "the sound's name is longer than %d bytes", LIPSYNC_SOUND - 1);
	strcpy (ls->sound, sound);

	const uint32_t numcurves = U32 (shap);
	if (numcurves > (shap_size - 4) / 4 || numcurves > 4096) return Fail (error, error_size, "SHAP names more shapes than it holds");
	ls->curves = (lipsync_curve_t *)calloc (numcurves ? numcurves : 1, sizeof (lipsync_curve_t));
	if (!ls->curves) return Fail (error, error_size, "out of memory");
	ls->numcurves = (int)numcurves;

	size_t o = 0;
	for (uint32_t i = 0; i < numcurves; ++i)
	{
		lipsync_curve_t *cv = &ls->curves[i];
		const char		*name = String (strs, strs_size, U32 (shap + 4 + 4 * i));
		if (!name || !name[0]) return Fail (error, error_size, "shape %u has no name in the string table", i);
		if (strlen (name) >= LIPSYNC_NAME) return Fail (error, error_size, "shape %s: a name longer than %d bytes", name, LIPSYNC_NAME - 1);
		for (uint32_t j = 0; j < i; ++j)
			if (!strcmp (ls->curves[j].name, name)) return Fail (error, error_size, "shape %s: named twice", name);
		strcpy (cv->name, name);
		if (curv_size - o < 4) return Fail (error, error_size, "CURV ends before shape %s", name);
		const uint32_t keys = U32 (curv + o);
		o += 4;
		if (keys > (curv_size - o) / 4) return Fail (error, error_size, "shape %s: its keys run past CURV", name);
		cv->numkeys = keys;
		cv->frames = (uint32_t *)malloc (sizeof (uint32_t) * (keys ? keys : 1));
		cv->values = (float *)malloc (sizeof (float) * (keys ? keys : 1));
		if (!cv->frames || !cv->values) return Fail (error, error_size, "out of memory");
		uint64_t frame = 0;
		for (uint32_t k = 0; k < keys; ++k, o += 4)
		{
			const uint16_t step = U16 (curv + o);
			if (k > 0 && step == 0) return Fail (error, error_size, "shape %s: two keys on frame %u", name, (unsigned)frame);
			frame += step;
			if (frame > 0xFFFFFFFFu) return Fail (error, error_size, "shape %s: keys past 2^32 frames", name);
			cv->frames[k] = (uint32_t)frame;
			cv->values[k] = U16 (curv + o + 2) / 65535.0f;
		}
	}
	return ParseCaption (ls, strs, strs_size, capt, capt_size, info, info_size, word, word_size, error, error_size);
}

lipsync_t *Lipsync_Read (const void *data, size_t size, char *error, size_t error_size)
{
	lipsync_t *ls = (lipsync_t *)calloc (1, sizeof (*ls));
	if (!ls)
	{
		Fail (error, error_size, "out of memory");
		return NULL;
	}
	if (!data || !Parse (ls, (const uint8_t *)data, size, error, error_size))
	{
		if (!data) Fail (error, error_size, "no data");
		Lipsync_Free (ls);
		return NULL;
	}
	return ls;
}

int Lipsync_FindCurve (const lipsync_t *ls, const char *name)
{
	for (int i = 0; ls && name && i < ls->numcurves; ++i)
		if (!strcmp (ls->curves[i].name, name)) return i;
	return -1;
}

float Lipsync_Sample (const lipsync_t *ls, int curve, float seconds)
{
	if (!ls || curve < 0 || curve >= ls->numcurves) return 0.0f;
	const lipsync_curve_t *cv = &ls->curves[curve];
	if (!cv->numkeys) return 0.0f;
	const float f = seconds * ls->rate;
	if (!(f > (float)cv->frames[0])) return cv->values[0]; /* NaN too */
	if (f >= (float)cv->frames[cv->numkeys - 1]) return cv->values[cv->numkeys - 1];
	/* the last key at or before f */
	uint32_t lo = 0, hi = cv->numkeys - 1;
	while (hi - lo > 1)
	{
		const uint32_t mid = lo + (hi - lo) / 2;
		if ((float)cv->frames[mid] <= f) lo = mid;
		else hi = mid;
	}
	const float f0 = (float)cv->frames[lo], f1 = (float)cv->frames[hi];
	return cv->values[lo] + (cv->values[hi] - cv->values[lo]) * (f - f0) / (f1 - f0);
}

int Lipsync_Bind (const lipsync_t *ls, const char (*names)[LIPSYNC_NAME], int count, int *curve_to_shape)
{
	int bound = 0;
	for (int i = 0; ls && i < ls->numcurves; ++i)
	{
		curve_to_shape[i] = -1;
		for (int n = 0; n < count; ++n)
			if (!strncmp (ls->curves[i].name, names[n], LIPSYNC_NAME))
			{
				curve_to_shape[i] = n;
				++bound;
				break;
			}
	}
	return bound;
}

void Lipsync_AddWeights (const lipsync_t *ls, const int *curve_to_shape, float seconds, float scale, float *weights)
{
	for (int i = 0; ls && i < ls->numcurves; ++i)
		if (curve_to_shape[i] >= 0) weights[curve_to_shape[i]] += scale * Lipsync_Sample (ls, i, seconds);
}
