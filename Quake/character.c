/* SPDX-License-Identifier: GPL-2.0-or-later */
/* People put together from parts. See character.h. */
#include "character.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool Fail (char *error, size_t size, const char *format, ...)
{
	if (error && size)
	{
		va_list arguments;
		va_start (arguments, format);
		vsnprintf (error, size, format, arguments);
		va_end (arguments);
	}
	return false;
}

static void Copy (char *to, size_t size, const char *from)
{
	snprintf (to, size, "%s", from);
}

/* ---- the text of a character ---- */

static bool IsWord (const char *text)
{
	if (!*text) return false;
	for (; *text; ++text)
		if (!isalnum ((unsigned char)*text) && *text != '_') return false;
	return true;
}

/* A path within the game's folders: nothing that climbs out of them, and nothing a line of text could not hold. */
static bool IsPath (const char *text)
{
	if (!*text || *text == '/' || strstr (text, "..") || strlen (text) >= CHARACTER_PATH) return false;
	for (; *text; ++text)
		if (!isalnum ((unsigned char)*text) && !strchr ("_/.-", *text)) return false;
	return true;
}

#define MOST_WORDS 12
/* Cuts a line into words; a word in quotes may have blanks in it. Returns how many, or -1 for a quote left open. */
static int Words (char *line, char *words[MOST_WORDS])
{
	int count = 0;
	while (*line)
	{
		while (*line == ' ' || *line == '\t' || *line == '\r')
			++line;
		if (!*line || *line == '#') break;
		if (count == MOST_WORDS) return count + 1;
		if (*line == '"')
		{
			words[count++] = ++line;
			while (*line && *line != '"')
				++line;
			if (!*line) return -1;
			*line++ = 0;
			continue;
		}
		words[count++] = line;
		while (*line && *line != ' ' && *line != '\t' && *line != '\r')
			++line;
		if (*line) *line++ = 0;
	}
	return count;
}

static bool Colour (char *words[], float colour[3])
{
	for (int i = 0; i < 3; ++i)
	{
		char *end;
		colour[i] = strtof (words[i], &end);
		if (end == words[i] || *end || !(colour[i] >= 0) || colour[i] > 8) return false;
	}
	return true;
}

static bool Number (const char *word, int *number)
{
	char	  *end;
	const long value = strtol (word, &end, 10);
	if (end == word || *end || value < 0 || value > 65535) return false;
	*number = (int)value;
	return true;
}

void Character_Clear (character_t *character)
{
	memset (character, 0, sizeof (*character));
	character->skin[0] = character->skin[1] = character->skin[2] = 1;
	Copy (character->expressions[0], CHARACTER_NAME, "neutral");
	character->expression_count = 1;
}

const character_motion_t *Character_Motion (const character_t *character, const char *name)
{
	for (int i = 0; name && i < character->motion_count; ++i)
		if (!strcmp (character->motions[i].name, name)) return &character->motions[i];
	return NULL;
}

int Character_Expression (const character_t *character, const char *name)
{
	for (int i = 0; name && i < character->expression_count; ++i)
		if (!strcmp (character->expressions[i], name)) return i;
	return -1;
}

character_part_t *Character_Part (character_t *character, const char *slot)
{
	for (int i = 0; slot && i < character->part_count; ++i)
		if (!strcmp (character->parts[i].slot, slot)) return &character->parts[i];
	return NULL;
}

bool Character_SetPart (character_t *character, const char *slot, const char *mesh)
{
	character_part_t *part = Character_Part (character, slot);
	if (!mesh || !*mesh)
	{
		if (part)
		{
			memmove (part, part + 1, (size_t)(character->parts + character->part_count - (part + 1)) * sizeof (*part));
			--character->part_count;
		}
		return true;
	}
	if (!IsWord (slot) || strlen (slot) >= CHARACTER_NAME || !IsPath (mesh)) return false;
	if (!part)
	{
		if (character->part_count == CHARACTER_MOST_PARTS) return false;
		part = &character->parts[character->part_count++];
		memset (part, 0, sizeof (*part));
		Copy (part->slot, sizeof (part->slot), slot);
		part->tint[0] = part->tint[1] = part->tint[2] = 1;
	}
	Copy (part->mesh, sizeof (part->mesh), mesh);
	return true;
}

