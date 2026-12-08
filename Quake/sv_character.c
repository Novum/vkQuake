/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Characters on the server. See sv_character.h. */
#include "quakedef.h"
#include "sv_character.h"
#include <float.h>

#define KNOWN_MOST	32
#define MOVING_MOST 256

typedef struct
{
	char		path[MAX_QPATH]; /* the model's, without its ending */
	qboolean	found;
	character_t character;
} known_t;

typedef struct
{
	int	   entity; /* 0: nobody */
	char   name[CHARACTER_NAME];
	int	   first, last;
	float  rate;
	qboolean loop;
	double began; /* by the level's clock */
} moving_t;

static struct
{
	known_t *known; /* allocated when first needed: a character is not small */
	int		 known_count;
	moving_t moving[MOVING_MOST];
	/* Lines of a saved game, kept until the level's clock and entities are there to put them back with. */
	char  **saved;
	size_t	num_saved;
} sv_chr;

/* ---- files ---- */

static void *SV_Character_Read (void *user, const char *path, size_t *size)
{
	byte *data = COM_LoadFile (path, NULL);
	if (data && size) *size = (size_t)com_filesize;
	return data;
}
static void SV_Character_Release (void *user, void *data)
{
	Mem_Free (data);
}
static bool SV_Character_Write (void *user, const char *path, const void *data, size_t size)
{
	char name[MAX_OSPATH];
	if (q_snprintf (name, sizeof (name), "%s/%s", com_gamedir, path) >= (int)sizeof (name)) return false;
	/* The folders on the way to it. */
	for (char *slash = name + strlen (com_gamedir) + 1; (slash = strchr (slash, '/')) != NULL; ++slash)
	{
		*slash = 0;
		Sys_mkdir (name);
		*slash = '/';
	}
	FILE *file = Sys_fopen (name, "wb");
	if (!file) return false;
	const bool wrote = fwrite (data, 1, size, file) == size;
	return fclose (file) == 0 && wrote;
}
static void SV_Character_Remove (void *user, const char *path)
{
	char name[MAX_OSPATH];
	if (q_snprintf (name, sizeof (name), "%s/%s", com_gamedir, path) < (int)sizeof (name)) Sys_remove (name);
}
const character_files_t *SV_Character_Files (void)
{
	static const character_files_t files = {SV_Character_Read, SV_Character_Release, SV_Character_Write, NULL, Character_Tinted, SV_Character_Remove};
	return &files;
}

/* ---- who is a character ---- */

/* The character an entity's model was built from, or NULL: read the first time it is asked for in a level. */
static const character_t *SV_Character_Of (edict_t *entity)
{
	char		path[MAX_QPATH];
	const char *model = entity && !entity->free ? PR_GetString (entity->v.model) : "";
	const char *ending = strrchr (model, '.');
	if (!ending || q_strcasecmp (ending, ".md5mesh") || (size_t)(ending - model) >= sizeof (path)) return NULL;
	memcpy (path, model, (size_t)(ending - model));
	path[ending - model] = 0;
	for (int i = 0; i < sv_chr.known_count; ++i)
		if (!strcmp (sv_chr.known[i].path, path)) return sv_chr.known[i].found ? &sv_chr.known[i].character : NULL;
	if (!sv_chr.known) sv_chr.known = Mem_Alloc (KNOWN_MOST * sizeof (*sv_chr.known));
	if (sv_chr.known_count == KNOWN_MOST) return NULL;
	known_t *known = &sv_chr.known[sv_chr.known_count++];
	char	 error[256] = "";
	q_strlcpy (known->path, path, sizeof (known->path));
	known->found = Character_Load (&known->character, path, SV_Character_Files (), error, sizeof (error));
	/* A model with no .chr beside it is only a model. One with a .chr that cannot be read is a mistake. */
	if (!known->found && !strstr (error, "is not there")) Con_Warning ("%s\n", error);
	return known->found ? &known->character : NULL;
}

