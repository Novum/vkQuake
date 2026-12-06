/* Talk on the server. See sv_dialogue.h and docs/dialogue.md. */
#include "quakedef.h"
#include "sv_dialogue.h"
#include "sv_character.h"

#define STORY_MOST	  1024
#define STORY_NAME	  48
#define TALKERS_MOST  16
/* A line is on show this long at least before a press goes on from it: a press held from the last one is not a press. */
#define LINE_AT_LEAST 0.2

typedef struct
{
	char  name[STORY_NAME];
	float value;
} story_number_t;

typedef struct
{
	dialogue_t	  *dialogue;
	dialogue_run_t run;
	char		   file[64];
	int			   player, with;  /* entities, by number */
	int			   serial;
	double		   shown_at, replies_at;
	qboolean	   all_at_once, pressed, ending;
} talker_t;

/* Goes up whenever a talk begins or is over: game code told of something may end the talk it is told from, or begin another. */
static unsigned sv_talk_changes;

static struct
{
	story_number_t numbers[STORY_MOST];
	int			   number_count;
	talker_t	   talkers[TALKERS_MOST];
} sv_talk;

/* ---- what is remembered ---- */

static story_number_t *SV_Story_Find (const char *name)
{
	for (int i = 0; i < sv_talk.number_count; ++i)
		if (!strcmp (sv_talk.numbers[i].name, name)) return &sv_talk.numbers[i];
	return NULL;
}

float SV_Story_Get (const char *name)
{
	const story_number_t *number = name ? SV_Story_Find (name) : NULL;
	return number ? number->value : 0;
}

void SV_Story_Set (const char *name, float value)
{
	if (!name || !name[0] || strlen (name) >= STORY_NAME || !isfinite (value)) return;
	story_number_t *number = SV_Story_Find (name);
	if (!number)
	{
		if (sv_talk.number_count >= STORY_MOST)
		{
			Con_Warning ("the game remembers %d numbers already; '%s' is not remembered\n", STORY_MOST, name);
			return;
		}
		number = &sv_talk.numbers[sv_talk.number_count++];
		q_strlcpy (number->name, name, sizeof (number->name));
	}
	number->value = value;
}

void SV_Story_Clear (void)
{
	sv_talk.number_count = 0;
}

/* A saved game has a line for each number: story.v "name" value */
void SV_Story_WriteSave (void (*write) (void *context, const char *line), void *context)
{
	for (int i = 0; i < sv_talk.number_count; ++i)
	{
		char line[STORY_NAME + 64];
		q_snprintf (line, sizeof (line), "story.v \"%s\" %.9g\n", sv_talk.numbers[i].name, sv_talk.numbers[i].value);
		write (context, line);
	}
}

void SV_Story_ReadSave (const char *line)
{
	char name[STORY_NAME * 2];
	line = COM_Parse (line);
	if (!line) return;
	q_strlcpy (name, com_token, sizeof (name));
	line = COM_Parse (line);
	if (line) SV_Story_Set (name, (float)atof (com_token));
}

/* ---- who is talking ---- */

static talker_t *SV_Dialogue_Talker (int player)
{
	for (int i = 0; i < TALKERS_MOST; ++i)
		if (sv_talk.talkers[i].dialogue && sv_talk.talkers[i].player == player) return &sv_talk.talkers[i];
	return NULL;
}

/* Game code is told: the function quiver_on_<name>, if the game has one, with the player as self and whom they talk with as other. */
static void SV_Dialogue_Tell (const talker_t *talker, const char *name)
{
	if (!sv.active || qcvm != &sv.qcvm) return;
	char function[96];
	q_snprintf (function, sizeof (function), "quiver_on_%s", name);
	dfunction_t *found = ED_FindFunction (function);
	if (!found) return;
	float	  saved_globals[OFS_PARM7 + 3 - OFS_RETURN];
	const int saved_self = pr_global_struct->self, saved_other = pr_global_struct->other, saved_argc = qcvm->argc;
	memcpy (saved_globals, &qcvm->globals[OFS_RETURN], sizeof (saved_globals));
	pr_global_struct->self = EDICT_TO_PROG (EDICT_NUM (talker->player));
	pr_global_struct->other = EDICT_TO_PROG (EDICT_NUM (talker->with > 0 && talker->with < qcvm->num_edicts ? talker->with : 0));
	pr_global_struct->time = (float)qcvm->time;
	qcvm->argc = 0;
	PR_ExecuteProgram ((func_t)(found - qcvm->functions));
	memcpy (&qcvm->globals[OFS_RETURN], saved_globals, sizeof (saved_globals));
	qcvm->argc = saved_argc;
	pr_global_struct->self = saved_self;
	pr_global_struct->other = saved_other;
}

