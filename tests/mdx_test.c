/* Quiver MDX: models read, checked and morphed, and broken files refused. No engine.
 * Given a path, it also reads that file and says what is in it. */
#undef NDEBUG
#include "mdx.h"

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
	/* each string once, after a first empty one */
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

/* The bytes of a file: header, the string table, then the chunks in body. */
static buffer_t finish (writer_t *w, const buffer_t *body, uint32_t version)
{
	buffer_t out = {0};
	bytes (&out, MDX_MAGIC, 4);
	u32 (&out, version);
	u32 (&out, (uint32_t)w->chunks + 1);
	u32 (&out, 0);
	bytes (&out, "STRS", 4);
	u32 (&out, (uint32_t)w->strings.size);
	bytes (&out, w->strings.data, w->strings.size);
	static const unsigned char zero[4];
	bytes (&out, zero, (4 - (w->strings.size & 3)) & 3);
	bytes (&out, body->data, body->size);
	return out;
}

typedef struct
{
	int	  joint_parent;	 /* of the second joint */
	int	  bad_index;	 /* a triangle on a vertex that is not there */
	float weight;		 /* the first vertex's weight */
	int	  morph_reorder; /* morph vertices out of order */
	int	  unknown_chunk;
	float nan;
} variant_t;

/* A bar of three vertices on two joints, with two morphs and a viseme. */
static buffer_t model (variant_t v, uint32_t version)
{
	writer_t w = {0};
	buffer_t body = {0}, p = {0};

	u32 (&p, 2);
	u32 (&p, str (&w, "root"));
	u32 (&p, (uint32_t)-1);
	f32 (&p, 0), f32 (&p, 0), f32 (&p, 0);
	f32 (&p, 0), f32 (&p, 0), f32 (&p, 0), f32 (&p, -1);
	u32 (&p, str (&w, "jaw"));
	u32 (&p, (uint32_t)v.joint_parent);
	f32 (&p, 0), f32 (&p, 0), f32 (&p, 10);
	f32 (&p, 0), f32 (&p, 0), f32 (&p, 0), f32 (&p, -1);
	chunk (&w, "JNTS", &p);

	if (v.unknown_chunk)
	{
		buffer_t later = {0};
		u32 (&later, 12345);
		bytes (&later, "abc", 3); /* an odd length, padded */
		chunk (&w, "ANIM", &later);
		free (later.data);
	}

	p.size = 0;
	u32 (&p, str (&w, "Body:Skin"));
	u32 (&p, str (&w, "progs/people/test_00"));
	u32 (&p, 3), u32 (&p, 1), u32 (&p, 4), u32 (&p, 0);
	const float pos[9] = {0, 0, 0, 0, 0, 10, 0, 5, 10};
	for (int i = 0; i < 9; ++i)
		f32 (&p, i == 4 ? v.nan : pos[i]);
	for (int i = 0; i < 3; ++i)
		f32 (&p, 1), f32 (&p, 0), f32 (&p, 0);
	for (int i = 0; i < 6; ++i)
		f32 (&p, (float)i / 6);
	for (int i = 0; i < 3; ++i)
		u16 (&p, i ? 1 : 0), u16 (&p, 0), u16 (&p, 0), u16 (&p, 0);
	for (int i = 0; i < 3; ++i)
		f32 (&p, i ? 1.0f : v.weight), f32 (&p, 0), f32 (&p, 0), f32 (&p, 0);
	u32 (&p, 0), u32 (&p, 1), u32 (&p, v.bad_index ? 3 : 2);
	chunk (&w, "SURF", &p);

	p.size = 0; /* jawOpen: the two upper vertices down by 4, their normals tipped */
	u32 (&p, str (&w, "jawOpen")), u32 (&p, 0), u32 (&p, 2);
	u32 (&p, v.morph_reorder ? 2 : 1), u32 (&p, v.morph_reorder ? 1 : 2);
	f32 (&p, 0), f32 (&p, 0), f32 (&p, -4), f32 (&p, 0), f32 (&p, 0), f32 (&p, -4);
	f32 (&p, -1), f32 (&p, 0), f32 (&p, 1), f32 (&p, -1), f32 (&p, 0), f32 (&p, 1);
	chunk (&w, "MRPH", &p);

	p.size = 0; /* mouthSmileLeft: the last vertex sideways */
	u32 (&p, str (&w, "mouthSmileLeft")), u32 (&p, 0), u32 (&p, 1), u32 (&p, 2);
	f32 (&p, 0), f32 (&p, 2), f32 (&p, 0);
	f32 (&p, 0), f32 (&p, 0), f32 (&p, 0);
	chunk (&w, "MRPH", &p);

	p.size = 0;
	u32 (&p, 2);
	u32 (&p, str (&w, "V_AI")), u32 (&p, 2);
	u32 (&p, str (&w, "jawOpen")), f32 (&p, 0.5f);
	u32 (&p, str (&w, "mouthSmileLeft")), f32 (&p, 0.25f);
	u32 (&p, str (&w, "V_rest")), u32 (&p, 0);
	chunk (&w, "VISM", &p);

	bytes (&body, w.file.data, w.file.size);
	buffer_t out = finish (&w, &body, version);
	free (body.data);
	free (p.data);
	free (w.file.data);
	free (w.strings.data);
	return out;
}

