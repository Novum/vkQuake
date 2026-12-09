/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "quakedef.h"
#include "sv_ecs.h"
#include "node_components.h"
#include <ctype.h>

typedef struct
{
	char			name[SV_ECS_NAME_MAX];
	ecs_component_t id;
	uint64_t		world; /* the world id belongs to */
} sv_ecs_native_t;

/* A component game code declared, or one the engine declares the same way
 * (node_components.h). Its layout is a letter for each field: f for a float,
 * v for a vector, e for an entity, s for a string. A component without
 * fields is a tag. */
typedef struct
{
	char			name[SV_ECS_NAME_MAX];
	char			layout[SV_ECS_FIELDS_MAX + 1];
	char			fields[SV_ECS_FIELDS_MAX][SV_ECS_NAME_MAX]; /* the fields' names, if they were given */
	uint32_t		words; /* 32-bit words of data: one for a float, an entity or a string, three for a vector */
	ecs_component_t id;	   /* in the world they were last registered in */
	qboolean		carried; /* a player who has it has it still in the next level */
	qboolean		engine;	 /* one of node_components.h: the engine declares it whether game code does or not */
} sv_ecs_component_t;

typedef struct
{
	char	 name[SV_ECS_NAME_MAX];
	func_t	 function;
	char	 with[SV_ECS_QUERY_MAX][SV_ECS_NAME_MAX], without[SV_ECS_QUERY_MAX][SV_ECS_NAME_MAX];
	int		 num_with, num_without;
	/* What the names are in the current world; stale when the world changes
	 * or a name it could not find is published. */
	uint64_t required, excluded, world;
	qboolean resolved;
	uint64_t ticks, entities;
	uint32_t last_entities;
	double	 elapsed_ms, last_ms;
} sv_ecs_system_t;

static struct
{
	sv_ecs_native_t natives[SV_ECS_MAX_NATIVE];
	int				num_natives;
	sv_ecs_system_t systems[SV_ECS_MAX_SYSTEMS];
	int				num_systems;
	double			tick_time;
	uint64_t		ticks;
	sv_ecs_component_t components[SV_ECS_MAX_COMPONENTS + NODE_COMP_COUNT];
	int				   num_components;
	uint64_t		   components_world; /* the world the components' ids are for */
	/* Lines of a saved game, kept until the world they belong in is ready. */
	char  **saved;
	size_t	num_saved;
} sv_ecs;

static void SV_ECS_Restore (void);

/* The server's world, whichever VM is current: a console command runs with none. */
static uint64_t SV_ECS_World (void)
{
	return sv.qcvm.ecs_world ? ECS_At (sv.qcvm.ecs_world, 0).world : 0;
}

/* A name is an identifier: a letter or underscore, then letters, digits and
 * underscores. */
static qboolean SV_ECS_ValidName (const char *name)
{
	if (!name || !(isalpha ((unsigned char)name[0]) || name[0] == '_'))
		return false;
	size_t length = 1;
	for (; name[length]; ++length)
		if (!(isalnum ((unsigned char)name[length]) || name[length] == '_'))
			return false;
	return length < SV_ECS_NAME_MAX;
}

/* One of the engine's node components (node_components.h), by its name, or NULL. */
static const node_component_def_t *SV_ECS_EngineDef (const char *name)
{
	for (int i = 0; i < NODE_COMP_COUNT; ++i)
		if (!strcmp (node_component_defs[i].name, name))
			return &node_component_defs[i];
	return NULL;
}

static uint32_t SV_ECS_LayoutWords (const char *layout)
{
	uint32_t words = 0;
	for (; *layout; ++layout)
		words += *layout == 'v' ? 3 : 1;
	return words;
}

/* Game code's components are registered again in every new world, in the
 * order they were declared, before anything uses them there. */
static void SV_ECS_Sync (void)
{
	const uint64_t world = SV_ECS_World ();
	if (!world || sv_ecs.components_world == world)
		return;
	for (int i = 0; i < sv_ecs.num_components; ++i)
	{
		sv_ecs_component_t *component = &sv_ecs.components[i];
		component->id = ECS_Register (sv.qcvm.ecs_world, component->words ? component->words * 4 : 1);
		if (component->id == ECS_INVALID_COMPONENT)
			Host_Error ("ECS: no room for the component %s", component->name);
	}
	sv_ecs.components_world = world;
	for (int i = 0; i < sv_ecs.num_systems; ++i)
		sv_ecs.systems[i].resolved = false;
	SV_ECS_Restore ();
}

static sv_ecs_component_t *SV_ECS_FindComponent (const char *name)
{
	for (int i = 0; i < sv_ecs.num_components; ++i)
		if (!strcmp (sv_ecs.components[i].name, name))
			return &sv_ecs.components[i];
	return NULL;
}

/* The fields' names, divided by spaces: one identifier for each letter of the layout, none twice. An empty list
 * leaves the fields without names. */