static float SV_Dialogue_Get (void *user, const char *name)
{
	(void)user;
	return SV_Story_Get (name);
}

static void SV_Dialogue_Set (void *user, const char *name, float value)
{
	(void)user;
	SV_Story_Set (name, value);
}

static void SV_Dialogue_Event (void *user, const char *name)
{
	SV_Dialogue_Tell ((const talker_t *)user, name);
}

static void SV_Dialogue_Shown (talker_t *talker)
{
	++talker->serial;
	talker->all_at_once = false;
	if (talker->run.state == DIALOGUE_REPLIES) talker->replies_at = realtime;
	else
	{
		talker->shown_at = realtime;
		/* How the line's speaker is to look, if the file says: whoever the player talks with takes it up. */
		const char *marks = Dialogue_Marks (&talker->run);
		if (marks[0] && talker->with > 0 && talker->with < qcvm->num_edicts) SV_Character_TellAll (EDICT_NUM (talker->with), marks);
	}
}

/* The talk is over: the game is told, and the file is let go. */
static void SV_Dialogue_Finish (talker_t *talker)
{
	if (!talker->dialogue || talker->ending) return;
	talker->ending = true;
	SV_Dialogue_Tell (talker, "dialogue_end");
	Dialogue_Free (talker->dialogue);
	memset (talker, 0, sizeof (*talker));
	++sv_talk_changes;
}

/* After anything that may have moved the talk on: it is shown anew, or it is over. */
static void SV_Dialogue_Moved (talker_t *talker)
{
	if (talker->run.state == DIALOGUE_OVER || !talker->run.dialogue) SV_Dialogue_Finish (talker);
	else
		SV_Dialogue_Shown (talker);
}

static qboolean SV_Dialogue_Start (int player, int with, const char *file, const char *node)
{
	if (!sv.active || player < 1 || player >= qcvm->num_edicts || !file || !file[0] || strlen (file) >= sizeof (sv_talk.talkers[0].file) || strstr (file, "..") || strpbrk (file, ":\\"))
		return false;
	talker_t *talker = SV_Dialogue_Talker (player);
	if (talker) SV_Dialogue_Finish (talker);
	talker = NULL;
	for (int i = 0; i < TALKERS_MOST && !talker; ++i)
		if (!sv_talk.talkers[i].dialogue) talker = &sv_talk.talkers[i];
	if (!talker) return false;
	/* The file is read each time a talk begins: a writer changes a line and hears it the next time they ask. */
	char path[MAX_QPATH];
	q_snprintf (path, sizeof (path), "dialogue/%s.dlg", file);
	byte *text = COM_LoadFile (path, NULL);
	if (!text)
	{
		Con_Warning ("no dialogue file %s\n", path);
		return false;
	}
	char		error[192];
	dialogue_t *dialogue = Dialogue_Parse ((const char *)text, error, sizeof (error));
	Mem_Free (text);
	if (!dialogue)
	{
		Con_Warning ("%s, %s\n", path, error);
		return false;
	}
	memset (talker, 0, sizeof (*talker));
	talker->dialogue = dialogue;
	talker->player = player;
	talker->with = with;
	q_strlcpy (talker->file, file, sizeof (talker->file));
	const dialogue_host_t host = {SV_Dialogue_Get, SV_Dialogue_Set, SV_Dialogue_Event, talker};
	/* A press that is down as the talk begins is the press that began it. */
	talker->pressed = true;
	const unsigned began = ++sv_talk_changes;
	SV_Dialogue_Tell (talker, "dialogue_start");
	if (sv_talk_changes != began) return false; /* the game ended it on being told it had begun */
	if (!Dialogue_Begin (&talker->run, dialogue, node && node[0] ? node : "start", &host))
	{
		Con_Warning ("%s has no node called '%s'\n", path, node && node[0] ? node : "start");
		Dialogue_Free (dialogue);
		memset (talker, 0, sizeof (*talker));
		++sv_talk_changes;
		return false;
	}
	if (sv_talk_changes == began) SV_Dialogue_Moved (talker);
	return true;
}

void SV_Dialogue_Reset (void)
{
	for (int i = 0; i < TALKERS_MOST; ++i)
	{
		Dialogue_Free (sv_talk.talkers[i].dialogue);
		memset (&sv_talk.talkers[i], 0, sizeof (sv_talk.talkers[i]));
	}
}

