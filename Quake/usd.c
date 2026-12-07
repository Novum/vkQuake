/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "usd.h"
#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------------ */
/* Growing text                                                             */

typedef struct
{
	char  *data;
	size_t length, capacity;
	bool   failed;
} text_t;

static void text_add (text_t *t, const char *s, size_t n)
{
	if (!t || t->failed) return;
	if (t->length + n + 1 > t->capacity)
	{
		size_t capacity = t->capacity ? t->capacity : 32;
		while (capacity < t->length + n + 1) capacity *= 2;
		char *grown = realloc (t->data, capacity);
		if (!grown) { t->failed = true; return; }
		t->data = grown; t->capacity = capacity;
	}
	memcpy (t->data + t->length, s, n);
	t->length += n;
	t->data[t->length] = 0;
}
static void text_addz (text_t *t, const char *s) { text_add (t, s, strlen (s)); }
static void text_number (text_t *t, double value)
{
	char number[40];
	snprintf (number, sizeof (number), "%.9g", value);
	text_addz (t, number);
}
/* A single-precision number at the fewest digits that read back as it. */
static void text_float (text_t *t, float value)
{
	char number[40];
	for (int digits = 6; digits <= 9; ++digits)
	{
		snprintf (number, sizeof (number), "%.*g", digits, value);
		if ((float)strtod (number, NULL) == value) break;
	}
	text_addz (t, number);
}
/* The text, which the caller frees; NULL when memory ran out. */
static char *text_take (text_t *t)
{
	char *out = t->failed ? NULL : t->data ? t->data : calloc (1, 1);
	if (t->failed) free (t->data);
	memset (t, 0, sizeof (*t));
	return out;
}

static char *copy_range (const char *s, size_t n)
{
	char *out = malloc (n + 1);
	if (!out) return NULL;
	memcpy (out, s, n);
	out[n] = 0;
	return out;
}

/* ------------------------------------------------------------------------ */
/* The stage                                                                */

static bool stage_prim (usd_stage_t *stage, const char *path, const char *type, size_t type_length)
{
	if (!(stage->prim_count & (stage->prim_count + 1)) || !stage->prims)
	{
		/* Grow at counts of 2^n - 1, so the array doubles. */
		const size_t capacity = stage->prim_count ? (stage->prim_count + 1) * 2 : 16;
		usd_prim_t *grown = realloc (stage->prims, capacity * sizeof (*grown));
		if (!grown) return false;
		stage->prims = grown;
	}
	usd_prim_t *prim = &stage->prims[stage->prim_count];
	prim->path = copy_range (path, strlen (path));
	prim->type = copy_range (type ? type : "", type ? type_length : 0);
	if (!prim->path || !prim->type) { free (prim->path); free (prim->type); return false; }
	++stage->prim_count;
	return true;
}

/* The property of that prim and name, added when it is new. Text declares an
 * attribute's value and its connection in separate lines; the binary format
 * keeps them together. Properties of one prim are read together, so the
 * search stops at another prim's. */
static usd_property_t *stage_property (usd_stage_t *stage, const char *prim, const char *name, size_t name_length)
{
	for (size_t i = stage->property_count; i-- > 0;)
	{
		usd_property_t *p = &stage->properties[i];
		if (strcmp (p->prim, prim)) break;
		if (strlen (p->name) == name_length && !memcmp (p->name, name, name_length)) return p;
	}
	if (!(stage->property_count & (stage->property_count + 1)) || !stage->properties)
	{
		const size_t capacity = stage->property_count ? (stage->property_count + 1) * 2 : 32;
		usd_property_t *grown = realloc (stage->properties, capacity * sizeof (*grown));
		if (!grown) return NULL;
		stage->properties = grown;
	}
	usd_property_t *p = &stage->properties[stage->property_count];
	memset (p, 0, sizeof (*p));
	p->prim = copy_range (prim, strlen (prim));
	p->name = copy_range (name, name_length);
	if (!p->prim || !p->name) { free (p->prim); free (p->name); return NULL; }
	++stage->property_count;
	return p;
}

void USD_Free (usd_stage_t *stage)
{
	if (!stage) return;
	for (size_t i = 0; i < stage->prim_count; ++i) { free (stage->prims[i].path); free (stage->prims[i].type); }
	for (size_t i = 0; i < stage->property_count; ++i)
	{
		usd_property_t *p = &stage->properties[i];
		free (p->prim); free (p->name); free (p->value); free (p->target);
	}
	free (stage->prims); free (stage->properties); free (stage->default_prim);
	memset (stage, 0, sizeof (*stage));
}

const usd_prim_t *USD_FindPrim (const usd_stage_t *stage, const char *path)
{
	const usd_prim_t *found = NULL;
	for (size_t i = 0; stage && path && i < stage->prim_count; ++i)
		if (!strcmp (stage->prims[i].path, path))
		{
			if (stage->prims[i].type[0]) return &stage->prims[i];
			if (!found) found = &stage->prims[i];
		}
	return found;
}

const usd_property_t *USD_FindProperty (const usd_stage_t *stage, const char *prim, const char *name)
{
	for (size_t i = 0; stage && prim && name && i < stage->property_count; ++i)
		if (!strcmp (stage->properties[i].prim, prim) && !strcmp (stage->properties[i].name, name)) return &stage->properties[i];
	return NULL;
}

static void set_error (char *error, size_t error_size, const char *text)
{
	if (error && error_size) snprintf (error, error_size, "%s", text);
}

/* ------------------------------------------------------------------------ */
/* Text layers (.usda)                                                      */

typedef struct
{
	const char *at, *end;
	int			line;
	bool		failed;
	char	   *error;
	size_t		error_size;
} usda_t;