static qboolean SV_ECS_NameFields (sv_ecs_component_t *component, const char *list)
{
	char names[SV_ECS_FIELDS_MAX][SV_ECS_NAME_MAX];
	int	 count = 0;
	memset (names, 0, sizeof (names));
	for (const char *p = list ? list : "";;)
	{
		while (*p == ' ')
			++p;
		if (!*p)
			break;
		const char *end = p;
		while (*end && *end != ' ')
			++end;
		if ((size_t)(end - p) >= SV_ECS_NAME_MAX || count == SV_ECS_FIELDS_MAX)
			return false;
		memcpy (names[count], p, (size_t)(end - p));
		if (!SV_ECS_ValidName (names[count]))
			return false;
		for (int i = 0; i < count; ++i)
			if (!strcmp (names[i], names[count]))
				return false;
		++count;
		p = end;
	}
	if (count && count != (int)strlen (component->layout))
		return false;
	memcpy (component->fields, names, sizeof (names));
	return true;
}

static int SV_ECS_GameComponents (void)
{
	int count = 0;
	for (int i = 0; i < sv_ecs.num_components; ++i)
		count += !sv_ecs.components[i].engine;
	return count;
}

/* Declares a component, or finds the one of that name declared already with the same layout. Game code may declare
 * one of the engine's node components itself, as QuiverScript does for a script that names one, but only as the
 * engine has it. NULL, with why filled in, for what cannot be. */
static sv_ecs_component_t *SV_ECS_Declare (const char *name, const char *layout, const char *fields, qboolean engine, char *why, size_t why_size)
{
	if (!SV_ECS_ValidName (name))
	{ q_snprintf (why, why_size, "\"%s\" is not an identifier of fewer than 32 characters", name); return NULL; }
	if (strlen (layout) > SV_ECS_FIELDS_MAX || strspn (layout, "fves") != strlen (layout))
	{ q_snprintf (why, why_size, "the layout of %s must be up to 32 of the letters f, v, e and s", name); return NULL; }
	for (int i = 0; i < sv_ecs.num_natives; ++i)
		if (!strcmp (sv_ecs.natives[i].name, name))
		{ q_snprintf (why, why_size, "%s is one of the engine's own components", name); return NULL; }
	const node_component_def_t *def = SV_ECS_EngineDef (name);
	if (def && strcmp (def->layout, layout))
	{ q_snprintf (why, why_size, "%s is the engine's, with the fields \"%s\" (%s)", name, def->fields, def->layout); return NULL; }
	sv_ecs_component_t *component = SV_ECS_FindComponent (name);
	if (component)
	{
		/* Declared again, as a second file of game code might: the same thing or an error. */
		if (strcmp (component->layout, layout))
		{ q_snprintf (why, why_size, "%s is already declared with other fields", name); return NULL; }
		if (def)
		{
			component->engine = true;
			SV_ECS_NameFields (component, def->fields);
		}
		else if (fields && *fields && !component->fields[0][0] && !SV_ECS_NameFields (component, fields))
		{ q_snprintf (why, why_size, "the fields of %s must be named once each, a name for each letter of its layout", name); return NULL; }
		return component;
	}
	if (!engine && SV_ECS_GameComponents () >= SV_ECS_MAX_COMPONENTS)
	{ q_snprintf (why, why_size, "too many components to add %s", name); return NULL; }
	SV_ECS_Sync ();
	component = &sv_ecs.components[sv_ecs.num_components];
	memset (component, 0, sizeof (*component));
	q_strlcpy (component->name, name, sizeof (component->name));
	q_strlcpy (component->layout, layout, sizeof (component->layout));
	if (!SV_ECS_NameFields (component, def ? def->fields : fields))
	{ q_snprintf (why, why_size, "the fields of %s must be named once each, a name for each letter of its layout", name); return NULL; }
	component->engine = def != NULL;
	component->words = SV_ECS_LayoutWords (layout);
	if (SV_ECS_World ())
	{
		component->id = ECS_Register (sv.qcvm.ecs_world, component->words ? component->words * 4 : 1);
		if (component->id == ECS_INVALID_COMPONENT)
		{ q_snprintf (why, why_size, "no room for %s", name); return NULL; }
	}
	++sv_ecs.num_components;
	/* A system that was waiting for this name can now be run. */
	for (int i = 0; i < sv_ecs.num_systems; ++i)
		sv_ecs.systems[i].resolved = false;
	return component;
}

qboolean SV_ECS_ScriptComponent (const char *name, const char *layout, ecs_component_t *id)
{
	const sv_ecs_component_t *component = SV_ECS_FindComponent (name);
	if (!component || strcmp (component->layout, layout) || !SV_ECS_World ()) return false;
	SV_ECS_Sync ();
	*id = component->id;
	return true;
}

qboolean SV_ECS_NodeComponent (int which, ecs_component_t *id)
{
	return which >= 0 && which < NODE_COMP_COUNT && SV_ECS_ScriptComponent (node_component_defs[which].name, node_component_defs[which].layout, id);
}

qboolean SV_ECS_Describe (const char *name, const char **layout, const char *fields[SV_ECS_FIELDS_MAX])
{
	const sv_ecs_component_t *component = SV_ECS_FindComponent (name);
	if (!component)
		return false;
	*layout = component->layout;
	for (int i = 0; i < SV_ECS_FIELDS_MAX; ++i)
		fields[i] = component->fields[i];
	return true;
}