/* Reads lines into a character. Of a skeleton's file only its poses and animations are taken, and one the character
 * has by that name already is left as it is. */
static bool ReadLines (character_t *character, const char *text, bool skeleton, char *error, size_t size)
{
	int line_number = 0;
	while (*text)
	{
		char		line[512];
		const char *end = strchr (text, '\n');
		size_t		length = end ? (size_t)(end - text) : strlen (text);
		++line_number;
		if (length >= sizeof (line)) return Fail (error, size, "line %d: too long", line_number);
		memcpy (line, text, length);
		line[length] = 0;
		text += length + (end ? 1 : 0);

		char	 *words[MOST_WORDS];
		const int count = Words (line, words);
		if (count < 0) return Fail (error, size, "line %d: a quote is not closed", line_number);
		if (count > MOST_WORDS) return Fail (error, size, "line %d: too many words", line_number);
		if (!count) continue;
		const char *kind = words[0];
		const bool	pose = !strcmp (kind, "pose"), anim = !strcmp (kind, "anim");
		if (pose || anim)
		{
			character_motion_t motion = {0};
			if (count < (pose ? 3 : 5) || count > (pose ? 3 : 6) || !IsWord (words[1]) || strlen (words[1]) >= CHARACTER_NAME || !Number (words[2], &motion.first))
				return Fail (error, size, "line %d: expected: %s", line_number, pose ? "pose name frame" : "anim name first last rate [loop]");
			motion.last = motion.first;
			motion.rate = 10;
			if (anim)
			{
				char *rate_end;
				motion.rate = strtof (words[4], &rate_end);
				if (!Number (words[3], &motion.last) || motion.last < motion.first || rate_end == words[4] || *rate_end || !(motion.rate > 0) || motion.rate > 240 ||
					(count == 6 && strcmp (words[5], "loop")))
					return Fail (error, size, "line %d: expected: anim name first last rate [loop], with last not before first", line_number);
				motion.loop = count == 6;
			}
			Copy (motion.name, sizeof (motion.name), words[1]);
			if (Character_Motion (character, motion.name))
			{
				if (skeleton) continue;
				return Fail (error, size, "line %d: there is a pose or an animation called %s already", line_number, motion.name);
			}
			if (character->motion_count == CHARACTER_MOST_MOTIONS) return Fail (error, size, "line %d: too many poses and animations", line_number);
			character->motions[character->motion_count++] = motion;
			if (!skeleton) character->own_motions = character->motion_count;
			continue;
		}
		if (skeleton) return Fail (error, size, "line %d: a skeleton's file has only poses and animations in it, not %s", line_number, kind);
		if (!strcmp (kind, "name") && count == 2 && strlen (words[1]) < CHARACTER_NAME)
			Copy (character->name, sizeof (character->name), words[1]);
		else if (!strcmp (kind, "skeleton") && count == 2 && IsPath (words[1]))
			Copy (character->skeleton, sizeof (character->skeleton), words[1]);
		else if (!strcmp (kind, "skin") && count == 4 && Colour (words + 1, character->skin))
			;
		else if (!strcmp (kind, "part"))
		{
			float tint[3] = {1, 1, 1};
			if (!((count == 3 || (count == 7 && !strcmp (words[3], "tint") && Colour (words + 4, tint))) && IsWord (words[1]) && strlen (words[1]) < CHARACTER_NAME &&
				  IsPath (words[2])))
				return Fail (error, size, "line %d: expected: part slot path [tint r g b]", line_number);
			if (Character_Part (character, words[1])) return Fail (error, size, "line %d: there is a part in the slot %s already", line_number, words[1]);
			if (!Character_SetPart (character, words[1], words[2])) return Fail (error, size, "line %d: too many parts", line_number);
			memcpy (Character_Part (character, words[1])->tint, tint, sizeof (tint));
		}
		else if (!strcmp (kind, "expression"))
		{
			if (count != 2 || !IsWord (words[1]) || strlen (words[1]) >= CHARACTER_NAME) return Fail (error, size, "line %d: expected: expression name", line_number);
			if (Character_Expression (character, words[1]) >= 0) return Fail (error, size, "line %d: there is an expression called %s already", line_number, words[1]);
			if (character->expression_count == CHARACTER_MOST_EXPRESSIONS) return Fail (error, size, "line %d: too many expressions", line_number);
			Copy (character->expressions[character->expression_count++], CHARACTER_NAME, words[1]);
		}
		else
			return Fail (error, size, "line %d: not understood: %s", line_number, kind);
	}
	return true;
}

