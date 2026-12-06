/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What goes with the game from one level into the next. See sv_carry.h. */
#include "quakedef.h"
#include "sv_carry.h"
#include "sv_dialogue.h"
#include "sv_ecs.h"

#define CARRY_NAME 64 /* a kept variable's name, with its terminator */

/* Things carried are lines of text, as they are in a saved game:
 *   story.v "<name>" <value>                      a number of the story
 *   g f <name> <value>                            a float game code keeps
 *   g v <name> <x> <y> <z>                        a vector
 *   g s <name> <text>                             a string, to the end of the line; see Carry_Escape
 *   c <client> <component> "<layout>" <words>     a component a player has
 */
typedef struct
{
	char **lines;
	size_t count;
} carry_list_t;

static struct
{
	carry_list_t  entered; /* what the level that is running was entered with */
	carry_list_t *taking;  /* what is being noted down for the next, while game code is asked for it */
	qboolean	  fresh;   /* the level was entered, not restored from a saved game: what was carried is taken up */
} sv_carry;

static void Carry_Free (carry_list_t *list)
{
	for (size_t i = 0; i < list->count; ++i)
		free (list->lines[i]);
	free (list->lines);
	list->lines = NULL;
	list->count = 0;
}

/* Adds a line, without the newline it may end in. */
static void Carry_Add (carry_list_t *list, const char *line)
{
	size_t length = strlen (line);
	while (length && (line[length - 1] == '\n' || line[length - 1] == '\r'))
		--length;
	char **grown = realloc (list->lines, (list->count + 1) * sizeof (*grown));
	if (grown)
		list->lines = grown;
	char *copy = grown ? malloc (length + 1) : NULL;
	if (!copy)
		return;
	memcpy (copy, line, length);
	copy[length] = 0;
	list->lines[list->count++] = copy;
}
static void Carry_AddLine (void *context, const char *line)
{
	Carry_Add (context, line);
}

/* A string as one line of a saved game's block of notes: no newline in it, and nothing that could end the block. */
static char *Carry_Escape (const char *text)
{
	char *out = malloc (strlen (text) * 2 + 1), *to = out;
	if (!out)
		return NULL;
	for (; *text; ++text)
	{
		const char as = *text == '\\' ? '\\' : *text == '\n' ? 'n' : *text == '\r' ? 'r' : *text == '/' ? 's' : 0;
		if (as)
			*to++ = '\\';
		*to++ = as ? as : *text;
	}
	*to = 0;
	return out;
}
static void Carry_Unescape (char *to, const char *text)
{
	for (; *text; ++text)
	{
		if (*text == '\\' && text[1])
		{
			++text;
			*to++ = *text == 'n' ? '\n' : *text == 'r' ? '\r' : *text == 's' ? '/' : *text;
		}
		else
			*to++ = *text;
	}
	*to = 0;
}