static void usda_fail (usda_t *r, const char *what)
{
	if (r->failed) return;
	r->failed = true;
	if (r->error && r->error_size) snprintf (r->error, r->error_size, "line %d: %s", r->line, what);
}

static void usda_space (usda_t *r)
{
	while (r->at < r->end)
	{
		const char c = *r->at;
		if (c == '\n') { ++r->line; ++r->at; }
		else if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') ++r->at;
		else if (c == '#') { while (r->at < r->end && *r->at != '\n') ++r->at; }
		else break;
	}
}
static bool usda_peek (usda_t *r, char c)
{
	usda_space (r);
	return r->at < r->end && *r->at == c;
}
static bool usda_take (usda_t *r, char c)
{
	if (!usda_peek (r, c)) return false;
	++r->at;
	return true;
}

static bool name_char (char c, bool first)
{
	return isalpha ((unsigned char)c) || c == '_' || (!first && (isdigit ((unsigned char)c) || c == ':'));
}
/* A name, namespaced ones included ("inputs:file"); 0 when there is none. */
static size_t usda_word (usda_t *r, const char **word)
{
	usda_space (r);
	const char *start = r->at;
	if (r->at >= r->end || !name_char (*r->at, true)) return 0;
	++r->at;
	while (r->at < r->end && name_char (*r->at, false)) ++r->at;
	*word = start;
	return (size_t)(r->at - start);
}
static bool word_is (const char *word, size_t length, const char *wanted)
{
	return strlen (wanted) == length && !memcmp (word, wanted, length);
}

/* A quoted string, "..." or '...' or either tripled; its text goes to out. */
static bool usda_string (usda_t *r, text_t *out)
{
	usda_space (r);
	if (r->at >= r->end || (*r->at != '"' && *r->at != '\'')) return false;
	const char quote = *r->at;
	const bool triple = r->end - r->at >= 3 && r->at[1] == quote && r->at[2] == quote;
	r->at += triple ? 3 : 1;
	while (r->at < r->end)
	{
		const char c = *r->at;
		if (triple ? r->end - r->at >= 3 && c == quote && r->at[1] == quote && r->at[2] == quote : c == quote)
		{
			r->at += triple ? 3 : 1;
			return true;
		}
		if (c == '\n')
		{
			if (!triple) break;
			++r->line;
		}
		if (c == '\\' && r->end - r->at >= 2)
		{
			const char e = r->at[1];
			const char o = e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e;
			text_add (out, &o, 1);
			r->at += 2;
			continue;
		}
		text_add (out, &c, 1);
		++r->at;
	}
	usda_fail (r, "a string is not closed");
	return false;
}

/* An asset path, @path@ or @@@path@@@; its text goes to out. */
static bool usda_asset (usda_t *r, text_t *out)
{
	const bool triple = r->end - r->at >= 3 && r->at[1] == '@' && r->at[2] == '@';
	r->at += triple ? 3 : 1;
	const char *start = r->at;
	while (r->at < r->end && *r->at != '\n')
	{
		if (triple ? r->end - r->at >= 3 && !memcmp (r->at, "@@@", 3) : *r->at == '@')
		{
			text_add (out, start, (size_t)(r->at - start));
			r->at += triple ? 3 : 1;
			return true;
		}
		++r->at;
	}
	usda_fail (r, "an asset path is not closed");
	return false;
}

/* A path, <...>; its text goes to out. */
static bool usda_path (usda_t *r, text_t *out)
{
	const char *start = ++r->at;
	while (r->at < r->end && *r->at != '>' && *r->at != '\n') ++r->at;
	if (r->at >= r->end || *r->at != '>') { usda_fail (r, "a path is not closed"); return false; }
	text_add (out, start, (size_t)(r->at - start));
	++r->at;
	return true;
}

/* From an opening bracket to its partner, over strings, asset paths and comments. */
static bool usda_skip (usda_t *r)
{
	int depth = 0;
	while (r->at < r->end)
	{
		const char c = *r->at;
		if (c == '"' || c == '\'') { if (!usda_string (r, NULL)) return false; continue; }
		if (c == '@') { if (!usda_asset (r, NULL)) return false; continue; }
		if (c == '#') { while (r->at < r->end && *r->at != '\n') ++r->at; continue; }
		if (c == '\n') ++r->line;
		++r->at;
		if (c == '(' || c == '[' || c == '{') ++depth;
		else if ((c == ')' || c == ']' || c == '}') && --depth <= 0) return true;
	}
	usda_fail (r, "a bracket is not closed");
	return false;
}

/* One value. Numbers and bare words are copied; tuples and arrays become their
 * elements separated by ", "; dictionaries and time samples are skipped. */
static bool usda_value (usda_t *r, text_t *out, bool *asset, int depth)
{
	usda_space (r);
	if (r->at >= r->end || depth > 32) { usda_fail (r, "expected a value"); return false; }
	const char c = *r->at;
	if (c == '"' || c == '\'') return usda_string (r, out);
	if (c == '@')
	{
		if (asset) *asset = true;
		if (!usda_asset (r, out)) return false;
		/* A reference's prim path follows its asset path. */
		if (r->at < r->end && *r->at == '<') return usda_path (r, NULL);
		return true;
	}
	if (c == '<') return usda_path (r, out);
	if (c == '{') return usda_skip (r);
	if (c == '(' || c == '[')
	{
		const char close = c == '(' ? ')' : ']';
		++r->at;
		bool first = true;
		while (!usda_take (r, close))
		{
			if (!first && !usda_take (r, ',')) { usda_fail (r, "expected a comma"); return false; }
			if (usda_take (r, close)) break;
			if (!first) text_addz (out, ", ");
			if (!usda_value (r, out, asset, depth + 1)) return false;
			first = false;
		}
		return true;
	}
	const char *start = r->at;
	while (r->at < r->end && (isalnum ((unsigned char)*r->at) || strchr ("+-._:", *r->at))) ++r->at;
	if (r->at == start) { usda_fail (r, "expected a value"); return false; }
	text_add (out, start, (size_t)(r->at - start));
	return true;
}