bool Character_AddExpression (character_t *character, const char *name)
{
	if (!name || !IsWord (name) || strlen (name) >= CHARACTER_NAME || Character_Expression (character, name) >= 0 ||
		character->expression_count == CHARACTER_MOST_EXPRESSIONS)
		return false;
	Copy (character->expressions[character->expression_count++], CHARACTER_NAME, name);
	return true;
}

bool Character_RemoveExpression (character_t *character, int expression)
{
	if (expression < 1 || expression >= character->expression_count) return false;
	memmove (character->expressions[expression], character->expressions[expression + 1], (size_t)(character->expression_count - expression - 1) * CHARACTER_NAME);
	--character->expression_count;
	return true;
}

bool Character_RemoveMotion (character_t *character, int motion)
{
	if (motion < 0 || motion >= character->own_motions) return false;
	memmove (&character->motions[motion], &character->motions[motion + 1], (size_t)(character->motion_count - motion - 1) * sizeof (*character->motions));
	--character->motion_count;
	--character->own_motions;
	return true;
}

bool Character_AddMotion (character_t *character, const character_motion_t *motion)
{
	if (!motion || !IsWord (motion->name) || strlen (motion->name) >= CHARACTER_NAME || motion->first < 0 || motion->last < motion->first || !(motion->rate > 0) ||
		motion->rate > 240)
		return false;
	const character_motion_t *same = Character_Motion (character, motion->name);
	if (same)
	{
		const int at = (int)(same - character->motions);
		if (at < character->own_motions) return false; /* one of its own has that name */
		/* One of the skeleton's: the character's own stands in for it. */
		memmove (&character->motions[at], &character->motions[at + 1], (size_t)(character->motion_count - at - 1) * sizeof (*character->motions));
		--character->motion_count;
	}
	if (character->motion_count == CHARACTER_MOST_MOTIONS) return false;
	/* Among its own, after the last of them. */
	memmove (&character->motions[character->own_motions + 1], &character->motions[character->own_motions],
			 (size_t)(character->motion_count - character->own_motions) * sizeof (*character->motions));
	character->motions[character->own_motions] = *motion;
	++character->own_motions;
	++character->motion_count;
	return true;
}

bool Character_ParseMotion (const char *text, character_motion_t *motion)
{
	char  line[256], *words[MOST_WORDS];
	char  pose[] = "pose", anim[] = "anim";
	if (!text || strlen (text) + 6 >= sizeof (line)) return false;
	/* Two numbers or none after the name: a pose; four or five words: an animation. */
	snprintf (line, sizeof (line), "%s", text);
	const int count = Words (line, words);
	if (count != 2 && count != 4 && count != 5) return false;
	character_t scratch;
	Character_Clear (&scratch);
	char whole[300];
	snprintf (whole, sizeof (whole), "%s %s\n", count == 2 ? pose : anim, text);
	if (!ReadLines (&scratch, whole, false, NULL, 0) || scratch.motion_count != 1) return false;
	*motion = scratch.motions[0];
	return true;
}

bool Character_Parse (character_t *character, const char *text, char *error, size_t error_size)
{
	Character_Clear (character);
	/* The motions that came with a skeleton follow the character's own, so the own are read as if there were no others. */
	return ReadLines (character, text, false, error, error_size);
}

bool Character_AddSkeletonMotions (character_t *character, const char *text, char *error, size_t error_size)
{
	return ReadLines (character, text, true, error, error_size);
}

