/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quiver lip sync, editable. See lipsync_edit.h and docs/faceposer.md. */
#include "lipsync_edit.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define QUANT	 65535.0f
#define MAX_STEP 0xFFFFu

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

static const char *String (const uint8_t *strs, uint32_t size, uint32_t offset)
{
	if (!strs || offset >= size || !memchr (strs + offset, 0, size - offset))
		return NULL;
	return (const char *)strs + offset;
}

static char *Copy (const char *s)
{
	const size_t n = strlen (s ? s : "");
	char		*c = (char *)malloc (n + 1);
	if (c)
		memcpy (c, s ? s : "", n + 1);
	return c;
}

static void Text (char *dst, size_t size, const char *src)
{
	snprintf (dst, size, "%s", src ? src : "");
}

/* Two words are the same apart from capitals. */
static int SameLetters (const char *a, const char *b)
{
	for (; *a && *b; ++a, ++b)
	{
		const int x = (*a >= 'A' && *a <= 'Z') ? *a + 32 : *a, y = (*b >= 'A' && *b <= 'Z') ? *b + 32 : *b;
		if (x != y)
			return 0;
	}
	return !*a && !*b;
}

static float Clamp01 (float v)
{
	return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

void LSE_Free (lipsync_doc_t *doc)
{
	if (!doc)
		return;
	for (int i = 0; i < doc->numcurves; ++i)
		free (doc->curves[i].keys);
	free (doc->curves);
	for (int t = 0; t < LSE_TRACKS; ++t)
		free (doc->spans[t]);
	for (int i = 0; i < doc->numinfo; ++i)
	{
		free (doc->info[i].key);
		free (doc->info[i].value);
	}
	free (doc->info);
	free (doc->capt);
	free (doc->capt_text);
	free (doc->capt_speaker);
	for (int i = 0; i < doc->numextra; ++i)
		free (doc->extra[i].data);
	free (doc->extra);
	free (doc->old_strs);
	free (doc->derived);
	free (doc);
}

static int
ReadSpans (lipsync_doc_t *doc, lse_track_t track, const uint8_t *strs, uint32_t strs_size, const uint8_t *body, uint32_t size, char *error, size_t error_size)
{
	if (size < 4)
		return Fail (error, error_size, "%s is too short", track == LSE_WORDS ? "WORD" : "PHON");
	const uint32_t count = U32 (body);
	if (count > (size - 4) / 12)
		return Fail (error, error_size, "%s runs past its chunk", track == LSE_WORDS ? "WORD" : "PHON");
	doc->spans[track] = (lse_span_t *)calloc (count ? count : 1, sizeof (lse_span_t));
	if (!doc->spans[track])
		return Fail (error, error_size, "out of memory");
	for (uint32_t i = 0; i < count; ++i)
	{
		const uint8_t *p = body + 4 + 12 * i;
		const char	  *s = String (strs, strs_size, U32 (p));
		if (!s)
			return Fail (error, error_size, "a word or phoneme outside the string table");
		lse_span_t *sp = &doc->spans[track][i];
		Text (sp->text, sizeof (sp->text), s);
		sp->start = F32 (p + 4);
		sp->end = F32 (p + 8);
		if (!isfinite (sp->start) || !isfinite (sp->end))
			return Fail (error, error_size, "a word or phoneme at no time");
	}
	doc->numspans[track] = (int)count;
	return 1;
}

static int Parse (lipsync_doc_t *doc, const uint8_t *data, size_t size, char *error, size_t error_size)
{
	const uint32_t count = U32 (data + 8);
	const uint8_t *strs = NULL, *head = NULL, *shap = NULL, *curv = NULL, *info = NULL, *word = NULL, *phon = NULL, *capt = NULL;
	uint32_t	   strs_size = 0, shap_size = 0, curv_size = 0, info_size = 0, word_size = 0, phon_size = 0, capt_size = 0;
	size_t		   at = 16;
	doc->extra = (lse_chunk_t *)calloc (count ? count : 1, sizeof (lse_chunk_t));
	if (!doc->extra)
		return Fail (error, error_size, "out of memory");
	for (uint32_t c = 0; c < count; ++c)
	{
		if (at + 8 > size)
			return Fail (error, error_size, "the file ends inside a chunk header");
		const uint8_t *kind = data + at;
		const uint32_t length = U32 (data + at + 4);
		if (length > size - at - 8)
			return Fail (error, error_size, "a chunk runs past the end of the file");
		const uint8_t *body = data + at + 8;
		at += 8 + (size_t)length + ((4 - (length & 3)) & 3);
		if (!memcmp (kind, "STRS", 4))
			strs = body, strs_size = length;
		else if (!memcmp (kind, "HEAD", 4))
			head = body;
		else if (!memcmp (kind, "SHAP", 4))
			shap = body, shap_size = length;
		else if (!memcmp (kind, "CURV", 4))
			curv = body, curv_size = length;
		else if (!memcmp (kind, "INFO", 4))
			info = body, info_size = length;
		else if (!memcmp (kind, "WORD", 4))
			word = body, word_size = length;
		else if (!memcmp (kind, "PHON", 4))
			phon = body, phon_size = length;
		else if (!memcmp (kind, "CAPT", 4) && length >= 8)
			capt = body, capt_size = length;
		else
		{
			lse_chunk_t *x = &doc->extra[doc->numextra++];
			memcpy (x->kind, kind, 4);
			x->size = length;
			x->data = (uint8_t *)malloc (length ? length : 1);
			if (!x->data)
				return Fail (error, error_size, "out of memory");
			memcpy (x->data, body, length);
		}
	}
	/* Lipsync_Read has checked STRS, HEAD, SHAP and CURV */
	doc->old_strs = (uint8_t *)malloc (strs_size);
	if (!doc->old_strs)
		return Fail (error, error_size, "out of memory");
	memcpy (doc->old_strs, strs, strs_size);
	doc->old_strs_size = strs_size;

	doc->rate = F32 (head);
	doc->frames = U32 (head + 4);
	doc->sample_rate = U32 (head + 8);
	Text (doc->sound, sizeof (doc->sound), String (strs, strs_size, U32 (head + 16)));

	const uint32_t numcurves = U32 (shap);
	(void)shap_size;
	doc->curves = (lse_curve_t *)calloc (numcurves ? numcurves : 1, sizeof (lse_curve_t));
	if (!doc->curves)
		return Fail (error, error_size, "out of memory");
	doc->numcurves = (int)numcurves;
	uint32_t o = 0;
	for (uint32_t i = 0; i < numcurves; ++i)
	{
		lse_curve_t *cv = &doc->curves[i];
		Text (cv->name, sizeof (cv->name), String (strs, strs_size, U32 (shap + 4 + 4 * i)));
		const uint32_t keys = U32 (curv + o);
		o += 4;
		cv->keys = (lse_key_t *)malloc (sizeof (lse_key_t) * (keys ? keys : 1));
		if (!cv->keys)
			return Fail (error, error_size, "out of memory");
		uint32_t frame = 0;
		for (uint32_t k = 0; k < keys; ++k, o += 4)
		{
			frame += U16 (curv + o);
			cv->keys[k].frame = frame;
			cv->keys[k].value = (float)U16 (curv + o + 2) / QUANT;
		}
		cv->numkeys = (int)keys;
	}
	(void)curv_size;

	if (info && info_size >= 4)
	{
		const uint32_t n = U32 (info);
		if (n > (info_size - 4) / 8)
			return Fail (error, error_size, "INFO runs past its chunk");
		doc->info = (lse_info_t *)calloc (n ? n : 1, sizeof (lse_info_t));
		if (!doc->info)
			return Fail (error, error_size, "out of memory");
		for (uint32_t i = 0; i < n; ++i)
		{
			const char *k = String (strs, strs_size, U32 (info + 4 + 8 * i)), *v = String (strs, strs_size, U32 (info + 8 + 8 * i));
			if (!k || !v)
				return Fail (error, error_size, "an INFO string outside the string table");
			doc->info[i].key = Copy (k);
			doc->info[i].value = Copy (v);
			doc->numinfo = (int)i + 1;
			if (!doc->info[i].key || !doc->info[i].value)
				return Fail (error, error_size, "out of memory");
		}
	}
	if (word && !ReadSpans (doc, LSE_WORDS, strs, strs_size, word, word_size, error, error_size))
		return 0;
	if (phon && !ReadSpans (doc, LSE_PHONES, strs, strs_size, phon, phon_size, error, error_size))
		return 0;
	if (capt)
	{
		const char *t = String (strs, strs_size, U32 (capt)), *s = String (strs, strs_size, U32 (capt + 4));
		if (!t || !s)
			return Fail (error, error_size, "CAPT's strings are not in the string table");
		doc->capt = (uint8_t *)malloc (capt_size);
		doc->capt_text = Copy (t);
		doc->capt_speaker = Copy (s);
		if (!doc->capt || !doc->capt_text || !doc->capt_speaker)
			return Fail (error, error_size, "out of memory");
		memcpy (doc->capt, capt, capt_size);
		doc->capt_size = capt_size;
	}
	doc->numderived = doc->numspans[LSE_PHONES];
	doc->derived = (lse_span_t *)malloc (sizeof (lse_span_t) * (size_t)(doc->numderived ? doc->numderived : 1));
	if (!doc->derived)
		return Fail (error, error_size, "out of memory");
	if (doc->numderived)
		memcpy (doc->derived, doc->spans[LSE_PHONES], sizeof (lse_span_t) * (size_t)doc->numderived);
	return 1;
}

lipsync_doc_t *LSE_New (float rate, uint32_t frames, uint32_t sample_rate, const char *sound)
{
	if (!(rate > 0.0f) || !isfinite (rate))
		return NULL;
	lipsync_doc_t *doc = (lipsync_doc_t *)calloc (1, sizeof (lipsync_doc_t));
	if (!doc)
		return NULL;
	doc->rate = rate;
	doc->frames = frames;
	doc->sample_rate = sample_rate;
	Text (doc->sound, sizeof (doc->sound), sound);
	for (int t = 0; t < LSE_TRACKS; ++t)
		doc->spans[t] = (lse_span_t *)calloc (1, sizeof (lse_span_t));
	doc->curves = (lse_curve_t *)calloc (1, sizeof (lse_curve_t));
	doc->info = (lse_info_t *)calloc (1, sizeof (lse_info_t));
	doc->extra = (lse_chunk_t *)calloc (1, sizeof (lse_chunk_t));
	doc->derived = (lse_span_t *)calloc (1, sizeof (lse_span_t));
	if (!doc->spans[0] || !doc->spans[1] || !doc->curves || !doc->info || !doc->extra || !doc->derived)
	{
		LSE_Free (doc);
		return NULL;
	}
	return doc;
}

lipsync_doc_t *LSE_Read (const void *data, size_t size, char *error, size_t error_size)
{
	lipsync_t *check = Lipsync_Read (data, size, error, error_size);
	if (!check)
		return NULL;
	Lipsync_Free (check);
	lipsync_doc_t *doc = (lipsync_doc_t *)calloc (1, sizeof (lipsync_doc_t));
	if (!doc)
	{
		Fail (error, error_size, "out of memory");
		return NULL;
	}
	if (!Parse (doc, (const uint8_t *)data, size, error, error_size))
	{
		LSE_Free (doc);
		return NULL;
	}
	return doc;
}

static void *Dup (const void *p, size_t size)
{
	void *c = malloc (size ? size : 1);
	if (c && size)
		memcpy (c, p, size);
	return c;
}

lipsync_doc_t *LSE_Clone (const lipsync_doc_t *doc)
{
	lipsync_doc_t *c = (lipsync_doc_t *)calloc (1, sizeof (lipsync_doc_t));
	if (!c)
		return NULL;
	*c = *doc;
	c->curves = NULL, c->info = NULL, c->capt = NULL, c->capt_text = c->capt_speaker = NULL, c->extra = NULL, c->old_strs = NULL, c->derived = NULL;
	c->numcurves = c->numinfo = c->numextra = 0;
	for (int t = 0; t < LSE_TRACKS; ++t)
		c->spans[t] = NULL, c->numspans[t] = 0;
	int ok = 1;
	c->curves = (lse_curve_t *)calloc ((size_t)(doc->numcurves ? doc->numcurves : 1), sizeof (lse_curve_t));
	ok &= c->curves != NULL;
	for (int i = 0; ok && i < doc->numcurves; ++i)
	{
		c->curves[i] = doc->curves[i];
		c->curves[i].keys = (lse_key_t *)Dup (doc->curves[i].keys, sizeof (lse_key_t) * (size_t)doc->curves[i].numkeys);
		ok &= c->curves[i].keys != NULL;
		c->numcurves = i + 1;
	}
	for (int t = 0; ok && t < LSE_TRACKS; ++t)
	{
		c->spans[t] = (lse_span_t *)Dup (doc->spans[t], sizeof (lse_span_t) * (size_t)doc->numspans[t]);
		ok &= c->spans[t] != NULL;
		c->numspans[t] = doc->numspans[t];
	}
	c->info = (lse_info_t *)calloc ((size_t)(doc->numinfo ? doc->numinfo : 1), sizeof (lse_info_t));
	ok &= c->info != NULL;
	for (int i = 0; ok && i < doc->numinfo; ++i)
	{
		c->info[i].key = Copy (doc->info[i].key);
		c->info[i].value = Copy (doc->info[i].value);
		c->numinfo = i + 1;
		ok &= c->info[i].key && c->info[i].value;
	}
	if (ok && doc->capt)
	{
		c->capt = (uint8_t *)Dup (doc->capt, doc->capt_size);
		c->capt_text = Copy (doc->capt_text);
		c->capt_speaker = Copy (doc->capt_speaker);
		ok &= c->capt && c->capt_text && c->capt_speaker;
	}
	c->extra = (lse_chunk_t *)calloc ((size_t)(doc->numextra ? doc->numextra : 1), sizeof (lse_chunk_t));
	ok &= c->extra != NULL;
	for (int i = 0; ok && i < doc->numextra; ++i)
	{
		c->extra[i] = doc->extra[i];
		c->extra[i].data = (uint8_t *)Dup (doc->extra[i].data, doc->extra[i].size);
		c->numextra = i + 1;
		ok &= c->extra[i].data != NULL;
	}
	if (ok)
	{
		c->old_strs = (uint8_t *)Dup (doc->old_strs, doc->old_strs_size);
		c->derived = (lse_span_t *)Dup (doc->derived, sizeof (lse_span_t) * (size_t)doc->numderived);
		ok &= c->old_strs && c->derived;
	}
	if (!ok)
	{
		LSE_Free (c);
		return NULL;
	}
	return c;
}

/* ---- writing ---- */

typedef struct
{
	uint8_t *data;
	size_t	 size, cap;
	int		 failed;
} buf_t;

static void Put (buf_t *b, const void *p, size_t n)
{
	if (b->failed)
		return;
	if (b->size + n > b->cap)
	{
		size_t cap = b->cap ? b->cap : 1024;
		while (cap < b->size + n)
			cap *= 2;
		uint8_t *d = (uint8_t *)realloc (b->data, cap);
		if (!d)
		{
			b->failed = 1;
			return;
		}
		b->data = d, b->cap = cap;
	}
	if (n)
		memcpy (b->data + b->size, p, n);
	b->size += n;
}
static void Put32 (buf_t *b, uint32_t v)
{
	const uint8_t p[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
	Put (b, p, 4);
}
static void Put16 (buf_t *b, uint32_t v)
{
	const uint8_t p[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
	Put (b, p, 2);
}
static void PutF (buf_t *b, float f)
{
	uint32_t v;
	memcpy (&v, &f, 4);
	Put32 (b, v);
}

/* The new string table: the old one first when there are chunks that may point into it, else just the empty string. */
static uint32_t AddString (buf_t *strs, const char *s)
{
	const size_t n = strlen (s);
	for (size_t at = 0; at < strs->size;)
	{
		const size_t len = strlen ((const char *)strs->data + at);
		if (len == n && !memcmp (strs->data + at, s, n))
			return (uint32_t)at;
		at += len + 1;
	}
	const uint32_t at = (uint32_t)strs->size;
	Put (strs, s, n + 1);
	return at;
}

static void Chunk (buf_t *out, const char *kind, const buf_t *body)
{
	static const uint8_t zero[4] = {0};
	Put (out, kind, 4);
	Put32 (out, (uint32_t)body->size);
	Put (out, body->data, body->size);
	Put (out, zero, (4 - (body->size & 3)) & 3);
}

uint8_t *LSE_Write (const lipsync_doc_t *doc, size_t *size, char *error, size_t error_size)
{
	if (!(doc->rate > 0.0f) || !isfinite (doc->rate))
	{
		Fail (error, error_size, "the key rate is not above zero");
		return NULL;
	}
	buf_t		strs = {0}, chunks[8] = {{0}}, out = {0};
	const char *kinds[8] = {"INFO", "HEAD", "SHAP", "CURV", "WORD", "PHON", "CAPT", NULL};
	if (doc->numextra && doc->old_strs_size)
		Put (&strs, doc->old_strs, doc->old_strs_size);
	else
		Put (&strs, "", 1);

	buf_t *b = &chunks[0];
	if (doc->numinfo)
	{
		Put32 (b, (uint32_t)doc->numinfo);
		for (int i = 0; i < doc->numinfo; ++i)
		{
			Put32 (b, AddString (&strs, doc->info[i].key));
			Put32 (b, AddString (&strs, doc->info[i].value));
		}
	}
	b = &chunks[1];
	PutF (b, doc->rate);
	Put32 (b, doc->frames);
	Put32 (b, doc->sample_rate);
	PutF (b, (float)doc->frames / doc->rate);
	Put32 (b, AddString (&strs, doc->sound));

	int numcurves = 0;
	for (int i = 0; i < doc->numcurves; ++i)
		numcurves += doc->curves[i].numkeys > 0;
	b = &chunks[2];
	Put32 (b, (uint32_t)numcurves);
	for (int i = 0; i < doc->numcurves; ++i)
		if (doc->curves[i].numkeys > 0)
			Put32 (b, AddString (&strs, doc->curves[i].name));
	b = &chunks[3];
	for (int i = 0; i < doc->numcurves; ++i)
	{
		const lse_curve_t *cv = &doc->curves[i];
		if (!cv->numkeys)
			continue;
		/* a gap longer than a step gets keys on the line between, as the tool does */
		uint32_t count = 0, prev = 0;
		for (int k = 0; k < cv->numkeys; ++k)
		{
			count += (cv->keys[k].frame - prev) / (MAX_STEP + 1) + 1;
			prev = cv->keys[k].frame;
		}
		Put32 (b, count);
		prev = 0;
		float prev_value = cv->keys[0].value;
		for (int k = 0; k < cv->numkeys; ++k)
		{
			const lse_key_t *key = &cv->keys[k];
			if (k && key->frame <= prev)
			{
				Fail (error, error_size, "curve %s: two keys on frame %u", cv->name, key->frame);
				goto fail;
			}
			while (key->frame - prev > MAX_STEP)
			{
				const float u = (float)MAX_STEP / (float)(key->frame - prev);
				prev_value += (key->value - prev_value) * u;
				Put16 (b, MAX_STEP);
				Put16 (b, (uint32_t)lrintf (Clamp01 (prev_value) * QUANT));
				prev += MAX_STEP;
			}
			Put16 (b, key->frame - prev);
			Put16 (b, (uint32_t)lrintf (Clamp01 (key->value) * QUANT));
			prev = key->frame;
			prev_value = key->value;
		}
	}
	for (int t = 0; t < LSE_TRACKS; ++t)
	{
		b = &chunks[4 + t];
		if (!doc->numspans[t])
			continue;
		Put32 (b, (uint32_t)doc->numspans[t]);
		for (int i = 0; i < doc->numspans[t]; ++i)
		{
			Put32 (b, AddString (&strs, doc->spans[t][i].text));
			PutF (b, doc->spans[t][i].start);
			PutF (b, doc->spans[t][i].end);
		}
	}
	if (doc->capt)
	{
		b = &chunks[6];
		Put32 (b, AddString (&strs, doc->capt_text));
		Put32 (b, AddString (&strs, doc->capt_speaker));
		Put (b, doc->capt + 8, doc->capt_size - 8);
	}

	/* STRS, HEAD, SHAP and CURV always; the others when they have something */
	int count = 4 + doc->numextra;
	for (int i = 0; kinds[i]; ++i)
		count += (i < 1 || i > 3) && chunks[i].size > 0;
	Put (&out, LIPSYNC_MAGIC, 4);
	Put32 (&out, LIPSYNC_VERSION);
	Put32 (&out, (uint32_t)count);
	Put32 (&out, 0);
	Chunk (&out, "STRS", &strs);
	for (int i = 0; kinds[i]; ++i)
		if (chunks[i].size || (i >= 1 && i <= 3))
			Chunk (&out, kinds[i], &chunks[i]);
	for (int i = 0; i < doc->numextra; ++i)
	{
		const buf_t x = {doc->extra[i].data, doc->extra[i].size, doc->extra[i].size, 0};
		Chunk (&out, doc->extra[i].kind, &x);
	}
	int failed = strs.failed || out.failed;
	for (int i = 0; i < 8; ++i)
		failed |= chunks[i].failed;
	if (failed)
	{
		Fail (error, error_size, "out of memory");
		goto fail;
	}
	free (strs.data);
	for (int i = 0; i < 8; ++i)
		free (chunks[i].data);
	*size = out.size;
	return out.data;

fail:
	free (strs.data);
	for (int i = 0; i < 8; ++i)
		free (chunks[i].data);
	free (out.data);
	return NULL;
}

lipsync_t *LSE_ToLipsync (const lipsync_doc_t *doc, char *error, size_t error_size)
{
	size_t	 size;
	uint8_t *data = LSE_Write (doc, &size, error, error_size);
	if (!data)
		return NULL;
	lipsync_t *ls = Lipsync_Read (data, size, error, error_size);
	free (data);
	return ls;
}

int LSE_Equal (const lipsync_doc_t *a, const lipsync_doc_t *b)
{
	size_t	  na, nb;
	uint8_t	 *da = LSE_Write (a, &na, NULL, 0), *db = LSE_Write (b, &nb, NULL, 0);
	const int same = da && db && na == nb && !memcmp (da, db, na);
	free (da);
	free (db);
	return same;
}

float LSE_Duration (const lipsync_doc_t *doc)
{
	return doc->rate > 0.0f ? (float)doc->frames / doc->rate : 0.0f;
}

const char *LSE_Info (const lipsync_doc_t *doc, const char *key)
{
	for (int i = 0; i < doc->numinfo; ++i)
		if (!strcmp (doc->info[i].key, key))
			return doc->info[i].value;
	return NULL;
}

void LSE_SetInfo (lipsync_doc_t *doc, const char *key, const char *value)
{
	for (int i = 0; i < doc->numinfo; ++i)
		if (!strcmp (doc->info[i].key, key))
		{
			char *v = Copy (value);
			if (v)
				free (doc->info[i].value), doc->info[i].value = v;
			return;
		}
	lse_info_t *info = (lse_info_t *)realloc (doc->info, sizeof (lse_info_t) * (size_t)(doc->numinfo + 1));
	if (!info)
		return;
	doc->info = info;
	info[doc->numinfo].key = Copy (key);
	info[doc->numinfo].value = Copy (value);
	if (info[doc->numinfo].key && info[doc->numinfo].value)
		++doc->numinfo;
	else
		free (info[doc->numinfo].key), free (info[doc->numinfo].value);
}

/* ---- words and phonemes ---- */

int LSE_SpanAt (const lipsync_doc_t *doc, lse_track_t track, float t)
{
	for (int i = 0; i < doc->numspans[track]; ++i)
		if (t >= doc->spans[track][i].start && t < doc->spans[track][i].end)
			return i;
	return -1;
}

static int Valid (const lipsync_doc_t *doc, lse_track_t track, int index)
{
	return track >= 0 && track < LSE_TRACKS && index >= 0 && index < doc->numspans[track];
}

int LSE_SpanInsert (lipsync_doc_t *doc, lse_track_t track, float t, float length, const char *text)
{
	if (track < 0 || track >= LSE_TRACKS || !text || !text[0])
		return -1;
	const float dur = LSE_Duration (doc);
	if (t < 0.0f || t > dur || LSE_SpanAt (doc, track, t) >= 0)
		return -1;
	float lo = 0.0f, hi = dur;
	int	  at = doc->numspans[track];
	for (int i = 0; i < doc->numspans[track]; ++i)
	{
		const lse_span_t *s = &doc->spans[track][i];
		if (s->end <= t && s->end > lo)
			lo = s->end;
		if (s->start >= t && s->start < hi)
			hi = s->start;
		if (s->start >= t && at == doc->numspans[track])
			at = i;
	}
	if (hi - lo < LSE_MIN_SPAN)
		return -1;
	if (length < LSE_MIN_SPAN)
		length = LSE_MIN_SPAN;
	if (length > hi - lo)
		length = hi - lo;
	float start = t - length * 0.5f;
	if (start < lo)
		start = lo;
	if (start + length > hi)
		start = hi - length;
	lse_span_t *spans = (lse_span_t *)realloc (doc->spans[track], sizeof (lse_span_t) * (size_t)(doc->numspans[track] + 1));
	if (!spans)
		return -1;
	doc->spans[track] = spans;
	memmove (&spans[at + 1], &spans[at], sizeof (lse_span_t) * (size_t)(doc->numspans[track] - at));
	Text (spans[at].text, sizeof (spans[at].text), text);
	spans[at].start = start;
	spans[at].end = start + length;
	spans[at].unaligned = track == LSE_WORDS; /* a word put in has no phonemes of its own yet */
	++doc->numspans[track];
	return at;
}

int LSE_SpanDelete (lipsync_doc_t *doc, lse_track_t track, int index)
{
	if (!Valid (doc, track, index))
		return 0;
	lse_span_t *s = doc->spans[track];
	memmove (&s[index], &s[index + 1], sizeof (lse_span_t) * (size_t)(doc->numspans[track] - index - 1));
	--doc->numspans[track];
	return 1;
}

int LSE_SpanSetText (lipsync_doc_t *doc, lse_track_t track, int index, const char *text)
{
	if (!Valid (doc, track, index) || !text || !text[0])
		return 0;
	lse_span_t *s = &doc->spans[track][index];
	/* a word said another way (not just spelled with other capitals) needs phonemes of its own */
	if (track == LSE_WORDS && !SameLetters (s->text, text))
		s->unaligned = 1;
	Text (s->text, LSE_TEXT, text);
	return 1;
}

int LSE_SpanMove (lipsync_doc_t *doc, lse_track_t track, int index, float dt)
{
	if (!Valid (doc, track, index) || !isfinite (dt))
		return 0;
	lse_span_t *s = &doc->spans[track][index];
	float		lo = (index > 0 ? doc->spans[track][index - 1].end : 0.0f) - s->start;
	float		hi = (index + 1 < doc->numspans[track] ? doc->spans[track][index + 1].start : LSE_Duration (doc)) - s->end;
	if (lo > 0.0f)
		lo = 0.0f;
	if (hi < 0.0f)
		hi = 0.0f;
	if (dt < lo)
		dt = lo;
	if (dt > hi)
		dt = hi;
	s->start += dt;
	s->end += dt;
	return dt != 0.0f;
}

#define TOUCHING 1e-4f

int LSE_SpanSetEdge (lipsync_doc_t *doc, lse_track_t track, int index, int edge, float t, int linked)
{
	if (!Valid (doc, track, index) || !isfinite (t))
		return 0;
	lse_span_t *s = &doc->spans[track][index], *prev = index > 0 ? s - 1 : NULL, *next = index + 1 < doc->numspans[track] ? s + 1 : NULL;
	if (edge == 0)
	{
		const int touch = linked && prev && fabsf (prev->end - s->start) < TOUCHING;
		float	  lo = touch ? prev->start + LSE_MIN_SPAN : (prev ? prev->end : 0.0f);
		if (lo > s->start)
			lo = s->start;
		const float hi = s->end - LSE_MIN_SPAN;
		if (t < lo)
			t = lo;
		if (t > hi)
			t = hi;
		if (t == s->start)
			return 0;
		s->start = t;
		if (touch)
			prev->end = t;
	}
	else
	{
		const int touch = linked && next && fabsf (next->start - s->end) < TOUCHING;
		float	  hi = touch ? next->end - LSE_MIN_SPAN : (next ? next->start : LSE_Duration (doc));
		if (hi < s->end)
			hi = s->end;
		const float lo = s->start + LSE_MIN_SPAN;
		if (t < lo)
			t = lo;
		if (t > hi)
			t = hi;
		if (t == s->end)
			return 0;
		s->end = t;
		if (touch)
			next->start = t;
	}
	return 1;
}

int LSE_SpanSplit (lipsync_doc_t *doc, lse_track_t track, int index, float t, const char *text)
{
	if (!Valid (doc, track, index) || !text || !text[0])
		return -1;
	const lse_span_t s = doc->spans[track][index];
	if (!(t > s.start + LSE_MIN_SPAN * 0.5f && t < s.end - LSE_MIN_SPAN * 0.5f))
		return -1;
	lse_span_t *spans = (lse_span_t *)realloc (doc->spans[track], sizeof (lse_span_t) * (size_t)(doc->numspans[track] + 1));
	if (!spans)
		return -1;
	doc->spans[track] = spans;
	memmove (&spans[index + 2], &spans[index + 1], sizeof (lse_span_t) * (size_t)(doc->numspans[track] - index - 1));
	spans[index].end = t;
	Text (spans[index + 1].text, LSE_TEXT, text);
	spans[index + 1].start = t;
	spans[index + 1].end = s.end;
	spans[index + 1].unaligned = s.unaligned; /* both halves are the word as it was */
	++doc->numspans[track];
	return index + 1;
}

void LSE_PhonesOfWord (const lipsync_doc_t *doc, int word, int *first, int *count)
{
	*first = 0, *count = 0;
	if (!Valid (doc, LSE_WORDS, word))
		return;
	const lse_span_t *w = &doc->spans[LSE_WORDS][word];
	for (int i = 0; i < doc->numspans[LSE_PHONES]; ++i)
	{
		const lse_span_t *p = &doc->spans[LSE_PHONES][i];
		const float		  mid = (p->start + p->end) * 0.5f;
		if (mid >= w->start && mid < w->end)
		{
			if (!*count)
				*first = i;
			++*count;
		}
	}
}

/* ---- curves ---- */

int LSE_FindCurve (const lipsync_doc_t *doc, const char *name)
{
	for (int i = 0; i < doc->numcurves; ++i)
		if (!strcmp (doc->curves[i].name, name))
			return i;
	return -1;
}

int LSE_AddCurve (lipsync_doc_t *doc, const char *name)
{
	const int found = LSE_FindCurve (doc, name);
	if (found >= 0)
		return found;
	if (!name || !name[0] || strlen (name) >= LIPSYNC_NAME)
		return -1;
	lse_curve_t *curves = (lse_curve_t *)realloc (doc->curves, sizeof (lse_curve_t) * (size_t)(doc->numcurves + 1));
	if (!curves)
		return -1;
	doc->curves = curves;
	memset (&curves[doc->numcurves], 0, sizeof (lse_curve_t));
	Text (curves[doc->numcurves].name, LIPSYNC_NAME, name);
	return doc->numcurves++;
}

float LSE_Sample (const lipsync_doc_t *doc, int curve, float f)
{
	if (curve < 0 || curve >= doc->numcurves)
		return 0.0f;
	const lse_curve_t *cv = &doc->curves[curve];
	if (!cv->numkeys)
		return 0.0f;
	if (f <= (float)cv->keys[0].frame)
		return cv->keys[0].value;
	for (int k = 1; k < cv->numkeys; ++k)
	{
		const lse_key_t *a = &cv->keys[k - 1], *b = &cv->keys[k];
		if (f <= (float)b->frame)
			return a->value + (b->value - a->value) * (f - (float)a->frame) / (float)(b->frame - a->frame);
	}
	return cv->keys[cv->numkeys - 1].value;
}

int LSE_KeyAt (const lipsync_doc_t *doc, int curve, uint32_t frame)
{
	if (curve < 0 || curve >= doc->numcurves)
		return -1;
	for (int k = 0; k < doc->curves[curve].numkeys; ++k)
		if (doc->curves[curve].keys[k].frame == frame)
			return k;
	return -1;
}

int LSE_KeySet (lipsync_doc_t *doc, int curve, uint32_t frame, float value)
{
	if (curve < 0 || curve >= doc->numcurves || !isfinite (value) || frame > doc->frames)
		return -1;
	lse_curve_t *cv = &doc->curves[curve];
	int			 at = 0;
	while (at < cv->numkeys && cv->keys[at].frame < frame)
		++at;
	if (at < cv->numkeys && cv->keys[at].frame == frame)
	{
		cv->keys[at].value = Clamp01 (value);
		return at;
	}
	lse_key_t *keys = (lse_key_t *)realloc (cv->keys, sizeof (lse_key_t) * (size_t)(cv->numkeys + 1));
	if (!keys)
		return -1;
	cv->keys = keys;
	memmove (&keys[at + 1], &keys[at], sizeof (lse_key_t) * (size_t)(cv->numkeys - at));
	keys[at].frame = frame;
	keys[at].value = Clamp01 (value);
	++cv->numkeys;
	return at;
}

int LSE_KeyDelete (lipsync_doc_t *doc, int curve, int key)
{
	if (curve < 0 || curve >= doc->numcurves || key < 0 || key >= doc->curves[curve].numkeys)
		return 0;
	lse_curve_t *cv = &doc->curves[curve];
	memmove (&cv->keys[key], &cv->keys[key + 1], sizeof (lse_key_t) * (size_t)(cv->numkeys - key - 1));
	--cv->numkeys;
	return 1;
}

int LSE_KeyMove (lipsync_doc_t *doc, int curve, int key, int frame, float value)
{
	if (curve < 0 || curve >= doc->numcurves || key < 0 || key >= doc->curves[curve].numkeys || !isfinite (value))
		return -1;
	lse_curve_t *cv = &doc->curves[curve];
	const int	 lo = key > 0 ? (int)cv->keys[key - 1].frame + 1 : 0;
	const int	 hi = key + 1 < cv->numkeys ? (int)cv->keys[key + 1].frame - 1 : (int)doc->frames;
	if (frame < lo)
		frame = lo;
	if (frame > hi)
		frame = hi;
	cv->keys[key].frame = (uint32_t)frame;
	cv->keys[key].value = Clamp01 (value);
	return key;
}

void LSE_SetDense (lipsync_doc_t *doc, int curve, const float *values, int n, float tolerance)
{
	if (curve < 0 || curve >= doc->numcurves)
		return;
	lse_curve_t *cv = &doc->curves[curve];
	cv->numkeys = 0;
	if (n <= 0)
		return;
	float		  *q = (float *)malloc (sizeof (float) * (size_t)n);
	unsigned char *keep = (unsigned char *)calloc ((size_t)n, 1);
	int			  *stack = (int *)malloc (sizeof (int) * 2 * (size_t)(n + 1));
	lse_key_t	  *keys = (lse_key_t *)malloc (sizeof (lse_key_t) * (size_t)n);
	if (!q || !keep || !stack || !keys)
		goto done;
	float peak = 0.0f;
	for (int i = 0; i < n; ++i)
	{
		q[i] = (float)lrintf (Clamp01 (values[i]) * QUANT) / QUANT;
		if (q[i] > peak)
			peak = q[i];
	}
	if (peak <= tolerance)
		goto done; /* a shape that never moves has no keys */
	keep[0] = keep[n - 1] = 1;
	int top = 0;
	stack[top++] = 0, stack[top++] = n - 1;
	while (top)
	{
		const int b = stack[--top], a = stack[--top];
		if (b - a < 2)
			continue;
		float worst = -1.0f;
		int	  at = -1;
		for (int i = a + 1; i < b; ++i)
		{
			const float line = q[a] + (q[b] - q[a]) * (float)(i - a) / (float)(b - a), err = fabsf (q[i] - line);
			if (err > worst)
				worst = err, at = i;
		}
		if (worst > tolerance)
		{
			keep[at] = 1;
			stack[top++] = a, stack[top++] = at;
			stack[top++] = at, stack[top++] = b;
		}
	}
	int count = 0;
	for (int i = 0; i < n; ++i)
		if (keep[i])
			keys[count].frame = (uint32_t)i, keys[count].value = q[i], ++count;
	free (cv->keys);
	cv->keys = keys;
	cv->numkeys = count;
	keys = NULL;
done:
	free (q);
	free (keep);
	free (stack);
	free (keys);
}

void LSE_DropEmpty (lipsync_doc_t *doc)
{
	int out = 0;
	for (int i = 0; i < doc->numcurves; ++i)
	{
		if (doc->curves[i].numkeys)
			doc->curves[out++] = doc->curves[i];
		else
			free (doc->curves[i].keys);
	}
	doc->numcurves = out;
}

/* ---- undo ---- */

void LSE_HistoryClear (lse_history_t *h)
{
	for (int i = 0; i < h->numundo; ++i)
		LSE_Free (h->undo[i]);
	for (int i = 0; i < h->numredo; ++i)
		LSE_Free (h->redo[i]);
	h->numundo = h->numredo = 0;
}

void LSE_HistoryDrop (lse_history_t *h)
{
	if (h->numundo)
		LSE_Free (h->undo[--h->numundo]);
}

void LSE_HistoryPush (lse_history_t *h, const lipsync_doc_t *doc, const char *what)
{
	lipsync_doc_t *c = LSE_Clone (doc);
	if (!c)
		return;
	for (int i = 0; i < h->numredo; ++i)
		LSE_Free (h->redo[i]);
	h->numredo = 0;
	if (h->numundo == LSE_UNDO_MOST)
	{
		LSE_Free (h->undo[0]);
		memmove (&h->undo[0], &h->undo[1], sizeof (h->undo[0]) * (LSE_UNDO_MOST - 1));
		memmove (&h->undo_what[0], &h->undo_what[1], sizeof (h->undo_what[0]) * (LSE_UNDO_MOST - 1));
		--h->numundo;
	}
	h->undo[h->numundo] = c;
	Text (h->undo_what[h->numundo], sizeof (h->undo_what[0]), what);
	++h->numundo;
}

static const char *Swap (lipsync_doc_t **from, char (*from_what)[32], int *numfrom, lipsync_doc_t **to, char (*to_what)[32], int *numto, lipsync_doc_t **doc)
{
	if (!*numfrom)
		return NULL;
	if (*numto == LSE_UNDO_MOST)
	{
		LSE_Free (to[0]);
		memmove (&to[0], &to[1], sizeof (to[0]) * (LSE_UNDO_MOST - 1));
		memmove (&to_what[0], &to_what[1], sizeof (to_what[0]) * (LSE_UNDO_MOST - 1));
		--*numto;
	}
	--*numfrom;
	to[*numto] = *doc;
	memcpy (to_what[*numto], from_what[*numfrom], sizeof (to_what[0]));
	++*numto;
	*doc = from[*numfrom];
	return to_what[*numto - 1];
}

const char *LSE_Undo (lse_history_t *h, lipsync_doc_t **doc)
{
	return Swap (h->undo, h->undo_what, &h->numundo, h->redo, h->redo_what, &h->numredo, doc);
}

const char *LSE_Redo (lse_history_t *h, lipsync_doc_t **doc)
{
	return Swap (h->redo, h->redo_what, &h->numredo, h->undo, h->undo_what, &h->numundo, doc);
}