/* The name a builtin was given for a variable: an error if it could not be a line's second word. */
static const char *Carry_NameParm (const char *builtin)
{
	const char *name = G_STRING (OFS_PARM0);
	size_t		length = strlen (name);
	if (!length || length >= CARRY_NAME || strspn (name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != length)
		PR_RunError ("%s: \"%s\" is not a name of letters, digits and underscores, fewer than %d of them", builtin, name, CARRY_NAME);
	return name;
}

/* The value a variable was carried in with, as text, or NULL: for one of another kind too. */
static const char *Carry_Kept (const char *name, char kind)
{
	const size_t length = strlen (name);
	if (!sv_carry.fresh || qcvm != &sv.qcvm)
		return NULL;
	for (size_t i = 0; i < sv_carry.entered.count; ++i)
	{
		const char *line = sv_carry.entered.lines[i];
		if (line[0] == 'g' && line[1] == ' ' && line[2] == kind && line[3] == ' ' && !strncmp (line + 4, name, length) && (line[4 + length] == ' ' || !line[4 + length]))
			return line[4 + length] ? line + 5 + length : line + 4 + length;
	}
	return NULL;
}

/* float persist_get_f (string name, float otherwise) */
void PF_persist_get_f (void)
{
	const char *kept = Carry_Kept (Carry_NameParm ("persist_get_f"), 'f');
	G_FLOAT (OFS_RETURN) = kept ? (float)atof (kept) : G_FLOAT (OFS_PARM1);
}
/* vector persist_get_v (string name, vector otherwise) */
void PF_persist_get_v (void)
{
	const char *kept = Carry_Kept (Carry_NameParm ("persist_get_v"), 'v');
	float		value[3];
	if (!kept || sscanf (kept, "%f %f %f", &value[0], &value[1], &value[2]) != 3)
		memcpy (value, &G_FLOAT (OFS_PARM1), sizeof (value));
	memcpy (&G_FLOAT (OFS_RETURN), value, sizeof (value));
}
/* string persist_get_s (string name, string otherwise) */
void PF_persist_get_s (void)
{
	const char *kept = Carry_Kept (Carry_NameParm ("persist_get_s"), 's');
	if (!kept)
	{
		G_INT (OFS_RETURN) = G_INT (OFS_PARM1);
		return;
	}
	/* The game code's own to keep for as long as it is loaded. */
	char *text;
	G_INT (OFS_RETURN) = PR_AllocString ((int)strlen (kept) + 1, &text);
	Carry_Unescape (text, kept);
}

/* void persist_put_f (string name, float value): heeded while a level is being left, from quiver_persist_save */
void PF_persist_put_f (void)
{
	const char *name = Carry_NameParm ("persist_put_f");
	if (sv_carry.taking)
		Carry_Add (sv_carry.taking, va ("g f %s %.9g", name, G_FLOAT (OFS_PARM1)));
}
/* void persist_put_v (string name, vector value) */
void PF_persist_put_v (void)
{
	const char	*name = Carry_NameParm ("persist_put_v");
	const float *value = &G_FLOAT (OFS_PARM1);
	if (sv_carry.taking)
		Carry_Add (sv_carry.taking, va ("g v %s %.9g %.9g %.9g", name, value[0], value[1], value[2]));
}
/* void persist_put_s (string name, string value) */
void PF_persist_put_s (void)
{
	const char *name = Carry_NameParm ("persist_put_s");
	if (!sv_carry.taking)
		return;
	char *value = Carry_Escape (G_STRING (OFS_PARM1));
	if (!value)
		return;
	const size_t size = strlen (name) + strlen (value) + 8;
	char		*line = malloc (size);
	if (line)
	{
		q_snprintf (line, size, "g s %s %s", name, value);
		Carry_Add (sv_carry.taking, line);
		free (line);
	}
	free (value);
}

typedef struct
{
	carry_list_t *list;
	int			  client;
} carry_player_t;
static void Carry_AddComponent (void *context, const char *line)
{
	const carry_player_t *player = context;
	char				  whole[2048];
	q_snprintf (whole, sizeof (whole), "c %d %s", player->client, line);
	Carry_Add (player->list, whole);
}

void SV_Carry_Take (void)
{
	carry_list_t taken = {0};
	SV_Story_WriteSave (Carry_AddLine, &taken);
	/* The variables: game code gives each of them, if it keeps any. */
	dfunction_t *save = ED_FindFunction ("quiver_persist_save");
	if (save)
	{
		sv_carry.taking = &taken;
		qcvm->argc = 0;
		pr_global_struct->self = pr_global_struct->other = EDICT_TO_PROG (qcvm->edicts);
		PR_ExecuteProgram ((func_t)(save - qcvm->functions));
		sv_carry.taking = NULL;
	}
	/* And what each player has on them. */
	for (int i = 0; i < svs.maxclients; ++i)
	{
		if (!svs.clients[i].active || !svs.clients[i].edict)
			continue;
		carry_player_t player = {&taken, i};
		SV_ECS_WriteCarried ((uint32_t)NUM_FOR_EDICT (svs.clients[i].edict), Carry_AddComponent, &player);
	}
	Carry_Free (&sv_carry.entered);
	sv_carry.entered = taken;
}

void SV_Carry_Clear (void)
{
	Carry_Free (&sv_carry.entered);
}

void SV_Carry_LevelBegins (qboolean restoring)
{
	sv_carry.fresh = !restoring;
	if (restoring)
		return;
	/* The story is as it was when the level was entered: all of it for a level entered now, and what it was before
	 * anything was said or done here for one that is begun again. */
	SV_Story_Clear ();
	for (size_t i = 0; i < sv_carry.entered.count; ++i)
		if (!strncmp (sv_carry.entered.lines[i], "story.v ", 8))
			SV_Story_ReadSave (sv_carry.entered.lines[i] + 8);
}

/* Whether a line is a component of this client's, and where what follows the client's number begins. */
static const char *Carry_PlayerLine (const char *line, int client)
{
	if (line[0] != 'c' || line[1] != ' ')
		return NULL;
	char	  *end;
	const long number = strtol (line + 2, &end, 10);
	return end != line + 2 && *end == ' ' && number == client ? end + 1 : NULL;
}

void SV_Carry_PlayerIsNew (int client)
{
	size_t kept = 0;
	for (size_t i = 0; i < sv_carry.entered.count; ++i)
	{
		if (Carry_PlayerLine (sv_carry.entered.lines[i], client))
			free (sv_carry.entered.lines[i]);
		else
			sv_carry.entered.lines[kept++] = sv_carry.entered.lines[i];
	}
	sv_carry.entered.count = kept;
}

void SV_Carry_PlayerEnters (int client, edict_t *player)
{
	int lost = 0;
	if (!sv_carry.fresh || !player)
		return;
	for (size_t i = 0; i < sv_carry.entered.count; ++i)
	{
		const char *component = Carry_PlayerLine (sv_carry.entered.lines[i], client);
		if (component && !SV_ECS_ReadCarried ((uint32_t)NUM_FOR_EDICT (player), component))
			++lost;
	}
	if (lost)
		Con_Warning ("%d components a player came with could not be given back\n", lost);
}

void SV_Carry_WriteSave (void (*write) (void *context, const char *line), void *context)
{
	for (size_t i = 0; i < sv_carry.entered.count; ++i)
	{
		const size_t size = strlen (sv_carry.entered.lines[i]) + 16;
		char		*line = malloc (size);
		if (!line)
			continue;
		q_snprintf (line, size, "carry.l %s\n", sv_carry.entered.lines[i]);
		write (context, line);
		free (line);
	}
}

void SV_Carry_ReadSave (const char *line)
{
	if (!line)
		return;
	while (*line == ' ')
		++line;
	if (*line)
		Carry_Add (&sv_carry.entered, line);
}

/* carried: what the level that is running was entered with */
static void SV_Carry_f (void)
{
	if (!sv.active)
	{
		Con_Printf ("No game is running\n");
		return;
	}
	for (size_t i = 0; i < sv_carry.entered.count; ++i)
		Con_Printf ("  %s\n", sv_carry.entered.lines[i]);
	Con_Printf ("%d things were carried into this level\n", (int)sv_carry.entered.count);
}

void SV_Carry_Init (void)
{
	Cmd_AddCommand ("carried", SV_Carry_f);
}