size_t Character_Write (const character_t *character, char *text, size_t size)
{
	size_t used = 0;
#define PUT(...)                                                                         \
	do                                                                                   \
	{                                                                                    \
		const int wrote = snprintf (used < size ? text + used : NULL, used < size ? size - used : 0, __VA_ARGS__); \
		if (wrote > 0) used += (size_t)wrote;                                            \
	} while (0)
	if (character->name[0]) PUT ("name \"%s\"\n", character->name);
	if (character->skeleton[0]) PUT ("skeleton %s\n", character->skeleton);
	PUT ("skin %g %g %g\n", character->skin[0], character->skin[1], character->skin[2]);
	for (int i = 0; i < character->part_count; ++i)
	{
		const character_part_t *part = &character->parts[i];
		PUT ("part %s %s", part->slot, part->mesh);
		if (part->tint[0] != 1 || part->tint[1] != 1 || part->tint[2] != 1) PUT (" tint %g %g %g", part->tint[0], part->tint[1], part->tint[2]);
		PUT ("\n");
	}
	for (int i = 1; i < character->expression_count; ++i)
		PUT ("expression %s\n", character->expressions[i]);
	for (int i = 0; i < character->own_motions && i < character->motion_count; ++i)
	{
		const character_motion_t *motion = &character->motions[i];
		if (motion->first == motion->last && !motion->loop)
			PUT ("pose %s %d\n", motion->name, motion->first);
		else
			PUT ("anim %s %d %d %g%s\n", motion->name, motion->first, motion->last, motion->rate, motion->loop ? " loop" : "");
	}
#undef PUT
	if (size) text[used < size ? used : size - 1] = 0;
	return used;
}

/* ---- files ---- */

static char *ReadText (const character_files_t *files, const char *path, size_t *size)
{
	size_t length = 0;
	char  *text = files->read (files->user, path, &length);
	if (size) *size = length;
	return text;
}

bool Character_Load (character_t *character, const char *path, const character_files_t *files, char *error, size_t error_size)
{
	char name[CHARACTER_PATH + 16];
	snprintf (name, sizeof (name), "%s.chr", path);
	char *text = ReadText (files, name, NULL);
	if (!text)
	{
		Character_Clear (character);
		return Fail (error, error_size, "%s is not there", name);
	}
	char	   why[256] = "";
	const bool read = Character_Parse (character, text, why, sizeof (why));
	files->release (files->user, text);
	if (!read) return Fail (error, error_size, "%s: %s", name, why);
	if (!character->skeleton[0]) return true;
	snprintf (name, sizeof (name), "%s.poses", character->skeleton);
	text = ReadText (files, name, NULL);
	if (!text) return true; /* a skeleton need not name any of its frames */
	const bool added = Character_AddSkeletonMotions (character, text, why, sizeof (why));
	files->release (files->user, text);
	return added ? true : Fail (error, error_size, "%s: %s", name, why);
}

/* ---- building ---- */

typedef struct
{
	char  *text;
	size_t used, room;
	bool   failed;
} text_t;

static void Add (text_t *to, const char *from, size_t length)
{
	/* Nothing a character is made of is anywhere near this long. */
	if (!from || length > ((size_t)1 << 30))
	{
		to->failed = true;
		return;
	}
	if (to->used + length + 1 > to->room)
	{
		size_t room = to->room ? to->room : 4096;
		while (room < to->used + length + 1)
			room *= 2;
		char *grown = realloc (to->text, room);
		if (!grown)
		{
			to->failed = true;
			return;
		}
		to->text = grown;
		to->room = room;
	}
	memcpy (to->text + to->used, from, length);
	to->used += length;
	to->text[to->used] = 0;
}
static void AddText (text_t *to, const char *from)
{
	Add (to, from, strlen (from));
}

/* The block that begins with a word and an opening brace, from the word to its closing brace: its length, and where
 * it is, or NULL. MD5 has no braces inside braces. */
static const char *Block (const char *text, const char *word, size_t *length)
{
	const size_t word_length = strlen (word);
	for (const char *at = text; (at = strstr (at, word)) != NULL; at += word_length)
	{
		if (at != text && !isspace ((unsigned char)at[-1])) continue;
		const char *brace = at + word_length;
		while (*brace == ' ' || *brace == '\t')
			++brace;
		if (*brace != '{') continue;
		const char *close = strchr (brace, '}');
		if (!close) return NULL;
		*length = (size_t)(close + 1 - at);
		return at;
	}
	return NULL;
}

/* A number that follows a word, as "numJoints 17": -1 if the word is not there. */
static long Count (const char *text, const char *word)
{
	const char *at = strstr (text, word);
	return at ? strtol (at + strlen (word), NULL, 10) : -1;
}

