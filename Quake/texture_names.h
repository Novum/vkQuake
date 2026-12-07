/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Full texture names for compiled maps. A BSP stores a texture's name in 16
 * bytes; a material's name may be 255 characters with folders. The compiler
 * is given a short stand-in for each long name, and the Q_TEXTURE_NAMES BSPX
 * lump records which full name each stand-in is for, so that the engine can
 * look for the material's files under its real name. Independent of the
 * engine. */
#ifndef QUIVER_TEXTURE_NAMES_H
#define QUIVER_TEXTURE_NAMES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define QTN_LUMP_NAME "Q_TEXTURE_NAMES"
#define QTN_VERSION	  1
#define QTN_SHORT_MAX 16  /* a compiled name with its terminator */
#define QTN_FULL_MAX  256 /* a full name with its terminator */

typedef struct
{
	char short_name[QTN_SHORT_MAX];
	char full_name[QTN_FULL_MAX];
} qtn_entry_t;

/* Choose the compiled name of each of count distinct full names, filling
 * entries in the same order. A name that fits in 15 characters and has no
 * folder keeps itself. Any other gets a stand-in made from the last part of
 * its path and a few characters of a hash, unlike every other name in the
 * list. A stand-in begins as that last part does where the beginning means
 * something to the engine: '*' for a liquid, '+' and a frame character for
 * an animation, "sky" for a sky. The choice depends only on the names, so
 * the same map compiles to the same stand-ins. False for an empty or
 * over-long name, a repeated one, or a list too large to keep distinct. */
bool QTN_Assign (const char *const *full_names, size_t count, qtn_entry_t *entries);

/* The lump for the entries whose two names differ; with none, zero bytes
 * and a NULL pointer, which is not an error. The bytes are from malloc.
 * Layout, little endian: version, count, then for each entry the length of
 * the short name (one byte), the short name, the length of the full name
 * (two bytes), the full name. Names are not terminated. */
bool QTN_Encode (const qtn_entry_t *entries, size_t count, uint8_t **bytes, size_t *length);
/* Whether a lump's contents are well formed, and how many entries it has. */
bool QTN_Validate (const void *lump, size_t length, size_t *count);
/* The full name for a compiled name. False if the lump has no entry for it,
 * is malformed, or out is too small. */
bool QTN_Lookup (const void *lump, size_t length, const char *short_name, char *out, size_t out_size);
/* Whether a full name can be looked for under a game folder: parts divided
 * by single forward slashes, none of them empty, "." or "..", and no
 * backslash, colon or control character anywhere. A lump comes with the map
 * and is not to be trusted with a path that leaves the game's folders. */
bool QTN_SafePath (const char *full_name);

/* How much of its material's own light a compiled texture gives, for the
 * faces a map gives a multiple of it: the Q_TEXTURE_EMISSION BSPX lump. Such
 * faces are compiled under a stand-in of their own, so that the compiler
 * keeps them apart from the material's other faces; Q_TEXTURE_NAMES gives
 * the stand-in's full name as usual, and this lump its multiplier. A texture
 * the lump does not name gives its material's light as it is. */
#define QTE_LUMP_NAME "Q_TEXTURE_EMISSION"
#define QTE_VERSION	  1
#define QTE_SCALE_MAX 65536.0f

typedef struct
{
	char  short_name[QTN_SHORT_MAX];
	float scale; /* finite, more than zero and at most QTE_SCALE_MAX */
} qte_entry_t;

/* The lump for the entries; with none, zero bytes and a NULL pointer, which
 * is not an error. The bytes are from malloc. Layout, little endian:
 * version, count, then for each entry the length of the short name (one
 * byte), the short name and the multiplier as a 32-bit float. False for an
 * empty or over-long name or a multiplier out of range. */
bool QTE_Encode (const qte_entry_t *entries, size_t count, uint8_t **bytes, size_t *length);
/* Whether a lump's contents are well formed, and how many entries it has. */
bool QTE_Validate (const void *lump, size_t length, size_t *count);
/* The multiplier for a compiled name. False if the lump has no entry for it
 * or is malformed. */
bool QTE_Lookup (const void *lump, size_t length, const char *short_name, float *scale);

#endif
