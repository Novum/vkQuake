/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Stand-ins for long texture names, and the lump that maps them back. */
#include "texture_names.h"
#include "static_models.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The lump helpers live with the static-model code, which wants this from its collision half. */
void QSM_FreeCollision (qsm_collision_t *collision) { assert (!collision); }

static bool valid_short (const char *name)
{
	const size_t length = strlen (name);
	if (!length || length > 15) return false;
	for (const char *p = name; *p; ++p) if (*p <= 32 || *p > 126 || *p == '/' || *p == '"' || *p == '{' || *p == '}' || *p == '(' || *p == ')') return false;
	return true;
}

static void test_assign (void)
{
	const char *names[] = {"stone1", "walls/brick_red", "abcdefghijklmno", "abcdefghijklmnop", "liquids/*slime_green_thick", "walls/+0button_large", "outdoors/sky_evening",
		"walls/old/a_very_long_material_name_that_would_never_fit_in_sixteen_bytes", "floors/brick_red", "*lava1", "skyline/roof tiles?", "walls/brick_red2"};
	enum { COUNT = sizeof (names) / sizeof (names[0]) };
	qtn_entry_t entries[COUNT], again[COUNT];
	assert (QTN_Assign (names, COUNT, entries));
	for (int i = 0; i < COUNT; ++i)
	{
		assert (!strcmp (entries[i].full_name, names[i]) && valid_short (entries[i].short_name));
		for (int j = 0; j < i; ++j) assert (strcmp (entries[i].short_name, entries[j].short_name));
	}
	/* Short names without a folder are kept; fifteen characters is short, sixteen is not. */
	assert (!strcmp (entries[0].short_name, "stone1") && !strcmp (entries[2].short_name, "abcdefghijklmno") && !strcmp (entries[9].short_name, "*lava1"));
	assert (strcmp (entries[3].short_name, names[3]) && strlen (entries[3].short_name) == 15 && !strncmp (entries[3].short_name, "abcdefghij~", 11));
	/* A folder alone calls for a stand-in, made from the last part of the path. */
	assert (!strncmp (entries[1].short_name, "brick_red~", 10) && strlen (entries[1].short_name) == 14);
	/* Two materials with the same last part, and one that only differs past where the stand-in is cut, stay apart. */
	assert (!strncmp (entries[8].short_name, "brick_red~", 10) && strcmp (entries[8].short_name, entries[1].short_name));
	assert (!strncmp (entries[11].short_name, "brick_red2~", 11));
	/* What the engine reads at the start of a name is kept there. */
	assert (!strncmp (entries[4].short_name, "*slime_gre~", 11) && !strncmp (entries[5].short_name, "+0button_l~", 11));
	assert (!strncmp (entries[6].short_name, "sky_evenin~", 11) && !strncmp (entries[7].short_name, "a_very_lon~", 11));
	/* Characters a compiled name is better without become underscores; a folder called sky does not make a sky. */
	assert (!strncmp (entries[10].short_name, "roof_tiles~", 11));
	/* The same names always get the same stand-ins, whatever else is in the list. */
	assert (QTN_Assign (names, COUNT, again));
	for (int i = 0; i < COUNT; ++i) assert (!strcmp (entries[i].short_name, again[i].short_name));
	const char *alone[] = {"walls/brick_red"}, *other[] = {"floors/brick_red"}; qtn_entry_t one;
	assert (QTN_Assign (alone, 1, &one) && !strcmp (one.short_name, entries[1].short_name));
	assert (QTN_Assign (other, 1, &one) && !strcmp (one.short_name, entries[8].short_name));
	/* A stand-in never takes a name that some material really has. */
	const char *clash[] = {"walls/brick_red", entries[1].short_name}; qtn_entry_t two[2];
	assert (QTN_Assign (clash, 2, two) && !strcmp (two[1].short_name, entries[1].short_name) && strcmp (two[0].short_name, two[1].short_name));
	assert (!strncmp (two[0].short_name, "brick_red~", 10));
	/* Many names with one last part. */
	enum { MANY = 300 }; static char storage[MANY][32]; static const char *many[MANY]; static qtn_entry_t lots[MANY];
	for (int i = 0; i < MANY; ++i) { snprintf (storage[i], sizeof (storage[i]), "f%d/tile", i); many[i] = storage[i]; }
	assert (QTN_Assign (many, MANY, lots));
	for (int i = 0; i < MANY; ++i) for (int j = 0; j < i; ++j) assert (strcmp (lots[i].short_name, lots[j].short_name));
	/* Nothing to do, and things that cannot be done. */
	assert (QTN_Assign (NULL, 0, NULL));
	const char *empty[] = {"stone1", ""}, *twice[] = {"a/b", "a/b"}, *null[] = {"stone1", NULL};
	char longest[300]; memset (longest, 'a', 256); longest[256] = 0; const char *too_long[] = {longest};
	assert (!QTN_Assign (empty, 2, two) && !QTN_Assign (twice, 2, two) && !QTN_Assign (null, 2, two) && !QTN_Assign (too_long, 1, &one));
	longest[255] = 0; assert (QTN_Assign (too_long, 1, &one) && valid_short (one.short_name));
	assert (!QTN_Assign (alone, 1, NULL) && !QTN_Assign (NULL, 1, &one));
}

