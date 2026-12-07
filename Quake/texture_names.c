/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "texture_names.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool qtn_keeps_itself (const char *name) { return strlen (name) < QTN_SHORT_MAX && !strchr (name, '/'); }
static bool qtn_alnum (char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

/* The stand-in for a long name: what the engine reads meaning into at the
 * start of the last part of the path, as much of the rest of that part as
 * fits, a tilde, and four hexadecimal digits of a hash of the whole name. */
static void qtn_stand_in (const char *full, uint32_t attempt, char out[QTN_SHORT_MAX])
{
	const char *slash = strrchr (full, '/'), *leaf = slash ? slash + 1 : full;
	size_t		prefix = 0;
	/* A sky needs no help: the letters of "sky" are kept as they are below. */
	if (leaf[0] == '*') prefix = 1;
	else if (leaf[0] == '+' && qtn_alnum (leaf[1])) prefix = 2;
	uint32_t hash = UINT32_C (2166136261);
	for (const unsigned char *p = (const unsigned char *)full; *p; ++p) hash = (hash ^ *p) * UINT32_C (16777619);
	hash = (hash ^ attempt) * UINT32_C (16777619);
	hash ^= hash >> 16;
	size_t n = 0;
	for (; n < prefix; ++n) out[n] = leaf[n];
	/* Only letters, digits and underscores from the rest: nothing that
	 * could be taken for another prefix or upset a map file. */
	for (const char *p = leaf + prefix; *p && n < QTN_SHORT_MAX - 1 - 5; ++p) out[n++] = qtn_alnum (*p) || *p == '_' ? *p : '_';
	snprintf (out + n, QTN_SHORT_MAX - n, "~%04x", (unsigned)(hash & 0xffff));
}

bool QTN_Assign (const char *const *full_names, size_t count, qtn_entry_t *entries)
{
	if (count && (!full_names || !entries)) return false;
	for (size_t i = 0; i < count; ++i)
	{
		const size_t length = full_names[i] ? strlen (full_names[i]) : 0;
		if (!length || length >= QTN_FULL_MAX) return false;
		for (size_t j = 0; j < i; ++j) if (!strcmp (full_names[i], full_names[j])) return false;
		memcpy (entries[i].full_name, full_names[i], length + 1);
		/* Names that keep themselves are settled first, so that no stand-in can take one. */
		if (qtn_keeps_itself (full_names[i])) memcpy (entries[i].short_name, full_names[i], length + 1);
		else entries[i].short_name[0] = 0;
	}
	for (size_t i = 0; i < count; ++i)
	{
		if (entries[i].short_name[0]) continue;
		bool unique = false;
		for (uint32_t attempt = 0; attempt < 65536 && !unique; ++attempt)
		{
			char candidate[QTN_SHORT_MAX];
			qtn_stand_in (full_names[i], attempt, candidate);
			unique = true;
			for (size_t j = 0; j < count && unique; ++j) unique = strcmp (entries[j].short_name, candidate) != 0;
			if (unique) memcpy (entries[i].short_name, candidate, sizeof (candidate));
		}
		if (!unique) return false;
	}
	return true;
}

static void qtn_write32 (uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t qtn_read32 (const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

bool QTN_Encode (const qtn_entry_t *entries, size_t count, uint8_t **bytes, size_t *length)
{
	if (!bytes || !length || (count && !entries)) return false;
	size_t stored = 0, total = 8;
	for (size_t i = 0; i < count; ++i)
	{
		const size_t short_length = strnlen (entries[i].short_name, QTN_SHORT_MAX), full_length = strnlen (entries[i].full_name, QTN_FULL_MAX);
		if (!short_length || short_length >= QTN_SHORT_MAX || !full_length || full_length >= QTN_FULL_MAX) return false;
		if (!strcmp (entries[i].short_name, entries[i].full_name)) continue;
		++stored; total += 1 + short_length + 2 + full_length;
	}
	*bytes = NULL; *length = 0;
	if (!stored) return true;
	uint8_t *out = malloc (total), *p;
	if (!out) return false;
	qtn_write32 (out, QTN_VERSION); qtn_write32 (out + 4, (uint32_t)stored);
	p = out + 8;
	for (size_t i = 0; i < count; ++i)
	{
		const size_t short_length = strlen (entries[i].short_name), full_length = strlen (entries[i].full_name);
		if (!strcmp (entries[i].short_name, entries[i].full_name)) continue;
		*p++ = (uint8_t)short_length; memcpy (p, entries[i].short_name, short_length); p += short_length;
		*p++ = (uint8_t)full_length; *p++ = (uint8_t)(full_length >> 8); memcpy (p, entries[i].full_name, full_length); p += full_length;
	}
	*bytes = out; *length = total;
	return true;
}

/* Walk the entries, giving each to visit until it returns true. Returns
 * false for a malformed lump; *count is the number of entries passed. */
typedef bool (*qtn_visit_fn) (const uint8_t *short_name, size_t short_length, const uint8_t *full_name, size_t full_length, void *user);
static bool qtn_walk (const void *lump, size_t length, size_t *count, qtn_visit_fn visit, void *user)
{
	const uint8_t *bytes = lump;
	if (count) *count = 0;
	if (!bytes || length < 8 || qtn_read32 (bytes) != QTN_VERSION) return false;
	const uint32_t entries = qtn_read32 (bytes + 4);
	size_t at = 8;
	for (uint32_t i = 0; i < entries; ++i)
	{
		if (length - at < 1) return false;
		const size_t short_length = bytes[at]; ++at;
		if (!short_length || short_length >= QTN_SHORT_MAX || length - at < short_length + 2) return false;
		const uint8_t *short_name = bytes + at; at += short_length;
		const size_t full_length = bytes[at] | (size_t)bytes[at + 1] << 8; at += 2;
		if (!full_length || full_length >= QTN_FULL_MAX || length - at < full_length) return false;
		const uint8_t *full_name = bytes + at; at += full_length;
		if (memchr (short_name, 0, short_length) || memchr (full_name, 0, full_length)) return false;
		if (count) ++*count;
		if (visit && visit (short_name, short_length, full_name, full_length, user)) return true;
	}
	return at == length || visit != NULL; /* a whole lump has nothing after its last entry */
}
bool QTN_Validate (const void *lump, size_t length, size_t *count) { return qtn_walk (lump, length, count, NULL, NULL); }

typedef struct { const char *wanted; char *out; size_t out_size; bool found; } qtn_search_t;
static bool qtn_match (const uint8_t *short_name, size_t short_length, const uint8_t *full_name, size_t full_length, void *user)
{
	qtn_search_t *search = user;
	if (strlen (search->wanted) != short_length || memcmp (search->wanted, short_name, short_length)) return false;
	if (full_length < search->out_size) { memcpy (search->out, full_name, full_length); search->out[full_length] = 0; search->found = true; }
	return true;
}
bool QTN_Lookup (const void *lump, size_t length, const char *short_name, char *out, size_t out_size)
{
	qtn_search_t search = {short_name, out, out_size, false};
	if (!short_name || !out || !out_size || !QTN_Validate (lump, length, NULL)) return false;
	qtn_walk (lump, length, NULL, qtn_match, &search);
	return search.found;
}

bool QTN_SafePath (const char *name)
{
	if (!name) return false;
	for (const char *part = name;;)
	{
		const char *end = part;
		while (*end && *end != '/')
		{
			if ((unsigned char)*end < 32 || *end == 127 || *end == '\\' || *end == ':') return false;
			++end;
		}
		const size_t length = (size_t)(end - part);
		if (!length || (length == 1 && part[0] == '.') || (length == 2 && part[0] == '.' && part[1] == '.')) return false;
		if (!*end) return true;
		part = end + 1;
	}
}

static bool qte_scale_valid (float scale) { return scale > 0 && scale <= QTE_SCALE_MAX; /* false for a NaN too */ }
static uint32_t qte_float_bits (float value) { uint32_t bits; memcpy (&bits, &value, sizeof (bits)); return bits; }
static float qte_bits_float (uint32_t bits) { float value; memcpy (&value, &bits, sizeof (value)); return value; }

bool QTE_Encode (const qte_entry_t *entries, size_t count, uint8_t **bytes, size_t *length)
{
	if (!bytes || !length || (count && !entries)) return false;
	size_t total = 8;
	for (size_t i = 0; i < count; ++i)
	{
		const size_t short_length = strnlen (entries[i].short_name, QTN_SHORT_MAX);
		if (!short_length || short_length >= QTN_SHORT_MAX || !qte_scale_valid (entries[i].scale)) return false;
		total += 1 + short_length + 4;
	}
	*bytes = NULL; *length = 0;
	if (!count) return true;
	uint8_t *out = malloc (total), *p;
	if (!out) return false;
	qtn_write32 (out, QTE_VERSION); qtn_write32 (out + 4, (uint32_t)count);
	p = out + 8;
	for (size_t i = 0; i < count; ++i)
	{
		const size_t short_length = strlen (entries[i].short_name);
		*p++ = (uint8_t)short_length; memcpy (p, entries[i].short_name, short_length); p += short_length;
		qtn_write32 (p, qte_float_bits (entries[i].scale)); p += 4;
	}
	*bytes = out; *length = total;
	return true;
}

/* Walk the entries until one is the wanted name, if one is wanted. False for
 * a malformed lump; *count is the number of entries passed. */
static bool qte_walk (const void *lump, size_t length, size_t *count, const char *wanted, float *scale)
{
	const uint8_t *bytes = lump;
	if (count) *count = 0;
	if (!bytes || length < 8 || qtn_read32 (bytes) != QTE_VERSION) return false;
	const uint32_t entries = qtn_read32 (bytes + 4);
	size_t at = 8;
	for (uint32_t i = 0; i < entries; ++i)
	{
		if (length - at < 1) return false;
		const size_t short_length = bytes[at]; ++at;
		if (!short_length || short_length >= QTN_SHORT_MAX || length - at < short_length + 4) return false;
		const uint8_t *short_name = bytes + at; at += short_length;
		const float value = qte_bits_float (qtn_read32 (bytes + at)); at += 4;
		if (memchr (short_name, 0, short_length) || !qte_scale_valid (value)) return false;
		if (count) ++*count;
		if (wanted && strlen (wanted) == short_length && !memcmp (wanted, short_name, short_length))
		{
			*scale = value;
			return true;
		}
	}
	return at == length; /* a whole lump has nothing after its last entry */
}
bool QTE_Validate (const void *lump, size_t length, size_t *count) { return qte_walk (lump, length, count, NULL, NULL); }
bool QTE_Lookup (const void *lump, size_t length, const char *short_name, float *scale)
{
	float found = 0;
	if (!short_name || !scale || !QTE_Validate (lump, length, NULL) || !qte_walk (lump, length, NULL, short_name, &found) || !(found > 0)) return false;
	*scale = found;
	return true;
}