uint32_t *SV_ECS_Give (uint32_t slot, const char *name)
{
	const sv_ecs_component_t *component = SV_ECS_FindComponent (name);
	if (!component || !SV_ECS_World () || !slot || slot >= (uint32_t)sv.qcvm.num_edicts)
		return NULL;
	SV_ECS_Sync ();
	return ECS_Add (sv.qcvm.ecs_world, ECS_At (sv.qcvm.ecs_world, slot), component->id);
}

void SV_ECS_PublishNative (const char *name, ecs_component_t id)
{
	sv_ecs_native_t *native = NULL;
	if (!SV_ECS_ValidName (name))
		Sys_Error ("SV_ECS_PublishNative: invalid component name");
	for (int i = 0; i < sv_ecs.num_natives && !native; ++i)
		if (!strcmp (sv_ecs.natives[i].name, name))
			native = &sv_ecs.natives[i];
	if (!native)
	{
		if (sv_ecs.num_natives == SV_ECS_MAX_NATIVE)
			Sys_Error ("SV_ECS_PublishNative: too many engine components");
		native = &sv_ecs.natives[sv_ecs.num_natives++];
		q_strlcpy (native->name, name, sizeof (native->name));
	}
	native->id = id;
	native->world = SV_ECS_World ();
	/* A system that was waiting for this name can now be run. */
	for (int i = 0; i < sv_ecs.num_systems; ++i)
		sv_ecs.systems[i].resolved = false;
}

/* The bit of a named component in the current world, or zero if no such
 * component is there now. */
static uint64_t SV_ECS_ComponentMask (const char *name)
{
	const uint64_t world = SV_ECS_World ();
	const sv_ecs_component_t *declared = SV_ECS_FindComponent (name);
	if (declared)
		return sv_ecs.components_world == world ? ECS_MASK (declared->id) : 0;
	for (int i = 0; i < sv_ecs.num_natives; ++i)
		if (sv_ecs.natives[i].world == world && !strcmp (sv_ecs.natives[i].name, name))
			return ECS_MASK (sv_ecs.natives[i].id);
	return 0;
}

uint64_t SV_ECS_Mask (const char *name)
{
	SV_ECS_Sync ();
	return SV_ECS_ComponentMask (name);
}

/* Find what a system's names mean now. A system is not run while any of the
 * components it asks for is unknown; one it refuses and nobody has is no
 * reason to wait. */
static qboolean SV_ECS_Resolve (sv_ecs_system_t *system)
{
	const uint64_t world = SV_ECS_World ();
	if (system->resolved && system->world == world)
		return true;
	system->required = system->excluded = 0;
	system->resolved = false;
	system->world = world;
	for (int i = 0; i < system->num_with; ++i)
	{
		const uint64_t mask = SV_ECS_ComponentMask (system->with[i]);
		if (!mask)
			return false;
		system->required |= mask;
	}
	for (int i = 0; i < system->num_without; ++i)
		system->excluded |= SV_ECS_ComponentMask (system->without[i]);
	system->resolved = true;
	return true;
}

typedef struct
{
	const sv_ecs_system_t *system;
	uint32_t			   cursor, count;
	float				   time;
	int					   world;
} sv_ecs_run_t;

/* The next entity for a system, set up as the call's parameters. The query
 * is made afresh from the slot after the last, so entities a call frees,
 * spawns or changes are seen as they then are. */
static qboolean SV_ECS_Next (void *context)
{
	sv_ecs_run_t  *run = context;
	const uint32_t slot = ECS_NextMatchUntil (qcvm->ecs_world, run->cursor, (uint32_t)qcvm->num_edicts, run->system->required, run->system->excluded);
	if (slot == ECS_INVALID_INDEX)
		return false;
	run->cursor = slot + 1;
	++run->count;
	const int entity = EDICT_TO_PROG (EDICT_NUM_NO_CHECK (slot));
	G_INT (OFS_PARM0) = entity;
	G_FLOAT (OFS_PARM1) = run->time;
	qcvm->argc = 2;
	pr_global_struct->self = entity;
	pr_global_struct->other = run->world;
	pr_global_struct->time = run->time;
	return true;
}

void SV_ECS_Tick (double time)
{
	if (!qcvm->ecs_world)
		return;
	SV_ECS_Sync ();
	if (!sv_ecs.num_systems)
		return;
	/* These are calls from the host, not from game code: leave the VM's
	 * registers as game code last had them. */
	float		saved_globals[OFS_PARM7 + 3 - OFS_RETURN];
	const float saved_time = pr_global_struct->time;
	const int	saved_self = pr_global_struct->self, saved_other = pr_global_struct->other, saved_argc = qcvm->argc;
	memcpy (saved_globals, &qcvm->globals[OFS_RETURN], sizeof (saved_globals));
	sv_ecs.tick_time = time;
	++sv_ecs.ticks;
	for (int i = 0; i < sv_ecs.num_systems; ++i)
	{
		sv_ecs_system_t *system = &sv_ecs.systems[i];
		if (!SV_ECS_Resolve (system))
			continue;
		/* The world itself, slot 0, is never an entity of a system. */
		sv_ecs_run_t run = {system, 1, 0, (float)time, EDICT_TO_PROG (qcvm->edicts)};
		const double start = Sys_DoubleTime ();
		PR_ExecuteBatch (system->function, SV_ECS_Next, &run);
		system->last_ms = (Sys_DoubleTime () - start) * 1000.0;
		system->elapsed_ms += system->last_ms;
		system->last_entities = run.count;
		system->entities += run.count;
		++system->ticks;
	}
	memcpy (&qcvm->globals[OFS_RETURN], saved_globals, sizeof (saved_globals));
	qcvm->argc = saved_argc;
	pr_global_struct->self = saved_self;
	pr_global_struct->other = saved_other;
	pr_global_struct->time = saved_time;
}

