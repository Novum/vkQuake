/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Quiver MDX: reading, checking and morphing. See mdx.h and docs/mdx.md. */
#include "mdx.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static int Take (cursor_t *c, size_t bytes, const uint8_t **out)
{
	if (c->failed || bytes > c->size - c->at)
	{
		c->failed = 1;
		return 0;
	}
	*out = c->data + c->at;
	c->at += bytes;
	return 1;
}

static uint32_t TakeU32 (cursor_t *c)
{
	const uint8_t *p;
	return Take (c, 4, &p) ? U32 (p) : 0;
}

static float TakeF32 (cursor_t *c)
{
	uint32_t bits = TakeU32 (c);
	float	 f;
	memcpy (&f, &bits, 4);
	return f;
}

/* count values of 4 bytes, little-endian, into a new array; NULL on a short chunk or no memory */
static void *TakeArray32 (cursor_t *c, size_t count)
{
	const uint8_t *p;
	if (count > (SIZE_MAX / 4) || !Take (c, count * 4, &p)) return NULL;
	uint32_t *out = (uint32_t *)malloc (count ? count * 4 : 1);
	if (!out) return NULL;
	for (size_t i = 0; i < count; ++i)
		out[i] = U32 (p + i * 4);
	return out;
}

static uint16_t *TakeArray16 (cursor_t *c, size_t count)
{
	const uint8_t *p;
	if (count > (SIZE_MAX / 2) || !Take (c, count * 2, &p)) return NULL;
	uint16_t *out = (uint16_t *)malloc (count ? count * 2 : 1);
	if (!out) return NULL;
	for (size_t i = 0; i < count; ++i)
		out[i] = (uint16_t)(p[i * 2] | (p[i * 2 + 1] << 8));
	return out;
}

static int Finite (const float *v, size_t count)
{
	for (size_t i = 0; i < count; ++i)
		if (!isfinite (v[i])) return 0;
	return 1;
}

typedef struct
{
	const char *data;
	size_t		size;
} strings_t;

/* The string at offset, copied into out; 0 if it is not a whole string of the table or will not fit */
static int String (const strings_t *s, uint32_t offset, char *out, size_t out_size)
{
	if (!s->data || offset >= s->size) return 0;
	const char *start = s->data + offset;
	const char *end = memchr (start, 0, s->size - offset);
	if (!end || (size_t)(end - start) >= out_size) return 0;
	memcpy (out, start, (size_t)(end - start) + 1);
	return 1;
}

static void Fail (char *error, size_t error_size, const char *format, ...)
{
	if (!error || !error_size) return;
	va_list args;
	va_start (args, format);
	vsnprintf (error, error_size, format, args);
	va_end (args);
}

void MDX_Free (mdx_model_t *m)
{
	if (!m) return;
	for (int i = 0; i < m->numsurfaces; ++i)
	{
		mdx_surface_t *s = &m->surfaces[i];
		free (s->positions);
		free (s->normals);
		free (s->tangents);
		free (s->uvs);
		free (s->joints);
		free (s->weights);
		free (s->indexes);
	}
	for (int i = 0; i < m->numdeltas; ++i)
	{
		free (m->deltas[i].vertices);
		free (m->deltas[i].positions);
		free (m->deltas[i].normals);
	}
	for (int i = 0; i < m->numvisemes; ++i)
		free (m->visemes[i].terms);
	free (m->joints);
	free (m->surfaces);
	free (m->deltas);
	free (m->morph_names);
	free (m->visemes);
	free (m);
}

int MDX_FindMorph (const mdx_model_t *m, const char *name)
{
	for (int i = 0; m && i < m->nummorphs; ++i)
		if (!strcmp (m->morph_names[i], name)) return i;
	return -1;
}

int MDX_FindViseme (const mdx_model_t *m, const char *name)
{
	for (int i = 0; m && i < m->numvisemes; ++i)
		if (!strcmp (m->visemes[i].name, name)) return i;
	return -1;
}

/* A morph's index by name, a new one if it has not been seen; -1 if there is no room */
static int MorphIndex (mdx_model_t *m, const char *name, int *capacity)
{
	int found = MDX_FindMorph (m, name);
	if (found >= 0) return found;
	if (m->nummorphs == *capacity)
	{
		int	  grown = *capacity ? *capacity * 2 : 64;
		void *names = realloc (m->morph_names, (size_t)grown * MDX_NAME);
		if (!names) return -1;
		m->morph_names = (char (*)[MDX_NAME])names;
		*capacity = grown;
	}
	memcpy (m->morph_names[m->nummorphs], name, strlen (name) + 1);
	return m->nummorphs++;
}