/* Metadata in parentheses. Only the layer's defaultPrim is kept. */
static bool usda_metadata (usda_t *r, usd_stage_t *stage)
{
	int depth = 0;
	while (r->at < r->end)
	{
		const char c = *r->at;
		if (c == '"' || c == '\'') { if (!usda_string (r, NULL)) return false; continue; }
		if (c == '@') { if (!usda_asset (r, NULL)) return false; continue; }
		if (c == '#') { while (r->at < r->end && *r->at != '\n') ++r->at; continue; }
		if (depth == 1 && stage && name_char (c, true))
		{
			const char *word;
			const size_t length = usda_word (r, &word);
			if (word_is (word, length, "defaultPrim") && usda_take (r, '='))
			{
				text_t value = {0};
				if (!usda_string (r, &value)) { free (value.data); usda_fail (r, "defaultPrim is not a string"); return false; }
				free (stage->default_prim);
				stage->default_prim = text_take (&value);
				if (!stage->default_prim) { usda_fail (r, "out of memory"); return false; }
			}
			continue;
		}
		if (c == '\n') ++r->line;
		++r->at;
		if (c == '(' || c == '[' || c == '{') ++depth;
		else if ((c == ')' || c == ']' || c == '}') && --depth <= 0) return true;
	}
	usda_fail (r, "metadata is not closed");
	return false;
}

/* What a connection or relationship names: a path, a list of them, or None.
 * The first path goes to out. */
static bool usda_targets (usda_t *r, text_t *out)
{
	usda_space (r);
	if (r->at < r->end && *r->at == '<') return usda_path (r, out);
	if (r->at < r->end && *r->at == '[')
	{
		++r->at;
		bool first = true;
		while (!usda_take (r, ']'))
		{
			if (!first && !usda_take (r, ',')) { usda_fail (r, "expected a comma"); return false; }
			if (usda_take (r, ']')) break;
			if (!usda_peek (r, '<')) { usda_fail (r, "expected a path"); return false; }
			if (!usda_path (r, first ? out : NULL)) return false;
			first = false;
		}
		return true;
	}
	return usda_value (r, NULL, NULL, 0);
}

static bool usda_property (usda_t *r, usd_stage_t *stage, const char *prim, const char *word, size_t length)
{
	static const char *const qualifiers[] = {"custom", "uniform", "varying", "config", "prepend", "append", "delete", "add"};
	for (bool again = true; again;)
	{
		again = false;
		for (size_t i = 0; i < sizeof (qualifiers) / sizeof (qualifiers[0]) && !again; ++i)
			if (word_is (word, length, qualifiers[i]))
			{
				if (!(length = usda_word (r, &word))) { usda_fail (r, "expected a property"); return false; }
				again = true;
			}
	}
	const bool relationship = word_is (word, length, "rel");
	bool array = false;
	if (!relationship && r->at < r->end && *r->at == '[')
	{
		++r->at;
		if (!usda_take (r, ']')) { usda_fail (r, "expected []"); return false; }
		array = true;
	}
	const char *name;
	const size_t name_length = usda_word (r, &name);
	if (!name_length) { usda_fail (r, "expected a property name"); return false; }
	enum { PLAIN, CONNECT, OTHER } kind = PLAIN;
	if (r->at < r->end && *r->at == '.')
	{
		++r->at;
		const char *suffix;
		const size_t suffix_length = usda_word (r, &suffix);
		kind = word_is (suffix, suffix_length, "connect") ? CONNECT : OTHER;
	}
	text_t value = {0};
	bool asset = false, has_value = false;
	if (usda_take (r, '='))
	{
		bool ok;
		if (kind == CONNECT || relationship) ok = usda_targets (r, kind == CONNECT ? &value : NULL);
		/* Arrays (mesh points and the like) are not wanted: read them without keeping them. */
		else ok = usda_value (r, kind == PLAIN && !array ? &value : NULL, &asset, 0);
		if (!ok) { free (value.data); return false; }
		has_value = true;
	}
	if (usda_peek (r, '(') && !usda_metadata (r, NULL)) { free (value.data); return false; }
	if (relationship || kind == OTHER) { free (value.data); return true; }
	usd_property_t *p = stage_property (stage, prim, name, name_length);
	if (!p) { free (value.data); usda_fail (r, "out of memory"); return false; }
	if (kind == CONNECT)
	{
		if (has_value && value.length && !p->target) p->target = text_take (&value);
	}
	else if (has_value && !array)
	{
		free (p->value);
		p->value = text_take (&value);
		p->asset = asset;
	}
	free (value.data);
	if (value.failed) { usda_fail (r, "out of memory"); return false; }
	return true;
}

static bool usda_prim (usda_t *r, usd_stage_t *stage, const char *parent, int depth);