static qboolean SV_ECS_SystemNames (const sv_ecs_system_t *system, const char *name)
{
	for (int i = 0; i < system->num_with; ++i)
		if (!strcmp (system->with[i], name))
			return true;
	for (int i = 0; i < system->num_without; ++i)
		if (!strcmp (system->without[i], name))
			return true;
	return false;
}
qboolean SV_ECS_ComponentWanted (const char *name)
{
	for (int i = 0; i < sv_ecs.num_systems; ++i)
		if (SV_ECS_SystemNames (&sv_ecs.systems[i], name))
			return true;
	return false;
}
double SV_ECS_ComponentSystemsMeanMs (const char *name)
{
	double total = 0;
	for (int i = 0; i < sv_ecs.num_systems; ++i)
	{
		const sv_ecs_system_t *system = &sv_ecs.systems[i];
		bool asks = false;
		for (int j = 0; j < system->num_with && !asks; ++j)
			asks = !strcmp (system->with[j], name);
		if (asks && system->ticks)
			total += system->elapsed_ms / (double)system->ticks;
	}
	return total;
}
double SV_ECS_LastTickTime (void)
{
	return sv_ecs.tick_time;
}

/* Split a list of names divided by spaces or commas. False for a name that
 * is not one, a repeated name, or too many. */
static qboolean SV_ECS_ParseNames (const char *list, char names[SV_ECS_QUERY_MAX][SV_ECS_NAME_MAX], int *count)
{
	*count = 0;
	for (const char *p = list ? list : "";;)
	{
		while (*p == ' ' || *p == ',')
			++p;
		if (!*p)
			return true;
		const char *end = p;
		while (*end && *end != ' ' && *end != ',')
			++end;
		char name[SV_ECS_NAME_MAX];
		if ((size_t)(end - p) >= sizeof (name) || *count == SV_ECS_QUERY_MAX)
			return false;
		memcpy (name, p, (size_t)(end - p));
		name[end - p] = 0;
		if (!SV_ECS_ValidName (name))
			return false;
		for (int i = 0; i < *count; ++i)
			if (!strcmp (names[i], name))
				return false;
		memcpy (names[(*count)++], name, sizeof (name));
		p = end;
	}
}

static qboolean SV_ECS_AddSystem (const char *name, func_t function, const char *with, const char *without, const char **why)
{
	sv_ecs_system_t system = {0};
	if (!SV_ECS_ValidName (name))
	{ *why = "its name is not an identifier of fewer than 32 characters"; return false; }
	if (!function || function >= (func_t)qcvm->progs->numfunctions || qcvm->functions[function].first_statement <= 0)
	{ *why = "it has no QuakeC function to run"; return false; }
	if (!SV_ECS_ParseNames (with, system.with, &system.num_with) || !SV_ECS_ParseNames (without, system.without, &system.num_without))
	{ *why = "its component lists must each be up to 8 different component names"; return false; }
	for (int i = 0; i < system.num_with; ++i)
		for (int j = 0; j < system.num_without; ++j)
			if (!strcmp (system.with[i], system.without[j]))
			{ *why = "it asks for a component and refuses the same one"; return false; }
	for (int i = 0; i < sv_ecs.num_systems; ++i)
		if (!strcmp (sv_ecs.systems[i].name, name))
		{ *why = "another system has that name"; return false; }
	if (sv_ecs.num_systems == SV_ECS_MAX_SYSTEMS)
	{ *why = "there are too many systems"; return false; }
	q_strlcpy (system.name, name, sizeof (system.name));
	system.function = function;
	sv_ecs.systems[sv_ecs.num_systems++] = system;
	return true;
}

/* void ecs_system (string name, void(entity e, float time) function, string with, string without) */
void PF_ecs_system (void)
{
	const char *why = "";
	if (qcvm != &sv.qcvm)
		PR_RunError ("ecs_system: only the server's game code has systems");
	const char *name = G_STRING (OFS_PARM0);
	if (!SV_ECS_AddSystem (name, (func_t)G_INT (OFS_PARM1), G_STRING (OFS_PARM2), qcvm->argc > 3 ? G_STRING (OFS_PARM3) : "", &why))
		PR_RunError ("ecs_system: cannot register \"%s\": %s", name, why);
}

/* float ecs_component (string name, string layout [, string fields]) */
void PF_ecs_component (void)
{
	if (qcvm != &sv.qcvm)
		PR_RunError ("ecs_component: only the server's game code has components");
	char					  why[256];
	const char				 *name = G_STRING (OFS_PARM0), *layout = G_STRING (OFS_PARM1);
	const sv_ecs_component_t *component = SV_ECS_Declare (name, layout, qcvm->argc > 2 ? G_STRING (OFS_PARM2) : "", false, why, sizeof (why));
	if (!component)
		PR_RunError ("ecs_component: %s", why);
	G_FLOAT (OFS_RETURN) = (float)(component - sv_ecs.components);
}