static int Grow (void **array, int count, int *capacity, size_t item)
{
	if (count < *capacity) return 1;
	int	  grown = *capacity ? *capacity * 2 : 8;
	void *more = realloc (*array, (size_t)grown * item);
	if (!more) return 0;
	memset ((char *)more + (size_t)*capacity * item, 0, (size_t)(grown - *capacity) * item);
	*array = more;
	*capacity = grown;
	return 1;
}

#define FAIL(...)                                    \
	do                                               \
	{                                                \
		Fail (error, error_size, __VA_ARGS__);       \
		goto failed;                                 \
	} while (0)

mdx_model_t *MDX_Read (const void *bytes, size_t size, char *error, size_t error_size)
{
	if (error && error_size) error[0] = 0;
	const uint8_t *data = (const uint8_t *)bytes;
	if (!data || size < 16 || memcmp (data, MDX_MAGIC, 4))
	{
		Fail (error, error_size, "not an MDX file");
		return NULL;
	}
	const uint32_t version = U32 (data + 4), chunks = U32 (data + 8);
	if (version != MDX_VERSION)
	{
		Fail (error, error_size, "MDX version %u; this engine reads version %d", version, MDX_VERSION);
		return NULL;
	}
	mdx_model_t *m = (mdx_model_t *)calloc (1, sizeof (*m));
	if (!m) return NULL;
	int		  surface_capacity = 0, delta_capacity = 0, morph_capacity = 0;
	strings_t strings = {NULL, 0};
	/* Morph and viseme chunks name things by strings and may come before the table, so the chunks are read twice:
	 * first for where they are, then for what they say. */
	size_t at = 16;
	for (uint32_t i = 0; i < chunks; ++i)
	{
		if (size - at < 8) FAIL ("the file ends inside the header of chunk %u", i);
		const uint32_t length = U32 (data + at + 4);
		if (length > size - at - 8) FAIL ("chunk %u runs past the end of the file", i);
		if (!memcmp (data + at, "STRS", 4))
		{
			if (!length || data[at + 8 + length - 1] != 0) FAIL ("the string table does not end with a NUL");
			strings.data = (const char *)data + at + 8;
			strings.size = length;
		}
		at += 8 + (size_t)length + ((4 - (length & 3)) & 3);
		if (at > size) at = size;
	}
	if (!strings.data) FAIL ("there is no string table");

	at = 16;
	int seen_joints = 0;
	for (uint32_t i = 0; i < chunks; ++i)
	{
		const uint8_t *id = data + at;
		const uint32_t length = U32 (data + at + 4);
		cursor_t	   c = {data + at + 8, length, 0, 0};
		at += 8 + (size_t)length + ((4 - (length & 3)) & 3);
		if (at > size) at = size;

		if (!memcmp (id, "JNTS", 4))
		{
			if (seen_joints++) FAIL ("two skeletons");
			const uint32_t count = TakeU32 (&c);
			if (!count || count > 32768 || count > (length - 4) / 36) FAIL ("a skeleton of %u joints in %u bytes", count, length);
			m->joints = (mdx_joint_t *)calloc (count, sizeof (mdx_joint_t));
			if (!m->joints) FAIL ("out of memory");
			m->numjoints = (int)count;
			for (uint32_t j = 0; j < count; ++j)
			{
				mdx_joint_t *joint = &m->joints[j];
				if (!String (&strings, TakeU32 (&c), joint->name, sizeof (joint->name)) || !joint->name[0])
					FAIL ("joint %u: a name of 1 to %d bytes", j, MDX_NAME - 1);
				joint->parent = (int)TakeU32 (&c);
				for (int k = 0; k < 3; ++k)
					joint->position[k] = TakeF32 (&c);
				for (int k = 0; k < 4; ++k)
					joint->rotation[k] = TakeF32 (&c);
				if (joint->parent < -1 || joint->parent >= (int)j) FAIL ("joint %s: its parent does not come before it", joint->name);
				if (!Finite (joint->position, 3) || !Finite (joint->rotation, 4)) FAIL ("joint %s: a bind pose that is not numbers", joint->name);
				for (uint32_t k = 0; k < j; ++k)
					if (!strcmp (m->joints[k].name, joint->name)) FAIL ("two joints called %s", joint->name);
			}
		}
		else if (!memcmp (id, "SURF", 4))
		{
			if (!Grow ((void **)&m->surfaces, m->numsurfaces, &surface_capacity, sizeof (mdx_surface_t))) FAIL ("out of memory");
			mdx_surface_t *s = &m->surfaces[m->numsurfaces++];
			const uint32_t name = TakeU32 (&c), shader = TakeU32 (&c);
			s->numverts = TakeU32 (&c);
			s->numtris = TakeU32 (&c);
			s->influences = TakeU32 (&c);
			s->flags = TakeU32 (&c);
			const int n = m->numsurfaces - 1;
			if (c.failed) FAIL ("surface %d: its header is cut short", n);
			if (!String (&strings, name, s->name, sizeof (s->name)) || !String (&strings, shader, s->shader, sizeof (s->shader)))
				FAIL ("surface %d: a name or shader that is not in the string table, or longer than %d bytes", n, MDX_SHADER - 1);
			if (!s->numverts || s->numverts > MDX_MOST_VERTICES) FAIL ("surface %s: %u vertices; 1 to %d", s->name, s->numverts, MDX_MOST_VERTICES);
			if (!s->numtris || s->numtris > (UINT32_MAX / 3)) FAIL ("surface %s: %u triangles", s->name, s->numtris);
			if (s->influences != 4 && s->influences != 8) FAIL ("surface %s: %u influences; 4 or 8", s->name, s->influences);
			const size_t v = s->numverts, k = s->influences;
			s->positions = (float *)TakeArray32 (&c, v * 3);
			s->normals = (float *)TakeArray32 (&c, v * 3);
			if (s->flags & MDX_SURF_TANGENTS) s->tangents = (float *)TakeArray32 (&c, v * 4);
			s->uvs = (float *)TakeArray32 (&c, v * 2);
			s->joints = TakeArray16 (&c, v * k);
			s->weights = (float *)TakeArray32 (&c, v * k);
			s->indexes = (uint32_t *)TakeArray32 (&c, (size_t)s->numtris * 3);
			if (c.failed || !s->indexes) FAIL ("surface %s: shorter than its counts say", s->name);
			if (!Finite (s->positions, v * 3) || !Finite (s->normals, v * 3) || !Finite (s->uvs, v * 2) ||
				(s->tangents && !Finite (s->tangents, v * 4)) || !Finite (s->weights, v * k))
				FAIL ("surface %s: values that are not numbers", s->name);
			for (size_t t = 0; t < (size_t)s->numtris * 3; ++t)
				if (s->indexes[t] >= s->numverts) FAIL ("surface %s: a triangle names vertex %u of %u", s->name, s->indexes[t], s->numverts);
			for (size_t vi = 0; vi < v; ++vi)
			{
				float total = 0;
				for (size_t j = 0; j < k; ++j)
				{
					const float w = s->weights[vi * k + j];
					if (w < 0) FAIL ("surface %s: vertex %zu has a weight below zero", s->name, vi);
					total += w;
				}
				if (fabsf (total - 1.0f) > 1e-3f) FAIL ("surface %s: vertex %zu's weights add up to %g, not one", s->name, vi, (double)total);
			}
		}
		else if (!memcmp (id, "MRPH", 4))
		{
			if (!Grow ((void **)&m->deltas, m->numdeltas, &delta_capacity, sizeof (mdx_delta_t))) FAIL ("out of memory");
			mdx_delta_t *d = &m->deltas[m->numdeltas++];
			char		 name[MDX_NAME];
			if (!String (&strings, TakeU32 (&c), name, sizeof (name)) || !name[0]) FAIL ("a morph with a name of 1 to %d bytes", MDX_NAME - 1);
			d->surface = TakeU32 (&c);
			d->count = TakeU32 (&c);
			if (c.failed || d->count > MDX_MOST_VERTICES) FAIL ("morph %s: its header is wrong", name);
			d->morph = MorphIndex (m, name, &morph_capacity);
			if (d->morph < 0) FAIL ("out of memory");
			d->vertices = (uint32_t *)TakeArray32 (&c, d->count);
			d->positions = (float *)TakeArray32 (&c, (size_t)d->count * 3);
			d->normals = (float *)TakeArray32 (&c, (size_t)d->count * 3);
			if (c.failed || !d->normals) FAIL ("morph %s: shorter than its count says", name);
			if (!Finite (d->positions, (size_t)d->count * 3) || !Finite (d->normals, (size_t)d->count * 3)) FAIL ("morph %s: values that are not numbers", name);
		}
		else if (!memcmp (id, "VISM", 4))
		{
			if (m->visemes) FAIL ("two viseme tables");
			const uint32_t count = TakeU32 (&c);
			if (count > 1024 || count > length / 8) FAIL ("a viseme table of %u", count);
			m->visemes = (mdx_viseme_t *)calloc (count ? count : 1, sizeof (mdx_viseme_t));
			if (!m->visemes) FAIL ("out of memory");
			for (uint32_t v = 0; v < count; ++v)
			{
				mdx_viseme_t *vis = &m->visemes[m->numvisemes++];
				if (!String (&strings, TakeU32 (&c), vis->name, sizeof (vis->name))) FAIL ("viseme %u: a name too long", v);
				const uint32_t terms = TakeU32 (&c);
				if (c.failed || terms > 1024) FAIL ("viseme %s: %u terms", vis->name, terms);
				vis->terms = (mdx_term_t *)calloc (terms ? terms : 1, sizeof (mdx_term_t));
				if (!vis->terms) FAIL ("out of memory");
				for (uint32_t t = 0; t < terms; ++t)
				{
					char morph[MDX_NAME];
					if (!String (&strings, TakeU32 (&c), morph, sizeof (morph))) FAIL ("viseme %s: a morph name too long", vis->name);
					vis->terms[t].weight = TakeF32 (&c);
					vis->terms[t].morph = MorphIndex (m, morph, &morph_capacity);
					if (vis->terms[t].morph < 0) FAIL ("out of memory");
					if (!isfinite (vis->terms[t].weight)) FAIL ("viseme %s: a weight that is not a number", vis->name);
					vis->numterms++;
				}
			}
			if (c.failed) FAIL ("the viseme table is cut short");
		}
		/* STRS was read above; INFO and chunks this engine does not know are passed over */
	}
	if (!m->numjoints) FAIL ("there is no skeleton");
	if (!m->numsurfaces) FAIL ("there are no surfaces");
	for (int s = 0; s < m->numsurfaces; ++s)
	{
		const mdx_surface_t *surf = &m->surfaces[s];
		for (size_t j = 0; j < (size_t)surf->numverts * surf->influences; ++j)
			if (surf->joints[j] >= m->numjoints) FAIL ("surface %s: a vertex on joint %u of %d", surf->name, surf->joints[j], m->numjoints);
	}
	for (int i = 0; i < m->numdeltas; ++i)
	{
		const mdx_delta_t *d = &m->deltas[i];
		if (d->surface >= (uint32_t)m->numsurfaces) FAIL ("morph %s: on surface %u of %d", m->morph_names[d->morph], d->surface, m->numsurfaces);
		for (uint32_t v = 0; v < d->count; ++v)
			if (d->vertices[v] >= m->surfaces[d->surface].numverts || (v && d->vertices[v] <= d->vertices[v - 1]))
				FAIL ("morph %s: its vertices are not in rising order on its surface", m->morph_names[d->morph]);
		for (int j = 0; j < i; ++j)
			if (m->deltas[j].morph == d->morph && m->deltas[j].surface == d->surface)
				FAIL ("morph %s: twice on one surface", m->morph_names[d->morph]);
	}
	/* A viseme that names a morph no surface has: the morph exists but moves nothing, which is allowed */
	return m;

failed:
	MDX_Free (m);
	return NULL;
}

