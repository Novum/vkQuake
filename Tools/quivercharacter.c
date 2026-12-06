/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Builds characters outside the game: quivercharacter GAME_DIR characters/NAME...
 * Each characters/NAME.chr in the game folder is read with its parts, and the model is written beside it.
 * See Quake/character.h and docs/characters.md. */
#include "character.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define make_folder(path) _mkdir (path)
#else
#define make_folder(path) mkdir (path, 0777)
#endif

static void *file_read (void *user, const char *path, size_t *size)
{
	char name[2048];
	snprintf (name, sizeof (name), "%s/%s", (const char *)user, path);
	FILE *file = fopen (name, "rb");
	if (!file) return NULL;
	fseek (file, 0, SEEK_END);
	const long length = ftell (file);
	fseek (file, 0, SEEK_SET);
	char *data = length >= 0 ? malloc ((size_t)length + 1) : NULL;
	if (data && fread (data, 1, (size_t)length, file) != (size_t)length)
	{
		free (data);
		data = NULL;
	}
	fclose (file);
	if (data)
	{
		data[length] = 0;
		if (size) *size = (size_t)length;
	}
	return data;
}

static void file_release (void *user, void *data)
{
	(void)user;
	free (data);
}

static bool file_write (void *user, const char *path, const void *data, size_t size)
{
	char name[2048];
	snprintf (name, sizeof (name), "%s/%s", (const char *)user, path);
	/* The folders on the way to it. */
	for (char *slash = name + strlen ((const char *)user) + 1; (slash = strchr (slash, '/')) != NULL; ++slash)
	{
		*slash = 0;
		if (make_folder (name) && errno != EEXIST) return false;
		*slash = '/';
	}
	FILE *file = fopen (name, "wb");
	if (!file) return false;
	const bool wrote = fwrite (data, 1, size, file) == size;
	return fclose (file) == 0 && wrote;
}

static void file_remove (void *user, const char *path)
{
	char name[2048];
	snprintf (name, sizeof (name), "%s/%s", (const char *)user, path);
	remove (name);
}

int main (int argc, char **argv)
{
	if (argc < 3)
	{
		fprintf (stderr, "usage: quivercharacter GAME_DIR characters/NAME...\n");
		return 2;
	}
	const character_files_t files = {file_read, file_release, file_write, argv[1], Character_Tinted, file_remove};
	static character_t		character;
	for (int i = 2; i < argc; ++i)
	{
		char error[512] = "";
		if (!Character_Load (&character, argv[i], &files, error, sizeof (error)) || !Character_Build (&character, argv[i], &files, error, sizeof (error)))
		{
			fprintf (stderr, "%s: %s\n", argv[i], error);
			return 1;
		}
		printf ("%s: %d parts, %d expressions, %d poses and animations\n", argv[i], character.part_count, character.expression_count, character.motion_count);
	}
	return 0;
}