/* Whether two blocks say the same thing, however they are spaced and however their numbers are written: 7.6 and
 * 7.5999999 are one number, as a joint's place is after a program has read it and written it again. */
static bool SameWords (const char *a, size_t a_length, const char *b, size_t b_length)
{
	const char *a_end = a + a_length, *b_end = b + b_length;
	for (;;)
	{
		while (a < a_end && isspace ((unsigned char)*a))
			++a;
		while (b < b_end && isspace ((unsigned char)*b))
			++b;
		if (a == a_end || b == b_end) return a == a_end && b == b_end;
		const char *a_word = a, *b_word = b;
		while (a < a_end && !isspace ((unsigned char)*a))
			++a;
		while (b < b_end && !isspace ((unsigned char)*b))
			++b;
		const size_t a_size = (size_t)(a - a_word), b_size = (size_t)(b - b_word);
		if (a_size == b_size && !memcmp (a_word, b_word, a_size)) continue;
		/* Not the same letters: the same number, then, or not the same. */
		char one[48], other[48], *one_end, *other_end;
		if (a_size >= sizeof (one) || b_size >= sizeof (other)) return false;
		memcpy (one, a_word, a_size), one[a_size] = 0;
		memcpy (other, b_word, b_size), other[b_size] = 0;
		const double x = strtod (one, &one_end), y = strtod (other, &other_end);
		const double apart = x > y ? x - y : y - x, size = (x < 0 ? -x : x) > (y < 0 ? -y : y) ? (x < 0 ? -x : x) : (y < 0 ? -y : y);
		if (one_end == one || *one_end || other_end == other || *other_end || apart > 1e-4 + 1e-5 * size) return false;
	}
}

static bool EndsWith (const char *text, const char *end)
{
	const size_t length = strlen (text), end_length = strlen (end);
	return length >= end_length && !strcmp (text + length - end_length, end);
}

static const char *const picture_kinds[] = {"png", "tga", "jpg"};
#define PICTURE_KINDS 3

/* A picture by its path without an ending: the first kind of file there is of it. */
static void *ReadPicture (const character_files_t *files, const char *path, size_t *size, int *kind)
{
	for (int i = 0; i < PICTURE_KINDS; ++i)
	{
		char name[CHARACTER_PATH * 5];
		snprintf (name, sizeof (name), "%s.%s", path, picture_kinds[i]);
		void *data = files->read (files->user, name, size);
		if (data)
		{
			*kind = i;
			return data;
		}
	}
	return NULL;
}

/* A mesh's material under a colour: what the part's own material says, with its base colour multiplied. Nothing at
 * all for a part with no material and no colour to give it. */
static void Material (text_t *out, const char *source, const float colour[3])
{
	float base[3] = {1, 1, 1};
	bool  had = false;
	for (const char *line = source; line && *line;)
	{
		const char	*end = strchr (line, '\n');
		const size_t length = end ? (size_t)(end + 1 - line) : strlen (line);
		const char	*word = line;
		while (*word == ' ' || *word == '\t')
			++word;
		if (!strncmp (word, "base_color", 10) && (word[10] == ' ' || word[10] == '\t'))
		{
			float read[3];
			if (sscanf (word + 10, "%f %f %f", &read[0], &read[1], &read[2]) == 3)
			{
				memcpy (base, read, sizeof (base));
				had = true;
			}
		}
		else
		{
			Add (out, line, length);
			if (!end) AddText (out, "\n");
		}
		line = end ? end + 1 : NULL;
	}
	if (had || colour[0] != 1 || colour[1] != 1 || colour[2] != 1)
	{
		char line[128];
		snprintf (line, sizeof (line), "base_color %g %g %g\n", base[0] * colour[0], base[1] * colour[1], base[2] * colour[2]);
		AddText (out, line);
	}
}

static bool WriteFile (const character_files_t *files, const char *path, const void *data, size_t size, char *error, size_t error_size)
{
	return files->write (files->user, path, data, size) ? true : Fail (error, error_size, "%s could not be written", path);
}