void MDX_ClockwiseIndexes (const mdx_surface_t *s, uint16_t *out)
{
	/* MDX_Read has checked that every index is below numverts, which is at most 65535 */
	for (size_t t = 0; t < (size_t)s->numtris; ++t)
	{
		out[t * 3 + 0] = (uint16_t)s->indexes[t * 3 + 0];
		out[t * 3 + 1] = (uint16_t)s->indexes[t * 3 + 2];
		out[t * 3 + 2] = (uint16_t)s->indexes[t * 3 + 1];
	}
}

void MDX_AddViseme (const mdx_model_t *m, int viseme, float weight, float *morph_weights)
{
	if (!m || viseme < 0 || viseme >= m->numvisemes) return;
	const mdx_viseme_t *v = &m->visemes[viseme];
	for (int t = 0; t < v->numterms; ++t)
		morph_weights[v->terms[t].morph] += weight * v->terms[t].weight;
}

void MDX_MorphSurface (const mdx_model_t *m, int surface, const float *morph_weights, float *positions, float *normals)
{
	const mdx_surface_t *s = &m->surfaces[surface];
	memcpy (positions, s->positions, sizeof (float) * 3 * s->numverts);
	memcpy (normals, s->normals, sizeof (float) * 3 * s->numverts);
	if (morph_weights)
		for (int i = 0; i < m->numdeltas; ++i)
		{
			const mdx_delta_t *d = &m->deltas[i];
			const float		   w = morph_weights[d->morph];
			if (d->surface != (uint32_t)surface || w == 0.0f) continue;
			for (uint32_t k = 0; k < d->count; ++k)
			{
				const uint32_t v = d->vertices[k];
				for (int c = 0; c < 3; ++c)
				{
					positions[v * 3 + c] += w * d->positions[k * 3 + c];
					normals[v * 3 + c] += w * d->normals[k * 3 + c];
				}
			}
		}
	for (uint32_t v = 0; v < s->numverts; ++v)
	{
		float *n = normals + v * 3;
		float  length = sqrtf (n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
		if (length > 1e-12f)
			for (int c = 0; c < 3; ++c)
				n[c] /= length;
		else
			memcpy (n, s->normals + v * 3, sizeof (float) * 3);
	}
}