static bool usda_body (usda_t *r, usd_stage_t *stage, const char *prim, int depth)
{
	while (!usda_take (r, '}'))
	{
		if (r->failed) return false;
		if (r->at >= r->end) { usda_fail (r, "a prim is not closed"); return false; }
		const char *word;
		const size_t length = usda_word (r, &word);
		if (!length) { usda_fail (r, "unexpected text in a prim"); return false; }
		if (word_is (word, length, "def") || word_is (word, length, "over") || word_is (word, length, "class"))
		{
			if (!usda_prim (r, stage, prim, depth + 1)) return false;
		}
		else if (word_is (word, length, "variantSet"))
		{
			/* variantSet "name" = { "variant" { ... } }: not followed. */
			if (!usda_string (r, NULL) || !usda_take (r, '=') || !usda_peek (r, '{') || !usda_skip (r))
			{ usda_fail (r, "a variant set is not understood"); return false; }
		}
		else if (word_is (word, length, "reorder") && (usda_word (r, &word), usda_peek (r, '=')))
		{
			/* reorder nameChildren = [...] */
			++r->at;
			if (!usda_value (r, NULL, NULL, 0)) return false;
		}
		else if (!usda_property (r, stage, prim, word, length)) return false;
	}
	return !r->failed;
}

static bool usda_prim (usda_t *r, usd_stage_t *stage, const char *parent, int depth)
{
	if (depth > 64) { usda_fail (r, "prims nest too deep"); return false; }
	const char *type = NULL;
	size_t type_length = 0;
	usda_space (r);
	if (r->at < r->end && name_char (*r->at, true)) type_length = usda_word (r, &type);
	text_t name = {0};
	if (!usda_string (r, &name)) { free (name.data); usda_fail (r, "expected a prim name"); return false; }
	text_t path = {0};
	text_addz (&path, parent);
	text_addz (&path, "/");
	text_add (&path, name.data ? name.data : "", name.length);
	free (name.data);
	if (path.failed || !stage_prim (stage, path.data, type, type_length))
	{ free (path.data); usda_fail (r, "out of memory"); return false; }
	bool ok = (!usda_peek (r, '(') || usda_metadata (r, NULL)) && usda_take (r, '{');
	if (!ok) usda_fail (r, "expected { after a prim");
	else ok = usda_body (r, stage, path.data, depth);
	free (path.data);
	return ok;
}

static bool usda_read (const char *text, size_t length, usd_stage_t *stage, char *error, size_t error_size)
{
	usda_t r = {text, text + length, 1, false, error, error_size};
	/* The "#usda 1.0" line reads as a comment. */
	usda_space (&r);
	if (usda_peek (&r, '(') && !usda_metadata (&r, stage)) return false;
	while (!r.failed)
	{
		usda_space (&r);
		if (r.at >= r.end) break;
		const char *word;
		const size_t n = usda_word (&r, &word);
		if (!(word_is (word, n, "def") || word_is (word, n, "over") || word_is (word, n, "class")))
		{ usda_fail (&r, "expected a prim"); break; }
		if (!usda_prim (&r, stage, "", 0)) break;
	}
	return !r.failed;
}

/* ------------------------------------------------------------------------ */
/* Binary layers (.usdc, the crate format)                                  */