static moving_t *SV_Character_Moving (int entity, qboolean make)
{
	moving_t *spare = NULL;
	for (int i = 0; i < MOVING_MOST; ++i)
	{
		if (sv_chr.moving[i].entity == entity) return &sv_chr.moving[i];
		if (!sv_chr.moving[i].entity && !spare) spare = &sv_chr.moving[i];
	}
	return make ? spare : NULL;
}

static void SV_Character_Move (edict_t *entity, const character_motion_t *motion, double began)
{
	const int number = NUM_FOR_EDICT (entity);
	moving_t *moving = SV_Character_Moving (number, motion->last > motion->first);
	if (motion->last == motion->first || !moving)
	{
		/* A pose: it is taken up and held. */
		if (moving) moving->entity = 0;
		entity->v.frame = (float)motion->first;
		return;
	}
	moving->entity = number;
	q_strlcpy (moving->name, motion->name, sizeof (moving->name));
	moving->first = motion->first;
	moving->last = motion->last;
	moving->rate = motion->rate;
	moving->loop = motion->loop;
	moving->began = began;
	entity->v.frame = (float)motion->first;
}

qboolean SV_Character_Tell (edict_t *entity, const char *name)
{
	const character_t *character = SV_Character_Of (entity);
	if (!character || !name || !name[0]) return false;
	const int expression = Character_Expression (character, name);
	if (expression >= 0)
	{
		entity->v.skin = (float)expression;
		return true;
	}
	const character_motion_t *motion = Character_Motion (character, name);
	if (!motion) return false;
	SV_Character_Move (entity, motion, qcvm->time);
	return true;
}

void SV_Character_TellAll (edict_t *entity, const char *names)
{
	char name[CHARACTER_NAME];
	while (names && *names)
	{
		while (*names == ' ' || *names == ',' || *names == '\t')
			++names;
		size_t length = strcspn (names, " ,\t");
		if (!length) break;
		if (length < sizeof (name))
		{
			memcpy (name, names, length);
			name[length] = 0;
			if (!SV_Character_Tell (entity, name))
				Con_DPrintf ("entity %d has no pose, animation or expression called %s\n", (int)NUM_FOR_EDICT (entity), name);
		}
		names += length;
	}
}

void SV_Character_Tick (void)
{
	/* What a saved game held goes back now that the entities and the clock are as they were saved. */
	for (size_t i = 0; i < sv_chr.num_saved; ++i)
	{
		const char *text = COM_Parse (sv_chr.saved[i]);
		const int	number = text ? atoi (com_token) : 0;
		char		name[CHARACTER_NAME] = "";
		text = text ? COM_Parse (text) : NULL;
		if (text) q_strlcpy (name, com_token, sizeof (name));
		text = text ? COM_Parse (text) : NULL;
		const double	   along = text ? atof (com_token) : 0;
		edict_t			  *entity = number > 0 && number < qcvm->num_edicts ? EDICT_NUM (number) : NULL;
		const character_t *character = entity ? SV_Character_Of (entity) : NULL;
		const character_motion_t *motion = character ? Character_Motion (character, name) : NULL;
		if (motion) SV_Character_Move (entity, motion, qcvm->time - along);
		free (sv_chr.saved[i]);
	}
	free (sv_chr.saved);
	sv_chr.saved = NULL;
	sv_chr.num_saved = 0;

	for (int i = 0; i < MOVING_MOST; ++i)
	{
		moving_t *moving = &sv_chr.moving[i];
		if (!moving->entity) continue;
		edict_t *entity = moving->entity < qcvm->num_edicts ? EDICT_NUM (moving->entity) : NULL;
		if (!entity || entity->free)
		{
			moving->entity = 0;
			continue;
		}
		const int count = moving->last - moving->first + 1;
		int		  frame = (int)((qcvm->time - moving->began) * moving->rate);
		if (frame < 0) frame = 0;
		if (moving->loop)
			frame %= count;
		else if (frame >= count)
		{
			/* It has run its length: its last frame is held. */
			frame = count - 1;
			moving->entity = 0;
		}
		entity->v.frame = (float)(moving->first + frame);
	}
}