static void test_lump (void)
{
	const char *names[] = {"stone1", "walls/brick_red", "liquids/*slime", "abcdefghijklmnopqrstuvwxyz"};
	qtn_entry_t entries[4]; uint8_t *lump = NULL; size_t length = 0, count = 99; char full[QTN_FULL_MAX];
	assert (QTN_Assign (names, 4, entries) && QTN_Encode (entries, 4, &lump, &length) && lump);
	/* Only the names that changed are stored. */
	assert (QTN_Validate (lump, length, &count) && count == 3);
	assert (QTN_Lookup (lump, length, entries[1].short_name, full, sizeof (full)) && !strcmp (full, "walls/brick_red"));
	assert (QTN_Lookup (lump, length, entries[2].short_name, full, sizeof (full)) && !strcmp (full, "liquids/*slime"));
	assert (QTN_Lookup (lump, length, entries[3].short_name, full, sizeof (full)) && !strcmp (full, names[3]));
	strcpy (full, "untouched");
	assert (!QTN_Lookup (lump, length, "stone1", full, sizeof (full)) && !QTN_Lookup (lump, length, "brick_red", full, sizeof (full)) && !strcmp (full, "untouched"));
	assert (!QTN_Lookup (lump, length, "", full, sizeof (full)) && !QTN_Lookup (lump, length, NULL, full, sizeof (full)));
	/* The answer must fit where it is to go. */
	assert (!QTN_Lookup (lump, length, entries[1].short_name, full, 15) && QTN_Lookup (lump, length, entries[1].short_name, full, 16));
	assert (!QTN_Lookup (lump, length, entries[1].short_name, NULL, 16) && !QTN_Lookup (lump, length, entries[1].short_name, full, 0));
	/* The longest names both ways round-trip. */
	qtn_entry_t big = {0}; uint8_t *big_lump = NULL; size_t big_length = 0;
	memset (big.short_name, 's', 15); memset (big.full_name, 'f', 255);
	assert (QTN_Encode (&big, 1, &big_lump, &big_length) && big_length == 8 + 1 + 15 + 2 + 255);
	assert (QTN_Lookup (big_lump, big_length, big.short_name, full, sizeof (full)) && strlen (full) == 255);
	free (big_lump);
	/* Nothing changed: no lump at all, and that is not a failure. */
	uint8_t *none = (uint8_t *)1; size_t none_length = 7;
	assert (QTN_Encode (entries, 1, &none, &none_length) && !none && !none_length && QTN_Encode (NULL, 0, &none, &none_length) && !none);
	assert (!QTN_Validate (NULL, 0, &count) && !QTN_Lookup (NULL, 0, "x", full, sizeof (full)));
	/* Entries that are not names. */
	qtn_entry_t bad = entries[1]; bad.short_name[0] = 0; assert (!QTN_Encode (&bad, 1, &none, &none_length));
	bad = entries[1]; bad.full_name[0] = 0; assert (!QTN_Encode (&bad, 1, &none, &none_length));
	bad = entries[1]; memset (bad.short_name, 'x', sizeof (bad.short_name)); assert (!QTN_Encode (&bad, 1, &none, &none_length));
	bad = entries[1]; memset (bad.full_name, 'x', sizeof (bad.full_name)); assert (!QTN_Encode (&bad, 1, &none, &none_length));
	assert (!QTN_Encode (entries, 4, NULL, &none_length) && !QTN_Encode (entries, 4, &none, NULL) && !QTN_Encode (NULL, 2, &none, &none_length));

	/* Damage. Each copy is exactly as long as it claims, so a read past the end is caught. */
	for (size_t cut = 0; cut < length; ++cut)
	{
		uint8_t *copy = malloc (cut ? cut : 1); assert (copy); memcpy (copy, lump, cut);
		assert (!QTN_Validate (copy, cut, &count) && !QTN_Lookup (copy, cut, entries[3].short_name, full, sizeof (full)));
		free (copy);
	}
	uint8_t *copy = malloc (length + 1); assert (copy);
	memcpy (copy, lump, length); copy[length] = 0; assert (!QTN_Validate (copy, length + 1, &count)); /* something after the last entry */
	assert (!QTN_Lookup (copy, length + 1, entries[1].short_name, full, sizeof (full))); /* a damaged lump answers nothing, even from its sound part */
	memcpy (copy, lump, length); copy[0] = 2; assert (!QTN_Validate (copy, length, &count)); /* another version */
	memcpy (copy, lump, length); copy[4] = 4; assert (!QTN_Validate (copy, length, &count)); /* more entries claimed */
	memcpy (copy, lump, length); copy[4] = 2; assert (!QTN_Validate (copy, length, &count)); /* fewer: bytes left over */
	memcpy (copy, lump, length); copy[8] = 0; assert (!QTN_Validate (copy, length, &count)); /* an empty short name */
	memcpy (copy, lump, length); copy[8] = 16; assert (!QTN_Validate (copy, length, &count)); /* one too long */
	const size_t full_at = 8 + 1 + strlen (entries[1].short_name);
	memcpy (copy, lump, length); copy[full_at] = 0; copy[full_at + 1] = 0; assert (!QTN_Validate (copy, length, &count)); /* an empty full name */
	memcpy (copy, lump, length); copy[full_at + 1] = 1; assert (!QTN_Validate (copy, length, &count)); /* 256 and more */
	memcpy (copy, lump, length); copy[9] = 0; assert (!QTN_Validate (copy, length, &count)); /* a NUL inside a name */
	memcpy (copy, lump, length); copy[full_at + 3] = 0; assert (!QTN_Validate (copy, length, &count) && !QTN_Lookup (copy, length, entries[2].short_name, full, sizeof (full)));
	free (copy);
	/* Names of impossible lengths in lumps that are otherwise whole. */
	uint8_t made[8 + 1 + 16 + 2 + 256]; size_t at;
	memset (made, 0, sizeof (made)); made[0] = 1; made[4] = 1;
	made[8] = 16; memset (made + 9, 's', 16); made[25] = 1; made[26] = 0; made[27] = 'f'; assert (!QTN_Validate (made, 28, &count));
	made[8] = 15; made[24] = 1; made[25] = 0; made[26] = 'f'; assert (QTN_Validate (made, 27, &count) && count == 1); /* fifteen is fine */
	made[8] = 0; made[9] = 1; made[10] = 0; made[11] = 'f'; assert (!QTN_Validate (made, 12, &count));
	made[8] = 1; made[9] = 's'; made[10] = 0; made[11] = 0; assert (!QTN_Validate (made, 12, &count));
	at = 10; made[at] = 0; made[at + 1] = 1; memset (made + 12, 'f', 256); assert (!QTN_Validate (made, 12 + 256, &count));
	made[at] = 255; made[at + 1] = 0; assert (QTN_Validate (made, 12 + 255, &count) && count == 1);

	/* In a map: beside the static-model lump, each found by its own name and kept when the other changes. */
	uint8_t bsp[124] = {29, 0, 0, 0}, *with_names = NULL, *with_both = NULL, *renamed = NULL; size_t n1 = 0, n2 = 0, n3 = 0; char error[256] = "";
	const void *found = NULL; size_t found_bytes = 0; const uint8_t other[5] = {1, 2, 3, 4, 5};
	assert (QSM_AttachNamedBSPX (bsp, sizeof (bsp), QTN_LUMP_NAME, lump, length, &with_names, &n1, error, sizeof (error)));
	assert (QSM_FindNamedBSPXLump (with_names, n1, QTN_LUMP_NAME, &found, &found_bytes, error, sizeof (error)) && found_bytes == length && !memcmp (found, lump, length));
	assert (QSM_FindNamedBSPXLump (with_names, n1, "OTHER", &found, &found_bytes, error, sizeof (error)) && !found && !found_bytes);
	assert (QSM_AttachNamedBSPX (with_names, n1, "OTHER", other, sizeof (other), &with_both, &n2, error, sizeof (error)));
	assert (QSM_FindNamedBSPXLump (with_both, n2, QTN_LUMP_NAME, &found, &found_bytes, error, sizeof (error)) && found_bytes == length && !memcmp (found, lump, length));
	assert (QTN_Lookup (found, found_bytes, entries[1].short_name, full, sizeof (full)) && !strcmp (full, "walls/brick_red"));
	assert (QSM_FindNamedBSPXLump (with_both, n2, "OTHER", &found, &found_bytes, error, sizeof (error)) && found_bytes == 5 && !memcmp (found, other, 5));
	/* Replacing one leaves the other; removing it too. */
	assert (QSM_AttachNamedBSPX (with_both, n2, QTN_LUMP_NAME, NULL, 0, &renamed, &n3, error, sizeof (error)));
	assert (QSM_FindNamedBSPXLump (renamed, n3, QTN_LUMP_NAME, &found, &found_bytes, error, sizeof (error)) && !found);
	assert (QSM_FindNamedBSPXLump (renamed, n3, "OTHER", &found, &found_bytes, error, sizeof (error)) && found_bytes == 5);
	/* A lump needs a name of 1 to 23 characters. */
	uint8_t *out = NULL; size_t out_bytes = 0;
	assert (!QSM_AttachNamedBSPX (bsp, sizeof (bsp), "", other, 5, &out, &out_bytes, error, sizeof (error)) && !QSM_AttachNamedBSPX (bsp, sizeof (bsp), NULL, other, 5, &out, &out_bytes, error, sizeof (error)));
	assert (!QSM_AttachNamedBSPX (bsp, sizeof (bsp), "ABCDEFGHIJKLMNOPQRSTUVWX", other, 5, &out, &out_bytes, error, sizeof (error)));
	assert (QSM_AttachNamedBSPX (bsp, sizeof (bsp), "ABCDEFGHIJKLMNOPQRSTUVW", other, 5, &out, &out_bytes, error, sizeof (error)));
	assert (QSM_FindNamedBSPXLump (out, out_bytes, "ABCDEFGHIJKLMNOPQRSTUVW", &found, &found_bytes, error, sizeof (error)) && found_bytes == 5);
	assert (!QSM_FindNamedBSPXLump (out, out_bytes, "", &found, &found_bytes, error, sizeof (error)));
	free (out); free (with_names); free (with_both); free (renamed); free (lump);
}