/* One mesh of a part: its pictures and materials under the character's name, for each expression it has a face for. */
static bool BuildSkins (const character_t *character, const character_part_t *part, const char *from, const char *to, const character_files_t *files, char *error,
						size_t error_size)
{
	char   path[CHARACTER_PATH * 4];
	size_t size = 0;
	int	   kind = 0;
	snprintf (path, sizeof (path), "%s_00_00", from);
	void *first = ReadPicture (files, path, &size, &kind);
	if (!first) return Fail (error, error_size, "the part %s has no picture %s.png", part->mesh, path);

	/* The colour goes into the pictures themselves where they can be read and written; where they cannot, into the
	 * material, for a renderer that uses materials. */
	const float *colour = EndsWith (from, "_skin") ? character->skin : part->tint;
	const float	 none[3] = {1, 1, 1};
	const bool	 coloured = colour[0] != 1 || colour[1] != 1 || colour[2] != 1;
	size_t		 probe_size = 0;
	void		*probe = coloured && files->tinted ? files->tinted (files->user, first, size, colour, &probe_size) : NULL;
	const bool	 in_pictures = probe != NULL;
	free (probe);
	text_t material = {0};
	snprintf (path, sizeof (path), "%s_00_00.openpbr", from);
	char *own = ReadText (files, path, NULL);
	Material (&material, own, in_pictures ? none : colour);
	if (own) files->release (files->user, own);

	/* A mesh has faces if there is a picture of it for any expression; then it has one for each, its first where
	 * it has no other, so that their numbers are the expressions' numbers. */
	int faces = 1;
	for (int i = 1; i < character->expression_count; ++i)
	{
		size_t other_size;
		int	   other_kind;
		snprintf (path, sizeof (path), "%s.%s", from, character->expressions[i]);
		void *other = ReadPicture (files, path, &other_size, &other_kind);
		if (other)
		{
			faces = character->expression_count;
			files->release (files->user, other);
			break;
		}
	}
	bool done = !material.failed;
	if (!done) Fail (error, error_size, "out of memory");
	for (int i = 0; done && i < faces; ++i)
	{
		void  *picture = first;
		size_t picture_size = size;
		int	   picture_kind = kind;
		if (i)
		{
			snprintf (path, sizeof (path), "%s.%s", from, character->expressions[i]);
			void *other = ReadPicture (files, path, &picture_size, &picture_kind);
			if (other)
				picture = other;
			else
				picture_size = size;
		}
		size_t tinted_size = 0;
		void  *tinted = in_pictures ? files->tinted (files->user, picture, picture_size, colour, &tinted_size) : NULL;
		if (in_pictures && !tinted)
			done = Fail (error, error_size, "a picture of the part %s for %s could not be coloured", part->mesh, character->expressions[i]);
		else
		{
			/* A coloured picture is a PNG, whatever it was made from. */
			snprintf (path, sizeof (path), "%s_%02d_00.%s", to, i, tinted ? "png" : picture_kinds[picture_kind]);
			done = WriteFile (files, path, tinted ? tinted : picture, tinted ? tinted_size : picture_size, error, error_size);
		}
		free (tinted);
		if (picture != first) files->release (files->user, picture);
		snprintf (path, sizeof (path), "%s_%02d_00.openpbr", to, i);
		if (done && material.used)
			done = WriteFile (files, path, material.text, material.used, error, error_size);
		else if (done && files->remove)
			files->remove (files->user, path); /* it has no material now, whatever an earlier build left */
	}
	free (material.text);
	files->release (files->user, first);
	return done;
}