void SV_Character_Reset (void)
{
	memset (sv_chr.moving, 0, sizeof (sv_chr.moving));
	sv_chr.known_count = 0;
	for (size_t i = 0; i < sv_chr.num_saved; ++i)
		free (sv_chr.saved[i]);
	free (sv_chr.saved);
	sv_chr.saved = NULL;
	sv_chr.num_saved = 0;
}

void SV_Character_WriteSave (void (*write) (void *context, const char *line), void *context)
{
	for (int i = 0; i < MOVING_MOST; ++i)
	{
		const moving_t *moving = &sv_chr.moving[i];
		char			line[CHARACTER_NAME + 64];
		if (!moving->entity) continue;
		q_snprintf (line, sizeof (line), "chr.m %d %s %.4f\n", moving->entity, moving->name, sv.qcvm.time - moving->began);
		write (context, line);
	}
}

void SV_Character_ReadSave (const char *line)
{
	char **grown = realloc (sv_chr.saved, (sv_chr.num_saved + 1) * sizeof (*grown));
	if (grown) sv_chr.saved = grown;
	char *copy = grown ? strdup (line) : NULL;
	if (copy) sv_chr.saved[sv_chr.num_saved++] = copy;
}

/* ---- placed by a map ---- */

qboolean SV_Character_Spawn (edict_t *self)
{
	if (strcmp (PR_GetString (self->v.classname), "quiver_character")) return false;
	const char *name = PR_GetString (self->v.model);
	/* A file that is not there is not precached: a client told of a model it cannot find gives the whole map up. */
	const int	index = name[0] > ' ' && COM_FileExists (name, NULL) ? SV_Precache_Model (name) : 0;
	qmodel_t   *model = index > 0 ? sv.models[index] : NULL;
	if (!model || model->type != mod_alias)
	{
		Con_Warning ("quiver_character at %g %g %g: %s\n", self->v.origin[0], self->v.origin[1], self->v.origin[2],
			!name[0] ? "it has no model" : va ("%s is not a model that can be one", name));
		ED_Free (self);
		return true;
	}
	self->v.modelindex = index;
	self->v.movetype = MOVETYPE_NONE;
	self->v.solid = self->nocollision ? SOLID_NOT : SOLID_BBOX;
	/* Its size as it is drawn: scale travels to the client in sixteenths, from one to 255 of them. */
	eval_t	   *scale = GetEdictFieldValue (self, qcvm->extfields.scale);
	const float asked = scale ? scale->_float : 0;
	const float drawn = ENTSCALE_DECODE (ENTSCALE_ENCODE (asked));
	if (asked && fabsf (asked - drawn) > 1e-4f) Con_Warning ("quiver_character %s: scale %g is drawn as %g (sixteenths, up to 15.9375)\n", name, asked, drawn);
	if (scale) scale->_float = drawn;
	/* The box that holds the model turned as the renderer turns it: yaw, then pitch the other way, then roll. */
	const float pitch = DEG2RAD (-self->v.angles[0]), yaw = DEG2RAD (self->v.angles[1]), roll = DEG2RAD (self->v.angles[2]);
	vec3_t		mins = {FLT_MAX, FLT_MAX, FLT_MAX}, maxs = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
	for (int corner = 0; corner < 8; ++corner)
	{
		const float x = (corner & 1 ? model->maxs[0] : model->mins[0]) * drawn, y = (corner & 2 ? model->maxs[1] : model->mins[1]) * drawn,
					z = (corner & 4 ? model->maxs[2] : model->mins[2]) * drawn;
		const float ry = cosf (roll) * y - sinf (roll) * z, rz = sinf (roll) * y + cosf (roll) * z;
		const float px = cosf (pitch) * x + sinf (pitch) * rz, pz = -sinf (pitch) * x + cosf (pitch) * rz;
		const float at[3] = {cosf (yaw) * px - sinf (yaw) * ry, sinf (yaw) * px + cosf (yaw) * ry, pz};
		for (int axis = 0; axis < 3; ++axis)
		{
			mins[axis] = q_min (mins[axis], at[axis]);
			maxs[axis] = q_max (maxs[axis], at[axis]);
		}
	}
	for (int axis = 0; axis < 3; ++axis)
		if (!isfinite (mins[axis]) || !isfinite (maxs[axis]) || mins[axis] > maxs[axis]) mins[axis] = maxs[axis] = 0;
	SetMinMaxSize (self, mins, maxs, false); /* and links it into the world */
	return true;
}