/* The component a builtin was given by its number. */
static const sv_ecs_component_t *SV_ECS_ComponentParm (int offset, const char *builtin)
{
	if (qcvm != &sv.qcvm)
		PR_RunError ("%s: only the server's game code has components", builtin);
	const float number = G_FLOAT (offset);
	if (!(number >= 0) || number >= (float)sv_ecs.num_components || number != (float)(int)number)
		PR_RunError ("%s: %g is not a component", builtin, number);
	SV_ECS_Sync ();
	return &sv_ecs.components[(int)number];
}
static uint32_t SV_ECS_EntityParm (int offset)
{
	return (uint32_t)G_INT (offset) / (uint32_t)qcvm->edict_size;
}
/* The words of a component on an entity that has it; an error otherwise. */
static uint32_t *SV_ECS_Words (const char *builtin, uint32_t count)
{
	const sv_ecs_component_t *component = SV_ECS_ComponentParm (OFS_PARM1, builtin);
	const uint32_t			  slot = SV_ECS_EntityParm (OFS_PARM0);
	const float				  word = G_FLOAT (OFS_PARM2);
	if (!(word >= 0) || word + (float)count > (float)component->words || word != (float)(int)word)
		PR_RunError ("%s: %s has no field at word %g", builtin, component->name, word);
	uint32_t *words = ECS_SlotComponent (qcvm->ecs_world, slot, component->id);
	if (!words)
		PR_RunError ("%s: entity %u has no %s component", builtin, slot, component->name);
	return words + (int)word;
}

/* void ecs_add (entity e, float component): with its fields zero, if the entity had none */
void PF_ecs_add (void)
{
	const sv_ecs_component_t *component = SV_ECS_ComponentParm (OFS_PARM1, "ecs_add");
	const uint32_t			  slot = SV_ECS_EntityParm (OFS_PARM0);
	if (!slot)
		PR_RunError ("ecs_add: the world has no components");
	if (!ECS_Add (qcvm->ecs_world, ECS_At (qcvm->ecs_world, slot), component->id))
		PR_RunError ("ecs_add: entity %u is not in use", slot);
}
/* void ecs_remove (entity e, float component) */
void PF_ecs_remove (void)
{
	const sv_ecs_component_t *component = SV_ECS_ComponentParm (OFS_PARM1, "ecs_remove");
	ECS_Remove (qcvm->ecs_world, ECS_At (qcvm->ecs_world, SV_ECS_EntityParm (OFS_PARM0)), component->id);
}
/* float ecs_has (entity e, float component) */
void PF_ecs_has (void)
{
	const sv_ecs_component_t *component = SV_ECS_ComponentParm (OFS_PARM1, "ecs_has");
	G_FLOAT (OFS_RETURN) = ECS_SlotComponent (qcvm->ecs_world, SV_ECS_EntityParm (OFS_PARM0), component->id) != NULL;
}
/* float ecs_get_f (entity e, float component, float word), and entity ecs_get_e: the bits of one word */
void PF_ecs_get (void)
{
	G_INT (OFS_RETURN) = (int)*SV_ECS_Words ("ecs_get", 1);
}
/* void ecs_set_f (entity e, float component, float word, float value), and ecs_set_e */
void PF_ecs_set (void)
{
	*SV_ECS_Words ("ecs_set", 1) = (uint32_t)G_INT (OFS_PARM3);
}
/* vector ecs_get_v (entity e, float component, float word) */
void PF_ecs_get_v (void)
{
	memcpy (&G_FLOAT (OFS_RETURN), SV_ECS_Words ("ecs_get_v", 3), 3 * sizeof (float));
}
/* void ecs_set_v (entity e, float component, float word, vector value) */
void PF_ecs_set_v (void)
{
	memcpy (SV_ECS_Words ("ecs_set_v", 3), &G_FLOAT (OFS_PARM3), 3 * sizeof (float));
}

/* A string field's text, which a string number the game code no longer has is not. */
static const char *SV_ECS_String (uint32_t word)
{
	const int number = (int)word;
	if (number >= 0 ? number >= sv.qcvm.stringssize : (number < -sv.qcvm.numknownstrings || !sv.qcvm.knownstrings[-1 - number]))
		return "";
	/* The server's, whether its VM is current or not: a console command runs with none. */
	return number >= 0 ? sv.qcvm.strings + number : sv.qcvm.knownstrings[-1 - number];
}
/* A string of the server's game code with this text, as an entity's string field read from a file has: it lasts as
 * long as the level does. */
int SV_ECS_NewString (const char *text)
{
	if (!text || !*text)
		return 0;
	qcvm_t *was = qcvm;
	if (was != &sv.qcvm)
	{
		if (was) PR_SwitchQCVM (NULL);
		PR_SwitchQCVM (&sv.qcvm);
	}
	char	 *copy;
	const int number = PR_AllocString ((int)strlen (text) + 1, &copy);
	strcpy (copy, text);
	if (was != &sv.qcvm)
	{
		PR_SwitchQCVM (NULL);
		if (was) PR_SwitchQCVM (was);
	}
	return number;
}
/* A string in quotes after what is in the line already. A saved line is read back a token at a time, so the text
 * keeps no double quotes or line breaks (they become single quotes and spaces), and only its first 255 characters. */