static void SV_Dialogue_Next (talker_t *talker)
{
	if (talker->run.state != DIALOGUE_LINE) return;
	/* The first press has the rest of the line shown; the next goes on. */
	char text[DIALOGUE_TEXT];
	if (!talker->all_at_once && Dialogue_Line (&talker->run, NULL, NULL, text, NULL) && (realtime - talker->shown_at) * DIALOGUE_LETTERS_A_SECOND < (double)strlen (text))
	{
		talker->all_at_once = true;
		return;
	}
	const unsigned before = sv_talk_changes;
	Dialogue_Advance (&talker->run);
	if (sv_talk_changes == before) SV_Dialogue_Moved (talker);
}

static void SV_Dialogue_Answer (talker_t *talker, int reply)
{
	const unsigned before = sv_talk_changes;
	if (talker->run.state == DIALOGUE_REPLIES && Dialogue_Reply (&talker->run, reply) && sv_talk_changes == before) SV_Dialogue_Moved (talker);
}

void SV_Dialogue_Tick (void)
{
	if (!sv.active || qcvm != &sv.qcvm) return;
	for (int i = 0; i < TALKERS_MOST; ++i)
	{
		talker_t *talker = &sv_talk.talkers[i];
		if (!talker->dialogue) continue;
		edict_t *player = talker->player < qcvm->num_edicts ? EDICT_NUM (talker->player) : NULL;
		edict_t *with = talker->with > 0 && talker->with < qcvm->num_edicts ? EDICT_NUM (talker->with) : NULL;
		/* Whoever is spoken with has gone, or the player has, or has died. */
		if (!player || player->free || (talker->with > 0 && (!with || with->free)) || player->v.deadflag != 0)
		{
			SV_Dialogue_Finish (talker);
			continue;
		}
		/* A player who is talking stands where they are. */
		player->v.velocity[0] = player->v.velocity[1] = 0;
		/* The number keys answer; use, fire or jump goes on. What was pressed is used up here and the game's code does
		 * not see it: a number is not also a weapon chosen, and going on is not also a shot or a jump. */
		const int	   number = (int)player->v.impulse;
		const qboolean use = talker->player >= 1 && talker->player <= svs.maxclients && (svs.clients[talker->player - 1].stance.buttons & 4);
		const qboolean down = use || player->v.button0 > 0 || player->v.button2 > 0;
		player->v.impulse = 0;
		player->v.button0 = player->v.button1 = player->v.button2 = 0;
		if (number >= 1 && number <= DIALOGUE_MOST_REPLIES && talker->run.state == DIALOGUE_REPLIES && realtime - talker->replies_at > LINE_AT_LEAST)
		{
			SV_Dialogue_Answer (talker, number - 1);
			if (!talker->dialogue || talker->player != (int)NUM_FOR_EDICT (player)) continue;
		}
		else if (down && !talker->pressed && realtime - talker->shown_at > LINE_AT_LEAST)
			SV_Dialogue_Next (talker);
		if (talker->dialogue) talker->pressed = down;
	}
}

qboolean SV_Dialogue_Talking (int player)
{
	return sv.active && SV_Dialogue_Talker (player) != NULL;
}

qboolean SV_Dialogue_View (int player, dialogue_view_t *view)
{
	const talker_t *talker = sv.active ? SV_Dialogue_Talker (player) : NULL;
	if (!talker || !view) return false;
	memset (view, 0, sizeof (*view));
	const char *speaker = "";
	if (!Dialogue_Line (&talker->run, &speaker, view->colour, view->text, &view->glitch))
	{
		view->colour[0] = view->colour[1] = view->colour[2] = 1;
		view->text[0] = 0;
	}
	q_strlcpy (view->speaker, speaker, sizeof (view->speaker));
	view->serial = talker->serial;
	view->shown_for = (float)(realtime - talker->shown_at);
	view->all_at_once = talker->all_at_once || talker->run.state == DIALOGUE_REPLIES;
	view->replies_for = (float)(realtime - talker->replies_at);
	if (talker->run.state == DIALOGUE_REPLIES)
		for (int i = 0; i < talker->run.reply_count && i < DIALOGUE_MOST_REPLIES; ++i)
			if (Dialogue_ReplyText (&talker->run, i, view->replies[view->reply_count], view->turned[view->reply_count])) ++view->reply_count;
	return true;
}

/* ---- for game code ---- */

