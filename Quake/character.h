/* SPDX-License-Identifier: GPL-2.0-or-later */
/* People put together from parts. No engine dependencies.
 *
 * A character is a text file, characters/<name>.chr:
 *
 *     # who this is
 *     name "Dr. Wren Halloran"
 *     skeleton parts/human
 *     skin 0.93 0.76 0.66
 *     part head  parts/head_round
 *     part hair  parts/hair_bob     tint 0.30 0.20 0.14
 *     part top   parts/top_coat
 *     part legs  parts/legs_trousers tint 0.25 0.27 0.35
 *     expression smile
 *     expression afraid
 *     pose lean 3
 *     anim fidget 20 31 8 loop
 *
 * Every part is an MD5 mesh on the joints of the one skeleton, and the
 * skeleton's .md5anim holds the poses. Building a character writes one model
 * the engine loads like any other, beside the .chr: <name>.md5mesh with each
 * part's meshes in it, <name>.md5anim, and the pictures and materials of
 * each mesh under the character's own name.
 *
 * `skin` colours every mesh whose shader ends in `_skin`; a part's `tint`
 * colours its other meshes. A colour multiplies the picture: the pictures a
 * character is built with are the parts' own multiplied by it.
 *
 * Expressions are the model's skins. The first, 0, is always `neutral`: each
 * mesh's own picture. For the n-th `expression name` after it, a mesh with a
 * picture <shader>.<name>.png beside its first shows that one as skin n; a
 * mesh with no such pictures at all has only skin 0, which the engine shows
 * for every skin.
 *
 * Poses and animations are frames of the skeleton's animation by name. The
 * skeleton's own, in <skeleton>.poses (lines of `pose` and `anim` as above),
 * belong to every character built on it; a character may add more.
 */
#ifndef QUIVER_CHARACTER_H
#define QUIVER_CHARACTER_H
#include <stdbool.h>
#include <stddef.h>

#define CHARACTER_NAME			   64
#define CHARACTER_PATH			   128
#define CHARACTER_MOST_PARTS	   16
#define CHARACTER_MOST_MOTIONS	   128
#define CHARACTER_MOST_EXPRESSIONS 32 /* as many as a model has skins */

typedef struct
{
	char  slot[CHARACTER_NAME]; /* what kind of part: one of each */
	char  mesh[CHARACTER_PATH]; /* its file, without .md5mesh */
	float tint[3];
} character_part_t;

/* A pose is a motion of one frame. */
typedef struct
{
	char  name[CHARACTER_NAME];
	int	  first, last;
	float rate; /* frames a second */
	bool  loop;
} character_motion_t;

typedef struct
{
	char			   name[CHARACTER_NAME]; /* as people are to read it; may be empty */
	char			   skeleton[CHARACTER_PATH];
	float			   skin[3];
	character_part_t   parts[CHARACTER_MOST_PARTS];
	int				   part_count;
	character_motion_t motions[CHARACTER_MOST_MOTIONS];
	int				   motion_count, own_motions; /* the first own_motions are the character's own; the rest came with the skeleton */
	char			   expressions[CHARACTER_MOST_EXPRESSIONS][CHARACTER_NAME]; /* [0] is "neutral" */
	int				   expression_count;
} character_t;

/* A character with nothing in it but a neutral face. */
void Character_Clear (character_t *character);
/* Reads a .chr. False, with why and on which line in `error`, for text that is not one. */
bool Character_Parse (character_t *character, const char *text, char *error, size_t error_size);
/* Adds a skeleton's poses and animations to a character that does not have one of the same name already. */
bool Character_AddSkeletonMotions (character_t *character, const char *text, char *error, size_t error_size);
/* Writes a .chr: the character's own lines, not what came with the skeleton. Returns the length it needs; the text
 * is cut short, and still ended, if `size` is less than that and one more. */
size_t Character_Write (const character_t *character, char *text, size_t size);

/* NULL, or -1, for a name the character does not have. */
const character_motion_t *Character_Motion (const character_t *character, const char *name);
int						  Character_Expression (const character_t *character, const char *name);
/* The part in a slot, or NULL; and putting one there, or taking it away with a NULL mesh. False if there is no room. */
character_part_t *Character_Part (character_t *character, const char *slot);
bool			  Character_SetPart (character_t *character, const char *slot, const char *mesh);

/* Faces and motions added and taken away. An expression's name is a word no other has; `neutral`, the first, cannot
 * go. A motion added is the character's own, and stands in for one of the skeleton's of the same name; only the
 * character's own can be taken away. False if it cannot be, or there is no room. */
bool Character_AddExpression (character_t *character, const char *name);
bool Character_RemoveExpression (character_t *character, int expression);
bool Character_AddMotion (character_t *character, const character_motion_t *motion);
bool Character_RemoveMotion (character_t *character, int motion);
/* A motion as a line of a .chr has it, after the word pose or anim: "lean 3", "fidget 20 31 8 loop". */
bool Character_ParseMotion (const char *text, character_motion_t *motion);

/* The files a character is made from and into, by game-relative path. */
typedef struct
{
	/* The whole file, with a zero after it that `size` does not count; NULL if there is none. The caller frees it with `release`. */
	void *(*read) (void *user, const char *path, size_t *size);
	void (*release) (void *user, void *data);
	bool (*write) (void *user, const char *path, const void *data, size_t size);
	void *user;
	/* May be NULL. A picture multiplied by a colour, as a PNG file in memory to be freed with free: NULL for a
	 * picture it cannot read. With it, a part's colour is in its pictures themselves. Without it, or for a picture
	 * it cannot read, the colour is left to the mesh's material, which only a renderer that uses materials shows. */
	void *(*tinted) (void *user, const void *picture, size_t size, const float colour[3], size_t *out_size);
	/* May be NULL. Takes a file away, if it is there: a material left by an earlier build of a mesh that has none now. */
	void (*remove) (void *user, const char *path);
} character_files_t;

/* That, for files that are what they are on disk: character_tint.c. */
void *Character_Tinted (void *user, const void *picture, size_t size, const float colour[3], size_t *out_size);

/* Reads <path>.chr and its skeleton's poses. */
bool Character_Load (character_t *character, const char *path, const character_files_t *files, char *error, size_t error_size);
/* Builds the model: <output>.md5mesh, <output>.md5anim and each mesh's pictures and materials, where `output` is a
 * path without an ending, as "characters/wren". False, with why, if a part is missing or is not on the skeleton's
 * joints, a pose names a frame the skeleton has not got, or a file cannot be written. */
bool Character_Build (const character_t *character, const char *output, const character_files_t *files, char *error, size_t error_size);

#endif