static const variant_t good = {0, 0, 1.0f, 0, 0, 0.0f};

static void refused (variant_t v, uint32_t version, const char *why)
{
	buffer_t b = model (v, version);
	char	 error[256];
	assert (!MDX_Read (b.data, b.size, error, sizeof (error)));
	assert (error[0]);
	if (!strstr (error, why))
	{
		fprintf (stderr, "expected \"%s\" in \"%s\"\n", why, error);
		assert (0);
	}
	free (b.data);
}

static int near (float a, float b) { return fabsf (a - b) < 1e-5f; }

static void test_reads_a_model (void)
{
	buffer_t	 b = model (good, MDX_VERSION);
	char		 error[256];
	mdx_model_t *m = MDX_Read (b.data, b.size, error, sizeof (error));
	if (!m) fprintf (stderr, "%s\n", error);
	assert (m);
	assert (m->numjoints == 2 && !strcmp (m->joints[1].name, "jaw") && m->joints[1].parent == 0);
	assert (near (m->joints[1].position[2], 10) && near (m->joints[1].rotation[3], -1));
	assert (m->numsurfaces == 1);
	const mdx_surface_t *s = &m->surfaces[0];
	assert (!strcmp (s->shader, "progs/people/test_00") && !strcmp (s->name, "Body:Skin"));
	assert (s->numverts == 3 && s->numtris == 1 && s->influences == 4 && !s->tangents);
	assert (s->joints[4] == 1 && near (s->weights[4], 1));
	/* the triangle as the file has it, and turned round for the engine, which draws the ones that go clockwise */
	assert (s->indexes[0] == 0 && s->indexes[1] == 1 && s->indexes[2] == 2);
	uint16_t drawn[3];
	MDX_ClockwiseIndexes (s, drawn);
	assert (drawn[0] == 0 && drawn[1] == 2 && drawn[2] == 1);
	assert (m->nummorphs == 2 && MDX_FindMorph (m, "jawOpen") == 0 && MDX_FindMorph (m, "mouthSmileLeft") == 1);
	assert (MDX_FindMorph (m, "nothing") == -1);
	assert (m->numvisemes == 2 && MDX_FindViseme (m, "V_rest") == 1 && m->visemes[1].numterms == 0);

	/* the visemes are mixes of the morphs */
	float weights[2] = {0, 0};
	MDX_AddViseme (m, MDX_FindViseme (m, "V_AI"), 1.0f, weights);
	assert (near (weights[0], 0.5f) && near (weights[1], 0.25f));
	MDX_AddViseme (m, MDX_FindViseme (m, "V_AI"), 1.0f, weights);
	assert (near (weights[0], 1.0f) && near (weights[1], 0.5f));

	/* and the morphs move the surface */
	float pos[9], nrm[9];
	MDX_MorphSurface (m, 0, NULL, pos, nrm);
	assert (near (pos[5], 10) && near (nrm[0], 1));
	const float half[2] = {0.5f, 1.0f};
	MDX_MorphSurface (m, 0, half, pos, nrm);
	assert (near (pos[2], 0) && near (pos[5], 8) && near (pos[8], 8)); /* down by half of 4 */
	assert (near (pos[7], 7));										   /* across by 2 */
	assert (near (nrm[3], 0.5f / sqrtf (0.5f)) && near (nrm[5], 0.5f / sqrtf (0.5f))); /* (0.5, 0, 0.5) made unit */
	assert (near (nrm[0], 1) && near (nrm[2], 0)); /* the vertex it does not move */
	MDX_Free (m);
	free (b.data);
}

static void test_passes_over_what_it_does_not_know (void)
{
	variant_t v = good;
	v.unknown_chunk = 1;
	buffer_t	 b = model (v, MDX_VERSION);
	mdx_model_t *m = MDX_Read (b.data, b.size, NULL, 0);
	assert (m && m->numsurfaces == 1 && m->nummorphs == 2);
	MDX_Free (m);
	free (b.data);
}

