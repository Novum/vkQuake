/* Where a starting map's nodes come from: the editor's in-memory override for
 * the playtest's temporary map name, used each time that map starts, and
 * dropped by any other map or by the editor; never for another map's name. */
#include "sv_node_source.h"

#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(cond, ...)                                    \
	do                                                      \
	{                                                       \
		if (!(cond))                                        \
		{                                                   \
			++failures;                                     \
			printf ("FAIL %s:%d: ", __FILE__, __LINE__);    \
			printf (__VA_ARGS__);                           \
			printf ("\n");                                  \
		}                                                   \
	} while (0)

int main (void)
{
	size_t		length = 99;
	const char *text;
	CHECK (!SvNodeSource_ForMap ("e1m1", &length), "nothing set, nothing used");

	char json[] = "{\"version\":2,\"nodes\":[]}";
	CHECK (SvNodeSource_SetOverride ("__quiver_editor_1_1", json, strlen (json)), "set");
	json[2] = 'X'; /* the override has its own copy */
	text = SvNodeSource_ForMap ("__quiver_editor_1_1", &length);
	CHECK (text && length == strlen (json) && text[2] == 'v' && text[length] == 0, "the copy for its map");
	/* a restart of the same map sees it again */
	CHECK (SvNodeSource_ForMap ("__quiver_editor_1_1", &length) == text, "kept for the same map");
	CHECK (SvNodeSource_ForMap ("__quiver_editor_1_1", NULL), "no length wanted");

	/* another map drops it; the playtest's name no longer gets it */
	CHECK (!SvNodeSource_ForMap ("e1m1", &length), "other map: file");
	CHECK (!SvNodeSource_ForMap ("__quiver_editor_1_1", &length), "dropped for good");

	/* a new override replaces the old; the editor clears it */
	CHECK (SvNodeSource_SetOverride ("a", json, strlen (json)), "set a");
	CHECK (SvNodeSource_SetOverride ("b", json, strlen (json)), "set b");
	CHECK (!SvNodeSource_ForMap ("a", &length), "a replaced by b");
	CHECK (SvNodeSource_SetOverride ("b", json, strlen (json)), "set b again");
	SvNodeSource_ClearOverride ();
	CHECK (!SvNodeSource_ForMap ("b", &length), "cleared");

	/* nothing to give clears it, and is not a failure */
	CHECK (SvNodeSource_SetOverride ("c", json, strlen (json)), "set c");
	CHECK (SvNodeSource_SetOverride ("c", NULL, 0) && !SvNodeSource_ForMap ("c", &length), "no text clears");
	CHECK (SvNodeSource_SetOverride (NULL, json, strlen (json)) && !SvNodeSource_ForMap (NULL, &length), "no name");
	CHECK (SvNodeSource_SetOverride ("", json, strlen (json)) && !SvNodeSource_ForMap ("", &length), "empty name");

	if (failures) printf ("%d failure(s)\n", failures);
	else printf ("node source: ok\n");
	return failures ? 1 : 0;
}