static uint16_t read16 (const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t read32 (const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t read64 (const uint8_t *p) { return read32 (p) | (uint64_t)read32 (p + 4) << 32; }

typedef struct
{
	const uint8_t *at, *end;
} cursor_t;

static bool take64 (cursor_t *c, uint64_t *value)
{
	if (c->end - c->at < 8) return false;
	*value = read64 (c->at);
	c->at += 8;
	return true;
}

/* An LZ4 block. */
static bool lz4_block (const uint8_t *in, size_t in_length, uint8_t *out, size_t out_capacity, size_t *out_length)
{
	size_t i = 0, o = 0;
	while (i < in_length)
	{
		const uint8_t token = in[i++];
		size_t literals = token >> 4;
		if (literals == 15)
			for (uint8_t more = 255; more == 255;)
			{
				if (i >= in_length) return false;
				more = in[i++];
				literals += more;
			}
		if (literals > in_length - i || literals > out_capacity - o) return false;
		memcpy (out + o, in + i, literals);
		i += literals; o += literals;
		if (i >= in_length) break; /* the last sequence has no match */
		if (in_length - i < 2) return false;
		const size_t offset = read16 (in + i);
		i += 2;
		if (!offset || offset > o) return false;
		size_t match = token & 15;
		if (match == 15)
			for (uint8_t more = 255; more == 255;)
			{
				if (i >= in_length) return false;
				more = in[i++];
				match += more;
			}
		match += 4;
		if (match > out_capacity - o) return false;
		for (size_t k = 0; k < match; ++k, ++o) out[o] = out[o - offset];
	}
	*out_length = o;
	return true;
}

/* TfFastCompression: a chunk count (0 for one chunk without a size), then LZ4 blocks. */
static bool fast_decompress (const uint8_t *in, size_t in_length, uint8_t *out, size_t out_capacity, size_t *out_length)
{
	if (!in_length) return false;
	const int chunks = (int8_t)in[0];
	++in; --in_length;
	if (chunks < 0) return false;
	if (!chunks) return lz4_block (in, in_length, out, out_capacity, out_length);
	size_t total = 0;
	for (int i = 0; i < chunks; ++i)
	{
		if (in_length < 4) return false;
		const uint32_t size = read32 (in);
		in += 4; in_length -= 4;
		size_t got;
		if (size > in_length || !lz4_block (in, size, out + total, out_capacity - total, &got)) return false;
		in += size; in_length -= size; total += got;
	}
	*out_length = total;
	return true;
}

/* Usd_IntegerCompression: the most common difference, two bits per value
 * saying whether its difference is that one or an 8, 16 or 32 bit number
 * that follows, then those numbers. The values are running sums. */
static bool decode_ints (const uint8_t *in, size_t length, size_t count, uint32_t *out)
{
	const size_t codes = (count * 2 + 7) / 8;
	if (length < 4 || length - 4 < codes) return false;
	const uint32_t common = read32 (in);
	const uint8_t *code = in + 4, *value = code + codes, *end = in + length;
	uint32_t sum = 0;
	for (size_t i = 0; i < count; ++i)
	{
		switch ((code[i / 4] >> (2 * (i % 4))) & 3)
		{
		case 0: sum += common; break;
		case 1:
			if (end - value < 1) return false;
			sum += (uint32_t)(int32_t)(int8_t)value[0]; value += 1;
			break;
		case 2:
			if (end - value < 2) return false;
			sum += (uint32_t)(int32_t)(int16_t)read16 (value); value += 2;
			break;
		default:
			if (end - value < 4) return false;
			sum += read32 (value); value += 4;
			break;
		}
		out[i] = sum;
	}
	return true;
}

#define CRATE_MAX_COUNT (1u << 26)

typedef struct
{
	const uint8_t *data;
	size_t		   length;
	unsigned	   major, minor, patch;
	char		  *token_text;
	char		 **tokens;
	size_t		   token_count;
	uint32_t	  *strings;
	size_t		   string_count;
	uint32_t	  *field_tokens;
	uint64_t	  *field_reps;
	size_t		   field_count;
	uint32_t	  *field_sets;
	size_t		   field_set_count;
	char		 **paths;
	size_t		   path_count;
	uint32_t	  *spec_paths, *spec_field_sets, *spec_types;
	size_t		   spec_count;
	struct { char name[17]; uint64_t start, size; } sections[16];
	size_t section_count;
} crate_t;

static void crate_free (crate_t *k)
{
	free (k->token_text); free (k->tokens); free (k->strings);
	free (k->field_tokens); free (k->field_reps); free (k->field_sets);
	for (size_t i = 0; k->paths && i < k->path_count; ++i) free (k->paths[i]);
	free (k->paths);
	free (k->spec_paths); free (k->spec_field_sets); free (k->spec_types);
}

static bool crate_section (const crate_t *k, const char *name, cursor_t *c)
{
	for (size_t i = 0; i < k->section_count; ++i)
		if (!strcmp (k->sections[i].name, name))
		{
			if (k->sections[i].start > k->length || k->sections[i].size > k->length - k->sections[i].start) return false;
			c->at = k->data + k->sections[i].start;
			c->end = c->at + k->sections[i].size;
			return true;
		}
	return false;
}

/* A count followed by compressed integers. */
static bool crate_ints (cursor_t *c, size_t count, uint32_t *out)
{
	uint64_t size;
	if (!take64 (c, &size) || size > (uint64_t)(c->end - c->at)) return false;
	const uint8_t *in = c->at;
	c->at += size;
	if (!count) return true;
	const size_t capacity = 4 + (count * 2 + 7) / 8 + count * 4;
	uint8_t *work = malloc (capacity);
	size_t got = 0;
	const bool ok = work && fast_decompress (in, (size_t)size, work, capacity, &got) && decode_ints (work, got, count, out);
	free (work);
	return ok;
}

static uint32_t *crate_array (size_t count)
{
	return malloc ((count ? count : 1) * sizeof (uint32_t));
}

static bool crate_tokens (crate_t *k)
{
	cursor_t c;
	uint64_t count, plain, packed;
	if (!crate_section (k, "TOKENS", &c) || !take64 (&c, &count) || !take64 (&c, &plain) || !take64 (&c, &packed)) return false;
	if (count > CRATE_MAX_COUNT || plain > (uint64_t)CRATE_MAX_COUNT * 16 || packed > (uint64_t)(c.end - c.at) || count > plain) return false;
	k->token_text = malloc ((size_t)plain + 1);
	k->tokens = malloc ((count ? (size_t)count : 1) * sizeof (char *));
	size_t got = 0;
	if (!k->token_text || !k->tokens || !fast_decompress (c.at, (size_t)packed, (uint8_t *)k->token_text, (size_t)plain, &got)) return false;
	k->token_text[got] = 0;
	size_t at = 0;
	for (k->token_count = 0; k->token_count < count; ++k->token_count)
	{
		if (at > got) return false;
		k->tokens[k->token_count] = k->token_text + at;
		at += strlen (k->token_text + at) + 1;
	}
	return true;
}

static bool crate_strings (crate_t *k)
{
	cursor_t c;
	uint64_t count;
	if (!crate_section (k, "STRINGS", &c) || !take64 (&c, &count) || count > (uint64_t)(c.end - c.at) / 4) return false;
	if (!(k->strings = crate_array ((size_t)count))) return false;
	for (size_t i = 0; i < count; ++i) k->strings[i] = read32 (c.at + i * 4);
	k->string_count = (size_t)count;
	return true;
}

static bool crate_fields (crate_t *k)
{
	cursor_t c;
	uint64_t count, packed;
	if (!crate_section (k, "FIELDS", &c) || !take64 (&c, &count) || count > CRATE_MAX_COUNT) return false;
	k->field_tokens = crate_array ((size_t)count);
	k->field_reps = malloc ((count ? (size_t)count : 1) * 8);
	if (!k->field_tokens || !k->field_reps || !crate_ints (&c, (size_t)count, k->field_tokens)) return false;
	if (!take64 (&c, &packed) || packed > (uint64_t)(c.end - c.at)) return false;
	uint8_t *reps = malloc ((count ? (size_t)count : 1) * 8);
	size_t got = 0;
	const bool ok = reps && (!count || (fast_decompress (c.at, (size_t)packed, reps, (size_t)count * 8, &got) && got == count * 8));
	for (size_t i = 0; ok && i < count; ++i) k->field_reps[i] = read64 (reps + i * 8);
	free (reps);
	k->field_count = ok ? (size_t)count : 0;
	return ok;
}

static bool crate_field_sets (crate_t *k)
{
	cursor_t c;
	uint64_t count;
	if (!crate_section (k, "FIELDSETS", &c) || !take64 (&c, &count) || count > CRATE_MAX_COUNT) return false;
	if (!(k->field_sets = crate_array ((size_t)count)) || !crate_ints (&c, (size_t)count, k->field_sets)) return false;
	k->field_set_count = (size_t)count;
	return true;
}

/* Paths are a tree written depth first: each entry's element (a negative
 * token index for a property), and a jump that says whether a child follows
 * (-1: only a child; 0: only a sibling, next; n > 0: a child next and a
 * sibling n entries on). */
static bool crate_paths (crate_t *k)
{
	cursor_t c;
	uint64_t total, count;
	if (!crate_section (k, "PATHS", &c) || !take64 (&c, &total) || !take64 (&c, &count)) return false;
	if (total > CRATE_MAX_COUNT || count > CRATE_MAX_COUNT) return false;
	k->paths = calloc (total ? (size_t)total : 1, sizeof (char *));
	k->path_count = (size_t)total;
	uint32_t *indices = crate_array ((size_t)count), *elements = crate_array ((size_t)count), *jumps = crate_array ((size_t)count);
	/* Entries waiting to be read: an entry and its parent's path index. */
	size_t	 *stack = malloc ((count ? (size_t)count : 1) * 2 * sizeof (size_t)), depth = 0;
	bool	  ok = k->paths && indices && elements && jumps && stack && crate_ints (&c, (size_t)count, indices) &&
			  crate_ints (&c, (size_t)count, elements) && crate_ints (&c, (size_t)count, jumps);
	if (ok && count)
	{
		stack[0] = 0; stack[1] = SIZE_MAX;
		depth = 1;
	}
	while (ok && depth)
	{
		--depth;
		size_t at = stack[depth * 2], parent = stack[depth * 2 + 1];
		for (;;)
		{
			if (at >= count || indices[at] >= total || k->paths[indices[at]]) { ok = false; break; }
			text_t path = {0};
			if (parent == SIZE_MAX) text_addz (&path, "/");
			else
			{
				const int32_t element = (int32_t)elements[at];
				const uint32_t token = element < 0 ? (uint32_t)(-(int64_t)element) : (uint32_t)element;
				if (token >= k->token_count) { ok = false; break; }
				const char *above = k->paths[parent];
				if (element < 0) { text_addz (&path, above); text_addz (&path, "."); }
				else if (strcmp (above, "/")) { text_addz (&path, above); text_addz (&path, "/"); }
				else text_addz (&path, "/");
				text_addz (&path, k->tokens[token]);
			}
			if (!(k->paths[indices[at]] = text_take (&path))) { ok = false; break; }
			const int32_t jump = (int32_t)jumps[at];
			const bool child = jump > 0 || jump == -1, sibling = jump >= 0;
			if (child && sibling)
			{
				if ((size_t)jump > count - at || depth >= count) { ok = false; break; }
				stack[depth * 2] = at + (size_t)jump; stack[depth * 2 + 1] = parent;
				++depth;
			}
			if (child) parent = indices[at];
			if (!child && !sibling) break;
			++at;
		}
	}
	free (indices); free (elements); free (jumps); free (stack);
	return ok;
}

static bool crate_specs (crate_t *k)
{
	cursor_t c;
	uint64_t count;
	if (!crate_section (k, "SPECS", &c) || !take64 (&c, &count) || count > CRATE_MAX_COUNT) return false;
	k->spec_paths = crate_array ((size_t)count);
	k->spec_field_sets = crate_array ((size_t)count);
	k->spec_types = crate_array ((size_t)count);
	if (!k->spec_paths || !k->spec_field_sets || !k->spec_types) return false;
	if (!crate_ints (&c, (size_t)count, k->spec_paths) || !crate_ints (&c, (size_t)count, k->spec_field_sets) ||
		!crate_ints (&c, (size_t)count, k->spec_types)) return false;
	k->spec_count = (size_t)count;
	return true;
}

/* Value representations: an array, inlined and compressed flag, a type and a
 * 48-bit payload that is the value itself (inlined) or its file offset. */
enum
{
	CRATE_BOOL = 1, CRATE_UCHAR, CRATE_INT, CRATE_UINT, CRATE_INT64, CRATE_UINT64, CRATE_HALF, CRATE_FLOAT, CRATE_DOUBLE,
	CRATE_STRING, CRATE_TOKEN, CRATE_ASSET_PATH,
	CRATE_VEC2D = 19, CRATE_VEC4I = 30,
	CRATE_PATH_LIST_OP = 34,
	CRATE_SPECIFIER = 42, CRATE_PERMISSION, CRATE_VARIABILITY,
};
#define REP_ARRAY	   (1ull << 63)
#define REP_INLINED	   (1ull << 62)
#define REP_PAYLOAD(r) ((r) & ((1ull << 48) - 1))
#define REP_TYPE(r)	   ((unsigned)((r) >> 48) & 0xffu)

static float half_to_float (uint16_t h)
{
	const int exponent = (h >> 10) & 31, mantissa = h & 1023;
	float value = exponent == 0 ? ldexpf ((float)mantissa, -24) : exponent == 31 ? (mantissa ? NAN : INFINITY)
		: ldexpf ((float)(mantissa | 1024), exponent - 25);
	return (h & 0x8000) ? -value : value;
}
static float bits_to_float (uint32_t bits)
{
	float value;
	memcpy (&value, &bits, sizeof (value));
	return value;
}
static double bits_to_double (uint64_t bits)
{
	double value;
	memcpy (&value, &bits, sizeof (value));
	return value;
}

/* The bytes at a value's offset, or NULL when they are not all in the file. */
static const uint8_t *crate_at (const crate_t *k, uint64_t offset, size_t size)
{
	return offset <= k->length && size <= k->length - offset ? k->data + offset : NULL;
}

static const char *crate_token (const crate_t *k, uint64_t index)
{
	return index < k->token_count ? k->tokens[index] : NULL;
}

/* A scalar or vector value as text; false for kinds a material does not use. */
static bool crate_value (const crate_t *k, uint64_t rep, text_t *out, bool *asset)
{
	const unsigned type = REP_TYPE (rep);
	const uint64_t payload = REP_PAYLOAD (rep);
	const bool inlined = (rep & REP_INLINED) != 0;
	if (rep & REP_ARRAY) return false;
	switch (type)
	{
	case CRATE_BOOL: text_addz (out, (payload & 1) ? "1" : "0"); return inlined;
	case CRATE_UCHAR: text_number (out, (double)(payload & 0xff)); return inlined;
	case CRATE_INT: case CRATE_SPECIFIER: case CRATE_PERMISSION: case CRATE_VARIABILITY:
		text_number (out, (double)(int32_t)(uint32_t)payload); return inlined;
	case CRATE_UINT: text_number (out, (double)(uint32_t)payload); return inlined;
	case CRATE_INT64: case CRATE_UINT64:
	{
		if (inlined) { text_number (out, type == CRATE_INT64 ? (double)(int32_t)(uint32_t)payload : (double)(uint32_t)payload); return true; }
		const uint8_t *p = crate_at (k, payload, 8);
		if (!p) return false;
		text_number (out, type == CRATE_INT64 ? (double)(int64_t)read64 (p) : (double)read64 (p));
		return true;
	}
	case CRATE_HALF: text_float (out, half_to_float ((uint16_t)payload)); return inlined;
	case CRATE_FLOAT: text_float (out, bits_to_float ((uint32_t)payload)); return inlined;
	case CRATE_DOUBLE:
	{
		if (inlined) { text_number (out, bits_to_float ((uint32_t)payload)); return true; }
		const uint8_t *p = crate_at (k, payload, 8);
		if (!p) return false;
		text_number (out, bits_to_double (read64 (p)));
		return true;
	}
	case CRATE_STRING:
	{
		const char *s = inlined && payload < k->string_count ? crate_token (k, k->strings[payload]) : NULL;
		if (s) text_addz (out, s);
		return s != NULL;
	}
	case CRATE_TOKEN: case CRATE_ASSET_PATH:
	{
		const char *s = inlined ? crate_token (k, payload) : NULL;
		if (s) text_addz (out, s);
		if (s && type == CRATE_ASSET_PATH && asset) *asset = true;
		return s != NULL;
	}
	default: break;
	}
	if (type >= CRATE_VEC2D && type <= CRATE_VEC4I)
	{
		/* Vec2d f h i, Vec3d f h i, Vec4d f h i. */
		const unsigned components = 2 + (type - CRATE_VEC2D) / 4, kind = (type - CRATE_VEC2D) % 4;
		static const size_t sizes[4] = {8, 4, 2, 4};
		/* Whole numbers from -128 to 127 are inlined as bytes. */
		const uint8_t *p = inlined ? NULL : crate_at (k, payload, components * sizes[kind]);
		if (!inlined && !p) return false;
		for (unsigned i = 0; i < components; ++i)
		{
			if (i) text_addz (out, ", ");
			if (inlined) text_number (out, (int8_t)(uint8_t)(payload >> (8 * i)));
			else if (kind == 0) text_number (out, bits_to_double (read64 (p + i * 8)));
			else if (kind == 1) text_float (out, bits_to_float (read32 (p + i * 4)));
			else if (kind == 2) text_float (out, half_to_float (read16 (p + i * 2)));
			else text_number (out, (int32_t)read32 (p + i * 4));
		}
		return true;
	}
	return false;
}

/* The first path of a path list operation that adds paths. */
static const char *crate_first_path (const crate_t *k, uint64_t rep)
{
	if (REP_TYPE (rep) != CRATE_PATH_LIST_OP || (rep & (REP_INLINED | REP_ARRAY))) return NULL;
	const uint8_t *p = crate_at (k, REP_PAYLOAD (rep), 1);
	if (!p) return NULL;
	cursor_t c = {p + 1, k->data + k->length};
	const uint8_t header = p[0];
	/* Read in the file's order: explicit, added, prepended, appended, deleted, ordered. */
	static const uint8_t lists[] = {2, 4, 32, 64, 8, 16};
	for (size_t l = 0; l < sizeof (lists); ++l)
	{
		if (!(header & lists[l])) continue;
		uint64_t count;
		if (!take64 (&c, &count) || count > (uint64_t)(c.end - c.at) / 4) return NULL;
		if (count && lists[l] != 8)
		{
			const uint32_t index = read32 (c.at);
			return index < k->path_count ? k->paths[index] : NULL;
		}
		c.at += count * 4;
	}
	return NULL;
}

enum { SPEC_ATTRIBUTE = 1, SPEC_PRIM = 6, SPEC_PSEUDO_ROOT = 7 };

static bool crate_stage (const crate_t *k, usd_stage_t *stage)
{
	for (size_t s = 0; s < k->spec_count; ++s)
	{
		if (k->spec_paths[s] >= k->path_count || !k->paths[k->spec_paths[s]]) return false;
		const char *path = k->paths[k->spec_paths[s]];
		const uint32_t type = k->spec_types[s];
		if (type != SPEC_ATTRIBUTE && type != SPEC_PRIM && type != SPEC_PSEUDO_ROOT) continue;
		usd_property_t *property = NULL;
		if (type == SPEC_ATTRIBUTE)
		{
			const char *dot = strrchr (path, '.'), *slash = strrchr (path, '/');
			if (!dot || (slash && dot < slash)) continue;
			char *prim = copy_range (path, (size_t)(dot - path));
			if (!prim) return false;
			property = stage_property (stage, prim, dot + 1, strlen (dot + 1));
			free (prim);
			if (!property) return false;
		}
		const char *type_name = "";
		for (size_t i = k->spec_field_sets[s]; i < k->field_set_count && k->field_sets[i] != UINT32_MAX; ++i)
		{
			const uint32_t field = k->field_sets[i];
			if (field >= k->field_count) return false;
			const char *name = crate_token (k, k->field_tokens[field]);
			const uint64_t rep = k->field_reps[field];
			if (!name) return false;
			if (type == SPEC_PSEUDO_ROOT && !strcmp (name, "defaultPrim"))
			{
				text_t value = {0};
				if (crate_value (k, rep, &value, NULL)) { free (stage->default_prim); stage->default_prim = text_take (&value); }
				free (value.data);
				if (!stage->default_prim) return false;
			}
			else if (type == SPEC_PRIM && !strcmp (name, "typeName") && REP_TYPE (rep) == CRATE_TOKEN && (rep & REP_INLINED))
				type_name = crate_token (k, REP_PAYLOAD (rep)) ? crate_token (k, REP_PAYLOAD (rep)) : "";
			else if (property && !strcmp (name, "default"))
			{
				text_t value = {0};
				bool asset = false;
				if (crate_value (k, rep, &value, &asset))
				{
					free (property->value);
					if (!(property->value = text_take (&value))) return false;
					property->asset = asset;
				}
				free (value.data);
			}
			else if (property && !strcmp (name, "connectionPaths") && !property->target)
			{
				const char *target = crate_first_path (k, rep);
				if (target && !(property->target = copy_range (target, strlen (target)))) return false;
			}
		}
		if (type == SPEC_PRIM && !stage_prim (stage, path, type_name, strlen (type_name))) return false;
	}
	return true;
}

static bool usdc_read (const uint8_t *data, size_t length, usd_stage_t *stage, char *error, size_t error_size)
{
	crate_t k = {0};
	k.data = data; k.length = length;
	if (length < 88) { set_error (error, error_size, "the file is too short"); return false; }
	k.major = data[8]; k.minor = data[9]; k.patch = data[10];
	if (k.major != 0 || k.minor < 4)
	{
		char text[80];
		snprintf (text, sizeof (text), "crate version %u.%u.%u is not supported", k.major, k.minor, k.patch);
		set_error (error, error_size, text);
		return false;
	}
	const uint64_t toc = read64 (data + 16);
	cursor_t c = {crate_at (&k, toc, 8), data + length};
	uint64_t sections;
	if (!c.at || !take64 (&c, &sections) || sections > 16 || sections > (uint64_t)(c.end - c.at) / 32)
	{ set_error (error, error_size, "the table of contents is damaged"); return false; }
	for (size_t i = 0; i < sections; ++i)
	{
		memcpy (k.sections[i].name, c.at, 16);
		k.sections[i].name[16] = 0;
		k.sections[i].start = read64 (c.at + 16);
		k.sections[i].size = read64 (c.at + 24);
		c.at += 32;
	}
	k.section_count = (size_t)sections;
	const char *failed = !crate_tokens (&k) ? "the tokens are damaged" : !crate_strings (&k) ? "the strings are damaged" :
		!crate_fields (&k) ? "the fields are damaged" : !crate_field_sets (&k) ? "the field sets are damaged" :
		!crate_paths (&k) ? "the paths are damaged" : !crate_specs (&k) ? "the specs are damaged" :
		!crate_stage (&k, stage) ? "a spec is damaged" : NULL;
	if (failed) set_error (error, error_size, failed);
	crate_free (&k);
	return !failed;
}

/* ------------------------------------------------------------------------ */

static bool is_usdc (const void *data, size_t length)
{
	return length >= 8 && !memcmp (data, "PXR-USDC", 8);
}
static bool is_usda (const void *data, size_t length)
{
	const char *text = data;
	size_t at = 0;
	if (length >= 3 && !memcmp (text, "\xef\xbb\xbf", 3)) at = 3;
	return length - at >= 5 && !memcmp (text + at, "#usda", 5);
}

bool USD_Recognise (const void *data, size_t length)
{
	return data && (is_usdc (data, length) || is_usda (data, length));
}

bool USD_Read (const void *data, size_t length, usd_stage_t *stage, char *error, size_t error_size)
{
	if (!stage) return false;
	memset (stage, 0, sizeof (*stage));
	set_error (error, error_size, "");
	bool ok;
	if (data && is_usdc (data, length)) ok = usdc_read (data, length, stage, error, error_size);
	else if (data && is_usda (data, length))
	{
		const char *text = data;
		const size_t skip = !memcmp (text, "\xef\xbb\xbf", 3) ? 3 : 0;
		ok = usda_read (text + skip, length - skip, stage, error, error_size);
	}
	else
	{
		set_error (error, error_size, "not a USD layer (.usdz packages are not read)");
		ok = false;
	}
	if (ok && !stage->default_prim && !(stage->default_prim = calloc (1, 1))) ok = false;
	if (!ok) USD_Free (stage);
	return ok;
}