#define SV_ECS_STRING_SAVED 255
static size_t SV_ECS_PrintString (const char *text, char *line, size_t size, size_t used)
{
	char kept[SV_ECS_STRING_SAVED + 1];
	size_t n = 0;
	for (; text[n] && n < SV_ECS_STRING_SAVED; ++n)
		kept[n] = text[n] == '"' ? '\'' : (text[n] == '\n' || text[n] == '\r') ? ' ' : text[n];
	kept[n] = 0;
	return used + (size_t)q_snprintf (line + used, used < size ? size - used : 0, " \"%s\"", kept);
}

/* A component's words as text after what is in the line already: floats in enough digits to read back the same, and
 * entities by number, or as the world where the entities they name are not coming along. Returns how much of the line
 * is used. */
#define SV_ECS_LINE_MAX (SV_ECS_NAME_MAX + SV_ECS_FIELDS_MAX + SV_ECS_FIELDS_MAX * (SV_ECS_STRING_SAVED + 4) + 3 * SV_ECS_FIELDS_MAX * 20 + 64)
static size_t SV_ECS_PrintWords (const sv_ecs_component_t *component, const uint32_t *words, char *line, size_t size, size_t used, qboolean entities)
{
	for (const char *field = component->layout; *field; ++field)
		for (int k = 0; k < (*field == 'v' ? 3 : 1); ++k, ++words)
		{
			float value;
			memcpy (&value, words, sizeof (value));
			if (*field == 'e')
				used += (size_t)q_snprintf (line + used, size - used, " %u", entities ? *words / (uint32_t)sv.qcvm.edict_size : 0u);
			else if (*field == 's')
				used = SV_ECS_PrintString (SV_ECS_String (*words), line, size, used);
			else
				used += (size_t)q_snprintf (line + used, size - used, " %.9g", value);
		}
	return used;
}
/* And back again. Text that runs out leaves zeros. */
static void SV_ECS_ParseWords (const sv_ecs_component_t *component, uint32_t *words, const char *text, qboolean entities)
{
	for (const char *field = component->layout; *field; ++field)
		for (int k = 0; k < (*field == 'v' ? 3 : 1); ++k, ++words)
		{
			text = text ? COM_Parse (text) : NULL;
			if (*field == 'e')
			{
				const unsigned long number = text && entities ? strtoul (com_token, NULL, 10) : 0;
				*words = number < (unsigned long)sv.qcvm.num_edicts ? (uint32_t)number * (uint32_t)sv.qcvm.edict_size : 0;
			}
			else if (*field == 's')
				*words = (uint32_t)SV_ECS_NewString (text ? com_token : "");
			else
			{
				const float value = text ? (float)atof (com_token) : 0;
				memcpy (words, &value, sizeof (value));
			}
		}
}

/* A saved game has a line for each component on each entity:
 *   ecs.c <entity number> <component> <layout> <a value for each word>
 */
void SV_ECS_WriteSave (void (*write) (void *context, const char *line), void *context)
{
	if (!sv.qcvm.ecs_world)
		return;
	SV_ECS_Sync ();
	for (int i = 0; i < sv_ecs.num_components; ++i)
	{
		const sv_ecs_component_t *component = &sv_ecs.components[i];
		for (uint32_t slot = 0; (slot = ECS_NextUntil (sv.qcvm.ecs_world, slot, (uint32_t)sv.qcvm.num_edicts, ECS_MASK (component->id))) != ECS_INVALID_INDEX; ++slot)
		{
			char   line[SV_ECS_LINE_MAX];
			size_t used = (size_t)q_snprintf (line, sizeof (line), "ecs.c %u %s \"%s\"", slot, component->name, component->layout);
			used = SV_ECS_PrintWords (component, ECS_SlotComponent (sv.qcvm.ecs_world, slot, component->id), line, sizeof (line), used, true);
			q_snprintf (line + used, sizeof (line) - used, "\n");
			write (context, line);
		}
	}
}

/* What an entity takes into the next level: a line for each component it has that game code asked to be kept,
 *   <component> <layout> <a value for each word>
 * The entities its fields name stay behind, and are the world in what is written. */
void SV_ECS_WriteCarried (uint32_t slot, void (*write) (void *context, const char *line), void *context)
{
	if (!sv.qcvm.ecs_world || !slot || slot >= (uint32_t)sv.qcvm.num_edicts)
		return;
	SV_ECS_Sync ();
	for (int i = 0; i < sv_ecs.num_components; ++i)
	{
		const sv_ecs_component_t *component = &sv_ecs.components[i];
		const uint32_t			 *words = component->carried ? ECS_SlotComponent (sv.qcvm.ecs_world, slot, component->id) : NULL;
		if (!words)
			continue;
		char   line[SV_ECS_LINE_MAX];
		size_t used = (size_t)q_snprintf (line, sizeof (line), "%s \"%s\"", component->name, component->layout);
		SV_ECS_PrintWords (component, words, line, sizeof (line), used, false);
		write (context, line);
	}
}

