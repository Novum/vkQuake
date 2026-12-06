/* The dialogue files a game ships with are read, each as the game would read it: one that would not be read
 * there is found here, with the line that is wrong. */
#include "dialogue.h"
#include <stdio.h>
#include <stdlib.h>

int main (int argc, char **argv)
{
	int wrong = 0;
	for (int i = 1; i < argc; ++i)
	{
		FILE *file = fopen (argv[i], "rb");
		if (!file)
		{
			printf ("%s: cannot be opened\n", argv[i]);
			++wrong;
			continue;
		}
		fseek (file, 0, SEEK_END);
		const long length = ftell (file);
		rewind (file);
		char *text = malloc ((size_t)length + 1);
		const size_t got = text ? fread (text, 1, (size_t)length, file) : 0;
		fclose (file);
		if (!text || got != (size_t)length)
		{
			printf ("%s: cannot be read\n", argv[i]);
			free (text);
			++wrong;
			continue;
		}
		text[length] = 0;
		char		error[200];
		dialogue_t *dialogue = Dialogue_Parse (text, error, sizeof (error));
		if (!dialogue || !Dialogue_HasNode (dialogue, "start"))
		{
			printf ("%s: %s\n", argv[i], dialogue ? "has no node called 'start', where a talk begins" : error);
			++wrong;
		}
		else
			printf ("%s: %d nodes\n", argv[i], Dialogue_NodeCount (dialogue));
		Dialogue_Free (dialogue);
		free (text);
	}
	puts (wrong ? "FAILED" : "PASS: every dialogue file reads");
	return wrong ? 1 : 0;
}
