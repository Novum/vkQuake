/* SPDX-License-Identifier: GPL-2.0-or-later */
/* animgraphc: compiles an animation graph's text (.mdxgraph) to the binary the engine ships (.mdxgraphc), with the
 * compiler the engine uses when it loads a .mdxgraph itself. See docs/animgraph.md.
 *
 *   animgraphc graph.mdxgraph [out.mdxgraphc]     (out: the same name, .mdxgraphc)
 *   animgraphc -c graph.mdxgraph ...              (check only: say what each has, write nothing)
 */
#include "animgraph.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *Load (const char *path)
{
	FILE *f = fopen (path, "rb");
	if (!f) return NULL;
	fseek (f, 0, SEEK_END);
	const long size = ftell (f);
	fseek (f, 0, SEEK_SET);
	char *text = size >= 0 ? calloc (1, (size_t)size + 1) : NULL;
	if (text && fread (text, 1, (size_t)size, f) != (size_t)size)
	{
		free (text);
		text = NULL;
	}
	fclose (f);
	return text;
}

static int Compile (const char *in, const char *out)
{
	char *text = Load (in);
	if (!text)
	{
		fprintf (stderr, "%s: cannot read it\n", in);
		return 0;
	}
	uint8_t *bytes;
	size_t	 size;
	char	 why[256];
	const int ok = AnimGraph_Compile (text, &bytes, &size, why, sizeof (why));
	free (text);
	if (!ok)
	{
		/* "line N: why" as file:N: why, as compilers say it */
		const char *rest = !strncmp (why, "line ", 5) ? why + 5 : why;
		fprintf (stderr, "%s:%s\n", in, rest);
		return 0;
	}
	animgraph_def_t *d = AnimGraph_Read (bytes, size, why, sizeof (why));
	if (d)
	{
		printf ("%s: graph %s: %d parameters, %d values, %d pose nodes, %d clips, %d masks, %d machines, %d states, %d transitions; %zu bytes\n",
			in, d->name, d->numparams, d->numvalues, d->numposes, d->numclips, d->nummasks, d->nummachines, d->numstates, d->numtrans, size);
		AnimGraph_FreeDef (d);
	}
	int written = 1;
	if (out)
	{
		FILE *f = fopen (out, "wb");
		written = f && fwrite (bytes, 1, size, f) == size;
		if (f && fclose (f)) written = 0;
		if (!written) fprintf (stderr, "%s: cannot write it\n", out);
	}
	free (bytes);
	return written;
}

int main (int argc, char **argv)
{
	if (argc < 2 || !strcmp (argv[1], "-h") || !strcmp (argv[1], "--help"))
	{
		fprintf (stderr, "usage: animgraphc graph.mdxgraph [out.mdxgraphc]\n       animgraphc -c graph.mdxgraph...  (check only)\n");
		return 2;
	}
	if (!strcmp (argv[1], "-c"))
	{
		int bad = 0;
		for (int i = 2; i < argc; ++i)
			bad |= !Compile (argv[i], NULL);
		return bad;
	}
	char out[4096];
	if (argc > 2)
		snprintf (out, sizeof (out), "%s", argv[2]);
	else
	{
		snprintf (out, sizeof (out), "%s", argv[1]);
		char *dot = strrchr (out, '.');
		char *slash = strrchr (out, '/');
		if (dot && (!slash || dot > slash)) *dot = 0;
		strncat (out, ".mdxgraphc", sizeof (out) - strlen (out) - 1);
	}
	return Compile (argv[1], out) ? 0 : 1;
}