/* Gives an entity a component it brought with it. False for one the game code no longer has, or has with other
 * fields, or no longer asks to be kept. */
qboolean SV_ECS_ReadCarried (uint32_t slot, const char *line)
{
	if (!sv.qcvm.ecs_world || !slot || slot >= (uint32_t)sv.qcvm.num_edicts)
		return false;
	SV_ECS_Sync ();
	const char				 *text = COM_Parse (line);
	const sv_ecs_component_t *component = text ? SV_ECS_FindComponent (com_token) : NULL;
	text = text ? COM_Parse (text) : NULL;
	if (!text || !component || !component->carried || strcmp (component->layout, com_token))
		return false;
	uint32_t *words = ECS_Add (sv.qcvm.ecs_world, ECS_At (sv.qcvm.ecs_world, slot), component->id);
	if (!words)
		return false;
	SV_ECS_ParseWords (component, words, text, false);
	return true;
}

/* void persist_component (float component): players who have it have it still in the next level */
void PF_persist_component (void)
{
	const sv_ecs_component_t *component = SV_ECS_ComponentParm (OFS_PARM0, "persist_component");
	sv_ecs.components[component - sv_ecs.components].carried = true;
}

void SV_ECS_ClearSave (void)
{
	for (size_t i = 0; i < sv_ecs.num_saved; ++i)
		free (sv_ecs.saved[i]);
	free (sv_ecs.saved);
	sv_ecs.saved = NULL;
	sv_ecs.num_saved = 0;
}

void SV_ECS_ReadSave (const char *line)
{
	const size_t length = strlen (line) + 1;
	char	   **grown = realloc (sv_ecs.saved, (sv_ecs.num_saved + 1) * sizeof (*grown));
	char		*copy = grown ? malloc (length) : NULL;
	if (grown)
		sv_ecs.saved = grown;
	if (copy)
	{
		memcpy (copy, line, length);
		sv_ecs.saved[sv_ecs.num_saved++] = copy;
	}
}

/* Put a saved game's component data on the entities it was saved from. A
 * line for a component the game code no longer has, or has with other
 * fields, is left out with a warning; so is one for an entity that is gone. */
static void SV_ECS_Restore (void)
{
	int skipped = 0;
	for (size_t i = 0; i < sv_ecs.num_saved; ++i)
	{
		const char *text = COM_Parse (sv_ecs.saved[i]);
		const uint32_t slot = (uint32_t)strtoul (com_token, NULL, 10);
		text = text ? COM_Parse (text) : NULL;
		const sv_ecs_component_t *component = text ? SV_ECS_FindComponent (com_token) : NULL;
		text = text ? COM_Parse (text) : NULL;
		uint32_t *words = NULL;
		if (text && component && !strcmp (component->layout, com_token) && slot && slot < (uint32_t)sv.qcvm.num_edicts)
			words = ECS_Add (sv.qcvm.ecs_world, ECS_At (sv.qcvm.ecs_world, slot), component->id);
		if (!words)
		{
			++skipped;
			continue;
		}
		SV_ECS_ParseWords (component, words, text, true);
	}
	if (skipped)
		Con_Warning ("ECS: %d saved components could not be put back\n", skipped);
	SV_ECS_ClearSave ();
}

void SV_ECS_WorldRebuilt (void)
{
	SV_ECS_Sync ();
}

void SV_ECS_ProgsLoaded (void)
{
	sv_ecs.num_components = 0;
	sv_ecs.components_world = 0;
	SV_ECS_ClearSave ();
	sv_ecs.num_systems = 0;
	sv_ecs.ticks = 0;
	sv_ecs.tick_time = 0;
	if (!qcvm->ecs_world)
		ED_ECSReconcile ();
	sv_ecs.components_world = SV_ECS_World (); /* none yet, so none to register */
	dfunction_t *registration = ED_FindFunction ("quiver_ecs_register");
	if (registration)
	{
		qcvm->argc = 0;
		pr_global_struct->self = pr_global_struct->other = EDICT_TO_PROG (qcvm->edicts);
		PR_ExecuteProgram ((func_t)(registration - qcvm->functions));
	}
	/* Game code from before systems could be declared: its one fixed
	 * callback, run for every ripple marker, is a system by another name. */
	dfunction_t *legacy = ED_FindFunction ("quiver_ripple_tick");
	const char	*why;
	if (legacy && !sv_ecs.num_systems)
		SV_ECS_AddSystem ("quiver_ripple_tick", (func_t)(legacy - qcvm->functions), "RippleMarker", "", &why);
	/* The node components, after game code's own so that theirs keep the numbers they had before there were these:
	 * the same entries as game code's, which it may have declared already (QuiverScript does when a script names
	 * one), saved and restored as theirs are. */
	for (int i = 0; i < NODE_COMP_COUNT; ++i)
	{
		char why_not[256];
		if (!SV_ECS_Declare (node_component_defs[i].name, node_component_defs[i].layout, node_component_defs[i].fields, true, why_not, sizeof (why_not)))
			Host_Error ("ECS: %s", why_not);
	}
}