/* ---- for game code ---- */

/* float character_tell (entity e, string names) */
void PF_character_tell (void)
{
	edict_t	   *entity = G_EDICT (OFS_PARM0);
	const char *names = G_STRING (OFS_PARM1);
	/* One name answers whether there is such a thing; several are all told, and the answer is whether it is a character. */
	if (!strpbrk (names, " ,\t"))
		G_FLOAT (OFS_RETURN) = SV_Character_Tell (entity, names);
	else
	{
		SV_Character_TellAll (entity, names);
		G_FLOAT (OFS_RETURN) = SV_Character_Of (entity) != NULL;
	}
}

/* string character_name (entity e) */
void PF_character_name (void)
{
	const character_t *character = SV_Character_Of (G_EDICT (OFS_PARM0));
	G_INT (OFS_RETURN) = character && character->name[0] ? PR_SetEngineString (character->name) : 0;
}

/* ---- the console ---- */

/* character_build <name>: builds characters/<name>.chr into the game's own folder */
static void SV_Character_Build_f (void)
{
	if (Cmd_Argc () != 2 || strpbrk (Cmd_Argv (1), "./\\: "))
	{
		Con_Printf ("character_build <name>: builds characters/<name>.chr into a model, characters/<name>.md5mesh\n");
		return;
	}
	char		 path[MAX_QPATH], error[256] = "";
	character_t *character = Mem_Alloc (sizeof (*character));
	q_snprintf (path, sizeof (path), "characters/%s", Cmd_Argv (1));
	if (Character_Load (character, path, SV_Character_Files (), error, sizeof (error)) && Character_Build (character, path, SV_Character_Files (), error, sizeof (error)))
	{
		Con_Printf ("Built %s.md5mesh: %d parts, %d expressions, %d poses and animations\n", path, character->part_count, character->expression_count, character->motion_count);
		/* A game that has the model loaded shows the new one. */
		if (cls.state != ca_dedicated) Mod_Reload (va ("%s.md5mesh", path));
	}
	else
		Con_Printf ("%s was not built: %s\n", path, error);
	Mem_Free (character);
}

/* character <entity number> [names]: what a character can be told, or tells it */
static void SV_Character_f (void)
{
	if (!sv.active || Cmd_Argc () < 2)
	{
		Con_Printf ("character <entity number> [pose, animation or expression]: tells a character, or lists what it can be told\n");
		return;
	}
	const qboolean switched = !qcvm; /* a console command runs with no VM current */
	if (switched) PR_SwitchQCVM (&sv.qcvm);
	const int		   number = atoi (Cmd_Argv (1));
	edict_t			  *entity = number > 0 && number < qcvm->num_edicts ? EDICT_NUM (number) : NULL;
	const character_t *character = entity ? SV_Character_Of (entity) : NULL;
	if (!character)
		Con_Printf ("Entity %d is not a character\n", number);
	else if (Cmd_Argc () == 2)
	{
		Con_Printf ("%s, frame %d, skin %d\n  expressions:", character->name[0] ? character->name : "(no name)", (int)entity->v.frame, (int)entity->v.skin);
		for (int i = 0; i < character->expression_count; ++i)
			Con_Printf (" %s", character->expressions[i]);
		Con_Printf ("\n  poses and animations:");
		for (int i = 0; i < character->motion_count; ++i)
			Con_Printf (" %s", character->motions[i].name);
		Con_Printf ("\n");
	}
	else
		for (int i = 2; i < Cmd_Argc (); ++i)
			if (!SV_Character_Tell (entity, Cmd_Argv (i))) Con_Printf ("It has nothing called %s\n", Cmd_Argv (i));
	if (switched) PR_SwitchQCVM (NULL);
}

void SV_Character_Init (void)
{
	Cmd_AddCommand ("character_build", SV_Character_Build_f);
	Cmd_AddCommand ("character", SV_Character_f);
}
