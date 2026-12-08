/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quiver MDX animation clips: reading, checking and sampling. See mdxanim.h and docs/mdxanim.md. */
#include "mdxanim.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TRACK_BYTES 60 /* name, parent, flags, rotation 4f, position min 3f and range 3f, scale min and range */
#define EVENT_BYTES 16 /* kind, name, time, duration */

typedef struct
{
	const uint8_t *data;
	size_t		   size, at;
	int			   failed;
} cursor_t;

static uint32_t U32 (const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static float F32 (const uint8_t *p)
{
	const uint32_t bits = U32 (p);
	float		   f;
	memcpy (&f, &bits, 4);
	return f;
}

static const uint8_t *Take (cursor_t *c, size_t bytes)
{
	if (c->failed || bytes > c->size - c->at)
	{
		c->failed = 1;
		return NULL;
	}
	const uint8_t *p = c->data + c->at;
	c->at += bytes;
	return p;
}

static uint32_t TakeU32 (cursor_t *c)
{
	const uint8_t *p = Take (c, 4);
	return p ? U32 (p) : 0;
}

static float TakeF32 (cursor_t *c)
{
	const uint8_t *p = Take (c, 4);
	return p ? F32 (p) : 0.0f;
}

static int Fail (char *error, size_t error_size, const char *format, ...)
{
	if (error && error_size)
	{
		va_list args;
		va_start (args, format);
		vsnprintf (error, error_size, format, args);
		va_end (args);
	}
	return 0;
}

/* a string of the table, copied into out (size bytes with its NUL); 0 if the offset is not one or it is too long */
static int String (const uint8_t *strings, size_t strings_size, uint32_t offset, char *out, size_t size)
{
	if (!strings || offset >= strings_size) return 0;
	const uint8_t *end = memchr (strings + offset, 0, strings_size - offset);
	if (!end || (size_t)(end - (strings + offset)) >= size) return 0;
	memcpy (out, strings + offset, (size_t)(end - (strings + offset)) + 1);
	return 1;
}

void MDXAnim_Free (mdxanim_t *clip)
{
	if (!clip) return;
	free (clip->tracks);
	free (clip->keys);
	if (clip->curves)
		for (int i = 0; i < clip->numcurves; ++i)
		{
			free (clip->curves[i].frames);
			free (clip->curves[i].values);
		}
	free (clip->curves);
	free (clip->events);
	free (clip->sync);
	free (clip->root);
	free (clip);
}

static int Finite (const float *v, int n)
{
	for (int i = 0; i < n; ++i)
		if (!isfinite (v[i])) return 0;
	return 1;
}

static int ReadChunks (mdxanim_t *clip, const uint8_t *data, size_t size, char *error, size_t error_size)
{
	const uint32_t version = U32 (data + 4), count = U32 (data + 8);
	if (version != MDXANIM_VERSION) return Fail (error, error_size, "version %u; this engine reads %d", version, MDXANIM_VERSION);

	/* first the string table, wherever it is, so that names can be read whatever order the chunks are in */
	const uint8_t *strings = NULL;
	size_t		   strings_size = 0;
	{
		size_t at = 16;
		for (uint32_t i = 0; i < count; ++i)
		{
			if (size - at < 8) return Fail (error, error_size, "chunk %u: the file ends inside its header", i);
			const uint32_t length = U32 (data + at + 4);
			if (length > size - at - 8) return Fail (error, error_size, "chunk %u (%.4s): runs past the end of the file", i, (const char *)data + at);
			if (!memcmp (data + at, "STRS", 4))
			{
				if (strings) return Fail (error, error_size, "two string tables");
				strings = data + at + 8;
				strings_size = length;
				if (!length || strings[length - 1]) return Fail (error, error_size, "the string table does not end with a NUL");
			}
			at += 8 + length;
			at += (4 - (length & 3)) & 3;
			if (at > size) at = size;
		}
	}
	if (!strings) return Fail (error, error_size, "no string table");

	int	   have_clip = 0, have_keys = 0;
	size_t keys_words = 0;
	uint32_t root_frames = 0;
	size_t at = 16;
	for (uint32_t i = 0; i < count; ++i)
	{
		const uint8_t *kind = data + at;
		const uint32_t length = U32 (data + at + 4);
		cursor_t	   c = {data + at + 8, length, 0, 0};
		at += 8 + length;
		at += (4 - (length & 3)) & 3;
		if (at > size) at = size;

		if (!memcmp (kind, "CLIP", 4))
		{
			if (have_clip) return Fail (error, error_size, "two CLIP chunks");
			have_clip = 1;
			const uint32_t name = TakeU32 (&c);
			clip->rate = TakeF32 (&c);
			clip->frames = TakeU32 (&c);
			clip->flags = TakeU32 (&c);
			if (c.failed) return Fail (error, error_size, "CLIP: too short");
			if (!String (strings, strings_size, name, clip->name, sizeof (clip->name))) return Fail (error, error_size, "CLIP: its name is not in the string table");
			if (!isfinite (clip->rate) || clip->rate <= 0.0f || clip->rate > 1000.0f) return Fail (error, error_size, "CLIP: a rate of %g frames a second", clip->rate);
			if (clip->frames < 1 || clip->frames > 1000000) return Fail (error, error_size, "CLIP: %u frames", clip->frames);
			if (clip->flags & ~(uint32_t)(MDXANIM_LOOPS | MDXANIM_ADDITIVE)) return Fail (error, error_size, "CLIP: flags %#x this engine does not know", clip->flags);
			clip->duration = (float)(clip->frames - 1) / clip->rate;
		}
		else if (!memcmp (kind, "TRCK", 4))
		{
			if (clip->tracks) return Fail (error, error_size, "two TRCK chunks");
			const uint32_t n = TakeU32 (&c);
			if (c.failed || n > 1024 || (size_t)n * TRACK_BYTES != length - 4) return Fail (error, error_size, "TRCK: %u tracks in %u bytes", n, length);
			clip->tracks = (mdxanim_track_t *)calloc (n ? n : 1, sizeof (*clip->tracks));
			if (!clip->tracks) return Fail (error, error_size, "out of memory");
			clip->numtracks = (int)n;
			uint32_t words = 0;
			for (uint32_t t = 0; t < n; ++t)
			{
				mdxanim_track_t *track = &clip->tracks[t];
				const uint32_t	 name = TakeU32 (&c);
				track->parent = (int)TakeU32 (&c);
				track->flags = TakeU32 (&c);
				for (int k = 0; k < 4; ++k) track->rotation[k] = TakeF32 (&c);
				for (int k = 0; k < 3; ++k) track->position_min[k] = TakeF32 (&c);
				for (int k = 0; k < 3; ++k) track->position_range[k] = TakeF32 (&c);
				track->scale_min = TakeF32 (&c);
				track->scale_range = TakeF32 (&c);
				if (!String (strings, strings_size, name, track->name, sizeof (track->name)) || !track->name[0])
					return Fail (error, error_size, "track %u: no name, or one longer than %d bytes", t, MDXANIM_NAME - 1);
				for (uint32_t o = 0; o < t; ++o)
					if (!strcmp (clip->tracks[o].name, track->name)) return Fail (error, error_size, "track %s: twice", track->name);
				if (track->parent < -1 || track->parent >= (int)t) return Fail (error, error_size, "track %s: its parent is not a track before it", track->name);
				if (track->flags & ~(uint32_t)(MDXANIM_ROTATES | MDXANIM_MOVES | MDXANIM_SCALES))
					return Fail (error, error_size, "track %s: flags %#x this engine does not know", track->name, track->flags);
				if (!Finite (track->rotation, 4) || !Finite (track->position_min, 3) || !Finite (track->position_range, 3) || !isfinite (track->scale_min) ||
					!isfinite (track->scale_range))
					return Fail (error, error_size, "track %s: a number that is not one", track->name);
				const float length_q = sqrtf (track->rotation[0] * track->rotation[0] + track->rotation[1] * track->rotation[1] +
											  track->rotation[2] * track->rotation[2] + track->rotation[3] * track->rotation[3]);
				if (!(track->flags & MDXANIM_ROTATES) && fabsf (length_q - 1.0f) > 1e-3f) return Fail (error, error_size, "track %s: a turn that is not of unit length", track->name);
				for (int k = 0; k < 3; ++k)
					if (track->position_range[k] < 0.0f) return Fail (error, error_size, "track %s: a range below zero", track->name);
				if (track->scale_range < 0.0f) return Fail (error, error_size, "track %s: a range below zero", track->name);
				track->offset = words;
				words += (track->flags & MDXANIM_ROTATES ? 3 : 0) + (track->flags & MDXANIM_MOVES ? 3 : 0) + (track->flags & MDXANIM_SCALES ? 1 : 0);
			}
			clip->stride = words;
		}
		else if (!memcmp (kind, "KEYS", 4))
		{
			if (have_keys) return Fail (error, error_size, "two KEYS chunks");
			have_keys = 1;
			if (length & 1) return Fail (error, error_size, "KEYS: an odd length");
			clip->keys = (uint16_t *)malloc (length ? length : 2);
			if (!clip->keys) return Fail (error, error_size, "out of memory");
			for (uint32_t w = 0; w < length / 2; ++w)
				clip->keys[w] = (uint16_t)(c.data[w * 2] | (c.data[w * 2 + 1] << 8));
			keys_words = length / 2; /* checked against the tracks once all chunks are read */
		}
		else if (!memcmp (kind, "CURV", 4))
		{
			if (clip->curves) return Fail (error, error_size, "two CURV chunks");
			const uint32_t n = TakeU32 (&c);
			if (c.failed || n > 4096) return Fail (error, error_size, "CURV: %u curves", n);
			clip->curves = (mdxanim_curve_t *)calloc (n ? n : 1, sizeof (*clip->curves));
			if (!clip->curves) return Fail (error, error_size, "out of memory");
			clip->numcurves = (int)n;
			for (uint32_t k = 0; k < n; ++k)
			{
				mdxanim_curve_t *curve = &clip->curves[k];
				const uint32_t	 name = TakeU32 (&c);
				curve->numkeys = TakeU32 (&c);
				if (c.failed || !String (strings, strings_size, name, curve->name, sizeof (curve->name)) || !curve->name[0])
					return Fail (error, error_size, "curve %u: no name, or one longer than %d bytes", k, MDXANIM_NAME - 1);
				if (curve->numkeys < 1 || curve->numkeys > (c.size - c.at) / 8) return Fail (error, error_size, "curve %s: %u keys", curve->name, curve->numkeys);
				curve->frames = (uint32_t *)malloc (curve->numkeys * sizeof (uint32_t));
				curve->values = (float *)malloc (curve->numkeys * sizeof (float));
				if (!curve->frames || !curve->values) return Fail (error, error_size, "out of memory");
				for (uint32_t key = 0; key < curve->numkeys; ++key) curve->frames[key] = TakeU32 (&c);
				for (uint32_t key = 0; key < curve->numkeys; ++key) curve->values[key] = TakeF32 (&c);
				for (uint32_t key = 0; key < curve->numkeys; ++key)
				{
					if (key && curve->frames[key] <= curve->frames[key - 1]) return Fail (error, error_size, "curve %s: keys not in order", curve->name);
					if (!isfinite (curve->values[key])) return Fail (error, error_size, "curve %s: a value that is not a number", curve->name);
				}
			}
			if (c.failed) return Fail (error, error_size, "CURV: too short");
		}
		else if (!memcmp (kind, "EVNT", 4))
		{
			if (clip->events) return Fail (error, error_size, "two EVNT chunks");
			const uint32_t n = TakeU32 (&c);
			if (c.failed || n > 65536 || (size_t)n * EVENT_BYTES != length - 4) return Fail (error, error_size, "EVNT: %u events in %u bytes", n, length);
			clip->events = (mdxanim_event_t *)calloc (n ? n : 1, sizeof (*clip->events));
			if (!clip->events) return Fail (error, error_size, "out of memory");
			clip->numevents = (int)n;
			for (uint32_t e = 0; e < n; ++e)
			{
				mdxanim_event_t *event = &clip->events[e];
				event->kind = (mdxanim_event_kind_t)TakeU32 (&c);
				const uint32_t name = TakeU32 (&c);
				event->time = TakeF32 (&c);
				event->duration = TakeF32 (&c);
				if (!String (strings, strings_size, name, event->name, sizeof (event->name))) return Fail (error, error_size, "event %u: its name is not in the string table", e);
				if (!isfinite (event->time) || !isfinite (event->duration) || event->time < 0.0f || event->duration < 0.0f)
					return Fail (error, error_size, "event %s: a time below zero or not a number", event->name);
				if (e && event->time < clip->events[e - 1].time) return Fail (error, error_size, "event %s: events not in time order", event->name);
			}
		}
		else if (!memcmp (kind, "ROOT", 4))
		{
			if (clip->root) return Fail (error, error_size, "two ROOT chunks");
			const uint32_t n = TakeU32 (&c);
			if (c.failed || n > 1000000 || (size_t)n * 28 != length - 4) return Fail (error, error_size, "ROOT: %u frames in %u bytes", n, length);
			clip->root = (float *)malloc ((size_t)n * 28 + 4);
			root_frames = n;
			if (!clip->root) return Fail (error, error_size, "out of memory");
			for (uint32_t k = 0; k < n * 7; ++k) clip->root[k] = TakeF32 (&c);
			if (!Finite (clip->root, (int)(n * 7))) return Fail (error, error_size, "ROOT: a number that is not one");
		}
		/* STRS was read above; INFO and chunks this engine does not know are passed over */
	}
	if (!have_clip) return Fail (error, error_size, "no CLIP chunk");
	if (!clip->tracks && !clip->curves) return Fail (error, error_size, "neither tracks nor curves");
	const size_t words = (size_t)clip->frames * clip->stride;
	if (words != keys_words) return Fail (error, error_size, "KEYS: %zu numbers for %u frames of %u", keys_words, clip->frames, clip->stride);
	if (clip->root && root_frames != clip->frames) return Fail (error, error_size, "ROOT: %u frames in a clip of %u", root_frames, clip->frames);
	for (int k = 0; k < clip->numcurves; ++k)
		if (clip->curves[k].frames[clip->curves[k].numkeys - 1] >= clip->frames)
			return Fail (error, error_size, "curve %s: a key after the last frame", clip->curves[k].name);
	for (int e = 0; e < clip->numevents; ++e)
		if (clip->events[e].time + clip->events[e].duration > clip->duration + 0.5f / clip->rate)
			return Fail (error, error_size, "event %s: after the end of the clip", clip->events[e].name);
	for (int e = 0; e < clip->numevents; ++e)
		if (clip->events[e].kind == MDXANIM_EVENT_SYNC) ++clip->numsync;
	if (clip->numsync)
	{
		clip->sync = (int *)malloc (sizeof (int) * (size_t)clip->numsync);
		if (!clip->sync) return Fail (error, error_size, "out of memory");
		for (int e = 0, s = 0; e < clip->numevents; ++e)
			if (clip->events[e].kind == MDXANIM_EVENT_SYNC) clip->sync[s++] = e;
	}
	return 1;
}

mdxanim_t *MDXAnim_Read (const void *data, size_t size, char *error, size_t error_size)
{
	if (error && error_size) error[0] = 0;
	if (!data || size < 16 || memcmp (data, MDXANIM_MAGIC, 4))
	{
		Fail (error, error_size, "not an MDX animation clip");
		return NULL;
	}
	mdxanim_t *clip = (mdxanim_t *)calloc (1, sizeof (*clip));
	if (!clip)
	{
		Fail (error, error_size, "out of memory");
		return NULL;
	}
	if (!ReadChunks (clip, (const uint8_t *)data, size, error, error_size))
	{
		MDXAnim_Free (clip);
		return NULL;
	}
	return clip;
}

int MDXAnim_FindTrack (const mdxanim_t *clip, const char *name)
{
	for (int i = 0; clip && i < clip->numtracks; ++i)
		if (!strcmp (clip->tracks[i].name, name)) return i;
	return -1;
}

int MDXAnim_FindCurve (const mdxanim_t *clip, const char *name)
{
	for (int i = 0; clip && i < clip->numcurves; ++i)
		if (!strcmp (clip->curves[i].name, name)) return i;
	return -1;
}

float MDXAnim_Wrap (const mdxanim_t *clip, float seconds, int loop)
{
	if (!clip || !(clip->duration > 0.0f) || !isfinite (seconds)) return 0.0f;
	if (loop)
	{
		float t = fmodf (seconds, clip->duration);
		return t < 0.0f ? t + clip->duration : t;
	}
	return seconds < 0.0f ? 0.0f : seconds > clip->duration ? clip->duration : seconds;
}

/* 48 bits of a turn: the three smallest of its four numbers, each between -1/sqrt 2 and 1/sqrt 2, in 15, 15 and
 * 16 bits; which one was left out in the top bits of the first two. The one left out is the largest, and not
 * below zero (the turn and its negative are the same turn), so it is what makes the four of unit length. */
static void DecodeRotation (const uint16_t *w, float out[4])
{
	const float	 r = 0.70710678f;
	const int	 largest = (w[0] >> 15) | ((w[1] >> 15) << 1);
	const float	 a = ((float)(w[0] & 0x7fff) / 32767.0f * 2.0f - 1.0f) * r;
	const float	 b = ((float)(w[1] & 0x7fff) / 32767.0f * 2.0f - 1.0f) * r;
	const float	 c = ((float)w[2] / 65535.0f * 2.0f - 1.0f) * r;
	const float	 left = 1.0f - a * a - b * b - c * c;
	const float	 small[3] = {a, b, c};
	for (int k = 0, s = 0; k < 4; ++k)
		out[k] = k == largest ? (left > 0.0f ? sqrtf (left) : 0.0f) : small[s++];
}

static void FrameTrack (const mdxanim_t *clip, const mdxanim_track_t *track, uint32_t frame, animxform_t *out)
{
	const uint16_t *w = clip->keys ? clip->keys + (size_t)frame * clip->stride + track->offset : NULL;
	if (w && (track->flags & MDXANIM_ROTATES))
	{
		DecodeRotation (w, out->rotation);
		w += 3;
	}
	else
		memcpy (out->rotation, track->rotation, sizeof (out->rotation));
	for (int k = 0; k < 3; ++k)
		out->position[k] = track->position_min[k];
	if (w && (track->flags & MDXANIM_MOVES))
	{
		for (int k = 0; k < 3; ++k)
			out->position[k] += track->position_range[k] * ((float)w[k] / 65535.0f);
		w += 3;
	}
	out->scale = track->scale_min;
	if (w && (track->flags & MDXANIM_SCALES)) out->scale += track->scale_range * ((float)w[0] / 65535.0f);
}

/* the two frames round a time and how far between them it is */
static void Frames (const mdxanim_t *clip, float seconds, uint32_t *f0, uint32_t *f1, float *between)
{
	float at = seconds * clip->rate;
	if (!(at > 0.0f)) at = 0.0f;
	const float last = (float)(clip->frames - 1);
	if (at >= last)
	{
		*f0 = *f1 = clip->frames - 1;
		*between = 0.0f;
		return;
	}
	*f0 = (uint32_t)at;
	*f1 = *f0 + 1 < clip->frames ? *f0 + 1 : *f0;
	*between = at - (float)*f0;
}

void MDXAnim_SampleTrack (const mdxanim_t *clip, int track, float seconds, animxform_t *out)
{
	uint32_t f0, f1;
	float	 between;
	Frames (clip, seconds, &f0, &f1, &between);
	animxform_t a, b;
	FrameTrack (clip, &clip->tracks[track], f0, &a);
	if (f1 == f0 || between <= 0.0f)
	{
		*out = a;
		return;
	}
	FrameTrack (clip, &clip->tracks[track], f1, &b);
	AnimPose_Blend (out, &a, &b, 1, between, NULL);
}

void MDXAnim_SamplePose (const mdxanim_t *clip, const int *track_for_joint, int numjoints, float seconds, const animxform_t *bind, animxform_t *out)
{
	for (int j = 0; j < numjoints; ++j)
	{
		const int track = track_for_joint ? track_for_joint[j] : -1;
		if (clip && track >= 0 && track < clip->numtracks)
			MDXAnim_SampleTrack (clip, track, seconds, &out[j]);
		else if (bind && !(clip && (clip->flags & MDXANIM_ADDITIVE)))
			out[j] = bind[j];
		else
			AnimXform_Identity (&out[j]);
	}
}

float MDXAnim_SampleCurve (const mdxanim_t *clip, int curve, float seconds)
{
	const mdxanim_curve_t *c = &clip->curves[curve];
	const float			   at = seconds * clip->rate;
	if (!(at > (float)c->frames[0])) return c->values[0];
	if (at >= (float)c->frames[c->numkeys - 1]) return c->values[c->numkeys - 1];
	uint32_t lo = 0, hi = c->numkeys - 1; /* frames[lo] <= at < frames[hi] */
	while (hi - lo > 1)
	{
		const uint32_t mid = (lo + hi) / 2;
		if ((float)c->frames[mid] <= at)
			lo = mid;
		else
			hi = mid;
	}
	const float w = (at - (float)c->frames[lo]) / (float)(c->frames[hi] - c->frames[lo]);
	return c->values[lo] + (c->values[hi] - c->values[lo]) * w;
}

int MDXAnim_EventsBetween (const mdxanim_t *clip, float from, float to, int loop, int *indexes, int most)
{
	int found = 0;
	if (!clip) return 0;
	const int wraps = loop && to < from;
	for (int e = 0; e < clip->numevents; ++e)
	{
		const float t = clip->events[e].time;
		const int	in = wraps ? (t > from || t <= to) : (t > from && t <= to);
		if (!in) continue;
		if (found < most && indexes) indexes[found] = e;
		++found;
	}
	if (wraps && indexes && found <= most)
	{
		/* in the order they are passed: those after `from` first, then those from the start */
		int tmp[64], n = 0;
		for (int i = 0; i < found && n < 64; ++i)
			if (clip->events[indexes[i]].time > from) tmp[n++] = indexes[i];
		for (int i = 0; i < found && n < 64; ++i)
			if (clip->events[indexes[i]].time <= from) tmp[n++] = indexes[i];
		if (n == found) memcpy (indexes, tmp, sizeof (int) * (size_t)n);
	}
	return found;
}

void MDXAnim_RootAt (const mdxanim_t *clip, float seconds, animxform_t *out)
{
	AnimXform_Identity (out);
	if (!clip || !clip->root) return;
	uint32_t f0, f1;
	float	 between;
	Frames (clip, seconds, &f0, &f1, &between);
	animxform_t a, b;
	AnimXform_Identity (&a);
	AnimXform_Identity (&b);
	memcpy (a.position, clip->root + f0 * 7, sizeof (a.position));
	memcpy (a.rotation, clip->root + f0 * 7 + 3, sizeof (a.rotation));
	memcpy (b.position, clip->root + f1 * 7, sizeof (b.position));
	memcpy (b.rotation, clip->root + f1 * 7 + 3, sizeof (b.rotation));
	AnimPose_Blend (out, &a, &b, 1, between, NULL);
}

void MDXAnim_SyncTime (const mdxanim_t *clip, float seconds, int *event, float *percent)
{
	*event = 0;
	*percent = 0.0f;
	if (!clip || !(clip->duration > 0.0f)) return;
	const int loop = (clip->flags & MDXANIM_LOOPS) != 0;
	if (!clip->numsync)
	{
		*percent = seconds / clip->duration;
		*percent = *percent < 0.0f ? 0.0f : *percent > 1.0f ? 1.0f : *percent;
		return;
	}
	int at = -1;
	for (int s = 0; s < clip->numsync; ++s)
		if (clip->events[clip->sync[s]].time <= seconds) at = s;
	if (at < 0 && !loop) return; /* before the first marker of a clip that does not loop: the first, not begun */
	if (at < 0) at = clip->numsync - 1;
	const float start = clip->events[clip->sync[at]].time;
	float		end = at + 1 < clip->numsync ? clip->events[clip->sync[at + 1]].time : (loop ? clip->events[clip->sync[0]].time + clip->duration : clip->duration);
	float		t = seconds;
	if (t < start) t += clip->duration; /* round from the last marker */
	*event = at;
	*percent = end > start ? (t - start) / (end - start) : 0.0f;
	*percent = *percent < 0.0f ? 0.0f : *percent > 1.0f ? 1.0f : *percent;
}