/* A map's lump names files for the engine to open; none may lead out of
 * the game's folders. */
static void test_safe_path (void)
{
	static const char *const good[] = {"stone1", "walls/brick_red", "liquids/*slime", "a/b/c/d", "+0button", "{fence", "sky4", "a.b/c..d", "...", "wall (old)/brick #2"};
	static const char *const bad[] = {"", "/stone1", "walls/", "walls//brick", ".", "..", "../stone1", "walls/../../config", "walls/..", "walls/./brick", "./brick",
		"walls\\brick", "c:/windows", "maps/x.bsp:stone1", "tab\there", "line\nbreak", "del\x7f"};
	for (size_t i = 0; i < sizeof (good) / sizeof (good[0]); ++i) assert (QTN_SafePath (good[i]));
	for (size_t i = 0; i < sizeof (bad) / sizeof (bad[0]); ++i) assert (!QTN_SafePath (bad[i]));
	assert (!QTN_SafePath (NULL));
	char control[] = "walls/x"; control[6] = 31; assert (!QTN_SafePath (control));
	control[6] = 32; assert (QTN_SafePath (control));
}

/* The multipliers of the textures that give a multiple of their material's light. */
static void test_emission (void)
{
	const qte_entry_t entries[] = {{"light~1a2b", 2.0f}, {"*lava1~0042", 0.5f}, {"stone1", 1.0f / 256}};
	uint8_t *lump = NULL;
	size_t	 bytes = 0, count = 0;
	float	 scale = 0;
	assert (QTE_Encode (entries, 3, &lump, &bytes) && lump && bytes == 8 + 3 * 5 + 10 + 11 + 6);
	assert (QTE_Validate (lump, bytes, &count) && count == 3);
	assert (QTE_Lookup (lump, bytes, "light~1a2b", &scale) && scale == 2.0f);
	assert (QTE_Lookup (lump, bytes, "*lava1~0042", &scale) && scale == 0.5f);
	assert (QTE_Lookup (lump, bytes, "stone1", &scale) && scale == 1.0f / 256);
	scale = 7;
	assert (!QTE_Lookup (lump, bytes, "light", &scale) && !QTE_Lookup (lump, bytes, "light~1a2b0", &scale) && scale == 7);
	/* A damaged lump is refused whole: cut short, with bytes after its last entry, or with a version it does not know. */
	assert (!QTE_Validate (lump, bytes - 1, NULL) && !QTE_Lookup (lump, bytes - 1, "light~1a2b", &scale));
	uint8_t *longer = malloc (bytes + 1);
	assert (longer);
	memcpy (longer, lump, bytes); longer[bytes] = 0;
	assert (!QTE_Validate (longer, bytes + 1, NULL));
	memcpy (longer, lump, bytes); longer[0] = 2;
	assert (!QTE_Validate (longer, bytes, NULL));
	/* A multiplier that is not a number, none, less than none or too large is refused, written or read. */
	const float wrong[] = {0, -1, QTE_SCALE_MAX * 2, NAN, INFINITY};
	for (size_t i = 0; i < sizeof (wrong) / sizeof (wrong[0]); ++i)
	{
		const qte_entry_t bad = {"light", wrong[i]};
		uint8_t *none = NULL;
		size_t	 none_bytes = 0;
		assert (!QTE_Encode (&bad, 1, &none, &none_bytes) && !none);
		memcpy (longer, lump, bytes);
		memcpy (longer + 8 + 1 + 10, &wrong[i], 4); /* the first entry's multiplier, little endian on this machine */
		assert (!QTE_Validate (longer, bytes, NULL));
	}
	const qte_entry_t unnamed = {"", 1}, overlong = {"abcdefghijklmnop", 1};
	assert (!QTE_Encode (&unnamed, 1, &lump, &bytes) && !QTE_Encode (&overlong, 1, &lump, &bytes));
	free (longer); free (lump);
	/* None is nothing to write. */
	assert (QTE_Encode (NULL, 0, &lump, &bytes) && !lump && !bytes);
}

int main (void)
{
	test_assign ();
	test_lump ();
	test_safe_path ();
	test_emission ();
	puts ("texture name tests passed");
	return 0;
}