static void test_refuses_broken_files (void)
{
	variant_t v;
	refused (good, 2, "version 2");
	v = good, v.joint_parent = 1;
	refused (v, MDX_VERSION, "parent");
	v = good, v.bad_index = 1;
	refused (v, MDX_VERSION, "triangle");
	v = good, v.weight = 0.5f;
	refused (v, MDX_VERSION, "add up");
	v = good, v.morph_reorder = 1;
	refused (v, MDX_VERSION, "rising");
	v = good, v.nan = NAN;
	refused (v, MDX_VERSION, "not numbers");
	char error[64];
	assert (!MDX_Read ("MD5Version 10", 13, error, sizeof (error)) && strstr (error, "not an MDX"));

	/* every file cut short is refused, and nothing reads past what it was given */
	buffer_t b = model (good, MDX_VERSION);
	for (size_t size = 0; size < b.size; ++size)
	{
		unsigned char *cut = malloc (size ? size : 1);
		memcpy (cut, b.data, size);
		mdx_model_t *m = MDX_Read (cut, size, NULL, 0);
		assert (!m);
		free (cut);
	}
	/* and every byte changed either reads or is refused, without a crash */
	for (size_t at = 0; at < b.size; ++at)
		for (int bit = 0; bit < 8; bit += 3)
		{
			b.data[at] ^= (unsigned char)(1 << bit);
			MDX_Free (MDX_Read (b.data, b.size, NULL, 0));
			b.data[at] ^= (unsigned char)(1 << bit);
		}
	free (b.data);
}

static int describe (const char *path)
{
	FILE *f = fopen (path, "rb");
	if (!f)
	{
		fprintf (stderr, "%s: cannot open\n", path);
		return 1;
	}
	fseek (f, 0, SEEK_END);
	long size = ftell (f);
	fseek (f, 0, SEEK_SET);
	unsigned char *data = malloc ((size_t)size);
	assert (fread (data, 1, (size_t)size, f) == (size_t)size);
	fclose (f);
	char		 error[256];
	mdx_model_t *m = MDX_Read (data, (size_t)size, error, sizeof (error));
	free (data);
	if (!m)
	{
		fprintf (stderr, "%s: %s\n", path, error);
		return 1;
	}
	int verts = 0;
	for (int i = 0; i < m->numsurfaces; ++i)
		verts += (int)m->surfaces[i].numverts;
	printf ("%s: %d joints, %d surfaces, %d vertices, %d morphs, %d visemes\n", path, m->numjoints, m->numsurfaces, verts, m->nummorphs,
			m->numvisemes);
	/* Which way its triangles go round, by its own normals: counter-clockwise is what the format has, and what
	 * MDX_ClockwiseIndexes turns round. A file that says mostly clockwise here would be drawn inside out. */
	for (int i = 0; i < m->numsurfaces; ++i)
	{
		const mdx_surface_t *s = &m->surfaces[i];
		uint32_t			 counter = 0;
		for (uint32_t t = 0; t < s->numtris; ++t)
		{
			const uint32_t *v = s->indexes + t * 3;
			const float	   *a = s->positions + v[0] * 3, *b = s->positions + v[1] * 3, *c = s->positions + v[2] * 3;
			const float		e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
			const float		face[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
			float			with = 0;
			for (int k = 0; k < 3; ++k)
				for (int axis = 0; axis < 3; ++axis)
					with += face[axis] * s->normals[v[k] * 3 + axis];
			counter += with > 0;
		}
		printf ("  surface %d %s: %u of %u triangles counter-clockwise by their normals\n", i, s->shader, counter, s->numtris);
	}
	/* Every viseme at full weight moves the first surface by something, and nothing becomes not a number */
	float *weights = calloc ((size_t)m->nummorphs + 1, sizeof (float));
	float *pos = malloc (sizeof (float) * 3 * m->surfaces[0].numverts), *nrm = malloc (sizeof (float) * 3 * m->surfaces[0].numverts);
	for (int v = 0; v < m->numvisemes; ++v)
	{
		memset (weights, 0, sizeof (float) * (size_t)m->nummorphs);
		MDX_AddViseme (m, v, 1.0f, weights);
		MDX_MorphSurface (m, 0, weights, pos, nrm);
		float most = 0;
		for (uint32_t i = 0; i < m->surfaces[0].numverts * 3; ++i)
		{
			assert (isfinite (pos[i]) && isfinite (nrm[i]));
			most = fmaxf (most, fabsf (pos[i] - m->surfaces[0].positions[i]));
		}
		printf ("  %-16s %d terms, moves a vertex up to %.3f units\n", m->visemes[v].name, m->visemes[v].numterms, (double)most);
	}
	free (weights), free (pos), free (nrm);
	MDX_Free (m);
	return 0;
}

int main (int argc, char **argv)
{
	test_reads_a_model ();
	test_passes_over_what_it_does_not_know ();
	test_refuses_broken_files ();
	for (int i = 1; i < argc; ++i)
		if (describe (argv[i])) return 1;
	printf ("mdx_test: all passed\n");
	return 0;
}