bool Character_Build (const character_t *character, const char *output, const character_files_t *files, char *error, size_t error_size)
{
	if (!IsPath (output)) return Fail (error, error_size, "%s is not a path a character can be built at", output);
	if (!character->part_count) return Fail (error, error_size, "the character has no parts");
	if (!character->skeleton[0]) return Fail (error, error_size, "the character has no skeleton");

	char path[CHARACTER_PATH * 3];
	snprintf (path, sizeof (path), "%s.md5anim", character->skeleton);
	size_t anim_size = 0;
	char  *anim = ReadText (files, path, &anim_size);
	if (!anim) return Fail (error, error_size, "the skeleton's animation %s is not there", path);
	const long anim_joints = Count (anim, "numJoints"), frames = Count (anim, "numFrames");

	text_t meshes = {0};
	char  *joints = NULL; /* the first part's joints: what the rest are held to */
	size_t joints_length = 0;
	long   joint_count = 0;
	int	   mesh_count = 0;
	bool   done = true;
	for (int i = 0; done && i < character->part_count; ++i)
	{
		const character_part_t *part = &character->parts[i];
		snprintf (path, sizeof (path), "%s.md5mesh", part->mesh);
		char *text = ReadText (files, path, NULL);
		if (!text)
		{
			done = Fail (error, error_size, "the part %s is not there", path);
			break;
		}
		size_t		length = 0;
		const char *block = Block (text, "joints", &length);
		if (!block)
			done = Fail (error, error_size, "%s has no joints", path);
		else if (!joints)
		{
			joints = malloc (length + 1);
			if (joints)
			{
				memcpy (joints, block, length);
				joints[length] = 0;
				joints_length = length;
				joint_count = Count (text, "numJoints");
			}
			else
				done = Fail (error, error_size, "out of memory");
		}
		else if (!SameWords (joints, joints_length, block, length))
			done = Fail (error, error_size, "the part %s is not on the same joints as %s", part->mesh, character->parts[0].mesh);

		int			in_part = 0;
		const char *at = text;
		while (done && (block = Block (at, "mesh", &length)) != NULL)
		{
			at = block + length;
			/* The mesh as it is, but for its shader: the character's own name for it. */
			const char *shader = strstr (block, "shader");
			const char *open = shader && shader < at ? strchr (shader, '"') : NULL;
			const char *close = open ? strchr (open + 1, '"') : NULL;
			const size_t shader_length = open && close && close > open ? (size_t)(close - open) - 1 : CHARACTER_PATH;
			if (!open || !close || close >= at || shader_length >= CHARACTER_PATH)
			{
				done = Fail (error, error_size, "a mesh of %s has no shader", path);
				break;
			}
			char from[CHARACTER_PATH], to[CHARACTER_PATH * 2];
			memcpy (from, open + 1, shader_length);
			from[shader_length] = 0;
			if (in_part)
				snprintf (to, sizeof (to), "%s_%s-%d", output, part->slot, in_part + 1);
			else
				snprintf (to, sizeof (to), "%s_%s", output, part->slot);
			if (meshes.used) AddText (&meshes, "\n\n");
			Add (&meshes, block, (size_t)(open + 1 - block));
			AddText (&meshes, to);
			Add (&meshes, close, (size_t)(at - close));
			done = BuildSkins (character, part, from, to, files, error, error_size);
			++in_part;
			++mesh_count;
		}
		if (done && !in_part) done = Fail (error, error_size, "%s has no meshes", path);
		files->release (files->user, text);
	}

	if (done && anim_joints != joint_count)
		done = Fail (error, error_size, "the skeleton %s has %ld joints and the parts have %ld", character->skeleton, anim_joints, joint_count);
	for (int i = 0; done && i < character->motion_count; ++i)
		if (character->motions[i].last >= frames)
			done = Fail (error, error_size, "%s is frame %d, and the skeleton %s has %ld frames", character->motions[i].name, character->motions[i].last, character->skeleton, frames);
	if (done && meshes.failed) done = Fail (error, error_size, "out of memory");
	if (done)
	{
		text_t model = {0};
		char   head[160];
		snprintf (head, sizeof (head), "MD5Version 10\ncommandline \"a character: see its .chr\"\n\nnumJoints %ld\nnumMeshes %d\n\n", joint_count, mesh_count);
		AddText (&model, head);
		Add (&model, joints, joints_length);
		AddText (&model, "\n\n");
		Add (&model, meshes.text, meshes.used);
		AddText (&model, "\n");
		snprintf (path, sizeof (path), "%s.md5mesh", output);
		done = model.failed ? Fail (error, error_size, "out of memory") : WriteFile (files, path, model.text, model.used, error, error_size);
		free (model.text);
	}
	if (done)
	{
		snprintf (path, sizeof (path), "%s.md5anim", output);
		done = WriteFile (files, path, anim, anim_size, error, error_size);
	}
	free (meshes.text);
	free (joints);
	files->release (files->user, anim);
	return done;
}