/* float dialogue_start (entity player, entity with, string file, string node): 1 if the talk began */
void PF_dialogue_start (void)
{
	G_FLOAT (OFS_RETURN) = SV_Dialogue_Start (G_EDICTNUM (OFS_PARM0), G_EDICTNUM (OFS_PARM1), G_STRING (OFS_PARM2), G_STRING (OFS_PARM3));
}

/* float dialogue_active (entity player) */
void PF_dialogue_active (void)
{
	G_FLOAT (OFS_RETURN) = SV_Dialogue_Talker (G_EDICTNUM (OFS_PARM0)) != NULL;
}

/* void dialogue_end (entity player) */
void PF_dialogue_end (void)
{
	talker_t *talker = SV_Dialogue_Talker (G_EDICTNUM (OFS_PARM0));
	if (talker)
	{
		/* Whatever was running this talk is to see that it is over when it gets the game's answer back. */
		Dialogue_End (&talker->run);
		SV_Dialogue_Finish (talker);
	}
}

/* float story_get (string name) */
void PF_story_get (void)
{
	G_FLOAT (OFS_RETURN) = SV_Story_Get (G_STRING (OFS_PARM0));
}

/* void story_set (string name, float value) */
void PF_story_set (void)
{
	SV_Story_Set (G_STRING (OFS_PARM0), G_FLOAT (OFS_PARM1));
}

/* ---- at the console ---- */

/* story: what is remembered. story <name>: one number. story <name> <value>: remember it. */
static void SV_Story_f (void)
{
	if (Cmd_Argc () >= 3)
	{
		SV_Story_Set (Cmd_Argv (1), (float)atof (Cmd_Argv (2)));
		return;
	}
	if (Cmd_Argc () == 2)
	{
		Con_Printf ("%s is %g\n", Cmd_Argv (1), SV_Story_Get (Cmd_Argv (1)));
		return;
	}
	Con_Printf ("The game remembers %d numbers\n", sv_talk.number_count);
	for (int i = 0; i < sv_talk.number_count; ++i)
		Con_Printf ("  %s %g\n", sv_talk.numbers[i].name, sv_talk.numbers[i].value);
}

/* dialogue <file> [node] [entity]: the first player talks, with that entity or with nobody.
 * dialogue: says what is on show. dialogue next, dialogue reply <n>, dialogue end: as the keys do. */
static void SV_Dialogue_f (void)
{
	if (!sv.active)
	{
		Con_Printf ("no server is running\n");
		return;
	}
	/* Game code may be told of what is done here: this is run as the server's game code is. */
	const qboolean switched = qcvm == NULL;
	if (switched) PR_SwitchQCVM (&sv.qcvm);
	else if (qcvm != &sv.qcvm)
		return;
	talker_t   *talker = SV_Dialogue_Talker (1);
	const char *first = Cmd_Argc () >= 2 ? Cmd_Argv (1) : "";
	if (!strcmp (first, "next"))
	{
		if (talker)
		{
			talker->all_at_once = true;
			SV_Dialogue_Next (talker);
		}
	}
	else if (!strcmp (first, "reply"))
	{
		if (talker) SV_Dialogue_Answer (talker, atoi (Cmd_Argv (2)) - 1);
	}
	else if (!strcmp (first, "end"))
	{
		if (talker)
		{
			Dialogue_End (&talker->run);
			SV_Dialogue_Finish (talker);
		}
	}
	else if (first[0])
	{
		if (!SV_Dialogue_Start (1, Cmd_Argc () >= 4 ? atoi (Cmd_Argv (3)) : 0, first, Cmd_Argc () >= 3 ? Cmd_Argv (2) : "start")) Con_Printf ("the talk did not begin\n");
	}
	dialogue_view_t view;
	if (SV_Dialogue_View (1, &view))
	{
		Con_Printf ("Dialogue: %s%s: %s\n", view.speaker, view.glitch ? " (wrong)" : "", view.text);
		for (int i = 0; i < view.reply_count; ++i)
			Con_Printf ("  %d. %s%s%s\n", i + 1, view.replies[i], view.turned[i][0] ? " ~> " : "", view.turned[i]);
	}
	else
		Con_Printf ("Dialogue: nobody is talking\n");
	if (switched) PR_SwitchQCVM (NULL);
}

void SV_Dialogue_Init (void)
{
	Cmd_AddCommand ("story", SV_Story_f);
	Cmd_AddCommand ("dialogue", SV_Dialogue_f);
}