static void SV_ECS_Systems_f (void)
{
	if (!sv.active)
	{
		Con_Printf ("ECS systems: no server is running.\n");
		return;
	}
	Con_Printf ("ECS systems: %d registered, %llu ticks\n", sv_ecs.num_systems, (unsigned long long)sv_ecs.ticks);
	for (int i = 0; i < sv_ecs.num_systems; ++i)
	{
		const sv_ecs_system_t *system = &sv_ecs.systems[i];
		char				   query[2 * SV_ECS_QUERY_MAX * SV_ECS_NAME_MAX + 32] = "";
		for (int j = 0; j < system->num_with; ++j)
		{
			q_strlcat (query, j ? ", " : " with ", sizeof (query));
			q_strlcat (query, system->with[j], sizeof (query));
		}
		for (int j = 0; j < system->num_without; ++j)
		{
			q_strlcat (query, j ? ", " : " without ", sizeof (query));
			q_strlcat (query, system->without[j], sizeof (query));
		}
		Con_Printf ("ECS system %s:%s state=%s entities=%u ticks=%llu mean_ms=%.6f last_ms=%.6f\n", system->name, query,
			system->resolved && system->world == SV_ECS_World () ? "running" : "waiting", system->last_entities, (unsigned long long)system->ticks,
			system->ticks ? system->elapsed_ms / (double)system->ticks : 0.0, system->last_ms);
	}
}

static void SV_ECS_PrintComponent (const sv_ecs_component_t *component, uint32_t slot)
{
	const uint32_t *words = ECS_SlotComponent (sv.qcvm.ecs_world, slot, component->id);
	char			line[SV_ECS_FIELDS_MAX * 210] = "";
	size_t			used = 0;
	if (!words)
		return;
	for (const char *field = component->layout; *field; ++field)
	{
		float value[3] = {0, 0, 0};
		memcpy (value, words, (*field == 'v' ? 3 : 1) * sizeof (float));
		if (*field == 's')
			used += (size_t)q_snprintf (line + used, sizeof (line) - used, " \"%.200s\"", SV_ECS_String (*words));
		else if (*field == 'v')
			used += (size_t)q_snprintf (line + used, sizeof (line) - used, " '%g %g %g'", value[0], value[1], value[2]);
		else if (*field == 'e')
			used += (size_t)q_snprintf (line + used, sizeof (line) - used, " entity %u", *words / (uint32_t)sv.qcvm.edict_size);
		else
			used += (size_t)q_snprintf (line + used, sizeof (line) - used, " %g", value[0]);
		words += *field == 'v' ? 3 : 1;
	}
	Con_Printf ("ECS entity %u %s:%s\n", slot, component->name, line);
}

/* ecs_components: what there is. ecs_components <entity number>: what that entity has. */
static void SV_ECS_Components_f (void)
{
	if (!sv.active || !sv.qcvm.ecs_world)
	{
		Con_Printf ("ECS components: no server is running.\n");
		return;
	}
	const qboolean current = sv_ecs.components_world == SV_ECS_World ();
	if (Cmd_Argc () > 1)
	{
		const uint32_t slot = (uint32_t)atoi (Cmd_Argv (1));
		int			   count = 0;
		for (int i = 0; current && i < sv_ecs.num_components; ++i)
			if (ECS_SlotComponent (sv.qcvm.ecs_world, slot, sv_ecs.components[i].id))
			{
				SV_ECS_PrintComponent (&sv_ecs.components[i], slot);
				++count;
			}
		Con_Printf ("ECS entity %u: %d components\n", slot, count);
		return;
	}
	Con_Printf ("ECS components: %d declared by game code, %d node components, %d of the engine's\n", SV_ECS_GameComponents (),
		sv_ecs.num_components - SV_ECS_GameComponents (), sv_ecs.num_natives);
	for (int i = 0; i < sv_ecs.num_components; ++i)
	{
		const sv_ecs_component_t *component = &sv_ecs.components[i];
		char					  names[SV_ECS_FIELDS_MAX * SV_ECS_NAME_MAX] = "";
		for (int j = 0; j < SV_ECS_FIELDS_MAX && component->fields[j][0]; ++j)
		{
			q_strlcat (names, j ? " " : "", sizeof (names));
			q_strlcat (names, component->fields[j], sizeof (names));
		}
		Con_Printf ("ECS component %s: fields=\"%s\" words=%u entities=%u%s names=\"%s\"\n", component->name, component->layout, component->words,
			current ? ECS_Count (sv.qcvm.ecs_world, ECS_MASK (component->id)) : 0, component->engine ? " node" : "", names);
	}
	for (int i = 0; i < sv_ecs.num_natives; ++i)
		if (sv_ecs.natives[i].world == SV_ECS_World ())
			Con_Printf ("ECS component %s: engine entities=%u\n", sv_ecs.natives[i].name, ECS_Count (sv.qcvm.ecs_world, ECS_MASK (sv_ecs.natives[i].id)));
}

void SV_ECS_Init (void)
{
	Cmd_AddCommand ("ecs_components", SV_ECS_Components_f);
	Cmd_AddCommand ("ecs_systems", SV_ECS_Systems_f);
}
