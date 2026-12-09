/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Typed node fields. See editor_node_fields.h. */
#include "editor_node_fields.h"
#include "editor_script.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
	F_NAME,
	F_PARENT,
	F_ORIGIN,
	F_ANGLES,
	F_KIND,
	F_PROMPT,
	F_STRENGTH,
	F_JOINT_TYPE,
	F_AXIS,
	F_ANCHOR,
	F_LIMITS,
	F_ENABLE_LIMIT,
	F_MASS,
	F_DAMPING,
	F_STOP_PLAYER,
	F_MODEL_PATH,
	F_MINS,
	F_MAXS,
	F_REF,
	F_COUNT
};

static const editor_node_field_t fields[F_COUNT] = {
	[F_NAME] = {"name", "Name", "The node's name: one word, unique. A point entity's targetname of the same name selects it.", EDITOR_COMP_NONE},
	[F_PARENT] = {"parent", "Parent", "The parent node's id or name, or none. A relation only: it does not move the node.", EDITOR_COMP_NONE},
	[F_ORIGIN] = {"transform.origin", "Origin", "Where the node is, in the world: x y z.", EDITOR_COMP_TRANSFORM},
	[F_ANGLES] = {"transform.angles", "Angles", "pitch yaw roll, degrees.", EDITOR_COMP_TRANSFORM},
	[F_KIND] = {"interactable.kind", "Interaction", "How the player interacts: grab, use, toggle...", EDITOR_COMP_INTERACTABLE},
	[F_PROMPT] = {"interactable.prompt", "Prompt", "What the player is shown over it. Empty shows the kind.", EDITOR_COMP_INTERACTABLE},
	[F_STRENGTH] = {"interactable.strength", "Strength", "A multiple of the player's force, 0 or more.", EDITOR_COMP_INTERACTABLE},
	[F_JOINT_TYPE] = {"joint.type", "Joint", "revolute, prismatic or fixed.", EDITOR_COMP_PHYSICS_JOINT},
	[F_AXIS] = {"joint.axis", "Axis", "The direction the joint turns or slides about, in the world: x y z, not zero.", EDITOR_COMP_PHYSICS_JOINT},
	[F_ANCHOR] = {"joint.anchor", "Anchor", "The pivot, from the node's origin: x y z.", EDITOR_COMP_PHYSICS_JOINT},
	[F_LIMITS] = {"joint.limits", "Limits", "lower upper from the starting pose: degrees, -180 to 180, for a revolute joint; units, any, for a prismatic one.", EDITOR_COMP_PHYSICS_JOINT},
	[F_ENABLE_LIMIT] = {"joint.enable_limit", "Use limits", "1 to hold the joint within its limits, 0 not to.", EDITOR_COMP_PHYSICS_JOINT},
	[F_MASS] = {"joint.mass", "Mass", "Kilograms, 0 or more; 0 is the server's default (50).", EDITOR_COMP_PHYSICS_JOINT},
	[F_DAMPING] = {"joint.damping", "Damping", "Per second, 0 or more; 0 is the server's default (1). Angular for a hinge, linear for a slider.", EDITOR_COMP_PHYSICS_JOINT},
	[F_STOP_PLAYER] = {"joint.stop_player", "Stop Player", "off: walking into it pushes it. limits: it stops the player only when that push would drive it past a limit. always: it is a wall. A fixed joint always stops the player.", EDITOR_COMP_PHYSICS_JOINT},
	[F_MODEL_PATH] = {"model.path", "Model", "A model to show, such as progs/door.mdl; empty for none.", EDITOR_COMP_MODEL},
	[F_MINS] = {"model.mins", "Box mins", "The body's box about the origin: x y z.", EDITOR_COMP_MODEL},
	[F_MAXS] = {"model.maxs", "Box maxs", "The body's box about the origin: x y z.", EDITOR_COMP_MODEL},
	[F_REF] = {"geometry.ref", "Geometry", "Brush data in the map: worldspawn, *N, or the name of a referencable brush or group.", EDITOR_COMP_GEOMETRY},
};

size_t					   EditorNodeFields_Count (void) { return F_COUNT; }
const editor_node_field_t *EditorNodeFields_At (size_t index) { return index < F_COUNT ? &fields[index] : NULL; }

const editor_node_field_t *EditorNodeFields_Find (const char *key)
{
	if (!key) return NULL;
	if (!strcmp (key, "origin")) return &fields[F_ORIGIN];
	if (!strcmp (key, "angles")) return &fields[F_ANGLES];
	for (size_t i = 0; i < F_COUNT; ++i)
		if (!strcmp (fields[i].key, key)) return &fields[i];
	return NULL;
}

static const char *const joint_names[] = {"revolute", "prismatic", "fixed"};
static const char *const stop_names[] = {"off", "always", "limits"};

static editor_node_t *FindNode (const editor_document_t *doc, editor_node_id_t id)
{
	if (!doc) return NULL;
	for (size_t i = 0; i < doc->num_nodes; ++i)
		if (doc->nodes[i].id == id) return &doc->nodes[i];
	return NULL;
}

bool EditorNodeFields_Has (const editor_document_t *doc, editor_node_id_t id, const editor_node_field_t *field)
{
	const editor_node_t *node = FindNode (doc, id);
	if (!node || !field) return false;
	return field->component == EDITOR_COMP_NONE || EditorNode_GetComponent (node, field->component);
}

static void Say (char *out, size_t size, const char *format, ...)
{
	if (!out || !size) return;
	va_list args;
	va_start (args, format);
	vsnprintf (out, size, format, args);
	va_end (args);
}

/* %g that reads back as the same float */
static void Number (char *out, size_t size, float value) { snprintf (out, size, "%.9g", value == 0 ? 0.0f : value); }
static void Numbers (char *out, size_t size, const float *values, int count)
{
	size_t used = 0;
	out[0] = 0;
	for (int i = 0; i < count && used < size; ++i)
	{
		char one[32];
		Number (one, sizeof (one), values[i]);
		used += (size_t)snprintf (out + used, size - used, "%s%s", i ? " " : "", one);
	}
}

static bool ScriptGet (const editor_document_t *doc, editor_node_id_t id, const char *key, char *out, size_t size);
static bool ScriptSet (editor_document_t *doc, editor_node_id_t id, const char *key, const char *text, char *error, size_t error_size, char *note, size_t note_size);

bool EditorNodeFields_Get (const editor_document_t *doc, editor_node_id_t id, const char *key, char *out, size_t size)
{
	if (!out || !size) return false;
	out[0] = 0;
	if (key && !strncmp (key, "qs.", 3)) return ScriptGet (doc, id, key, out, size);
	const editor_node_field_t *field = EditorNodeFields_Find (key);
	const editor_node_t		  *node = FindNode (doc, id);
	if (!field || !node || !EditorNodeFields_Has (doc, id, field)) return false;
	const void *data = field->component ? EditorNode_GetComponent (node, field->component) : NULL;
	const editor_comp_transform_t	  *xf = data;
	const editor_comp_interactable_t  *in = data;
	const editor_comp_physics_joint_t *joint = data;
	const editor_comp_model_t		  *model = data;
	const editor_comp_geometry_t	  *geo = data;
	switch ((int)(field - fields))
	{
	case F_NAME: snprintf (out, size, "%s", node->name ? node->name : ""); break;
	case F_PARENT:
	{
		const editor_node_t *parent = node->parent ? FindNode (doc, node->parent) : NULL;
		if (!parent) snprintf (out, size, "none");
		else if (parent->name && *parent->name) snprintf (out, size, "%s", parent->name);
		else snprintf (out, size, "%u", (unsigned)parent->id);
		break;
	}
	case F_ORIGIN: Numbers (out, size, xf->origin, 3); break;
	case F_ANGLES: Numbers (out, size, xf->angles, 3); break;
	case F_KIND: snprintf (out, size, "%s", in->type); break;
	case F_PROMPT: snprintf (out, size, "%s", in->prompt); break;
	case F_STRENGTH: Number (out, size, in->strength); break;
	case F_JOINT_TYPE: snprintf (out, size, "%s", (unsigned)joint->type < 3 ? joint_names[joint->type] : "revolute"); break;
	case F_AXIS: Numbers (out, size, joint->axis, 3); break;
	case F_ANCHOR: Numbers (out, size, joint->anchor, 3); break;
	case F_LIMITS: Numbers (out, size, joint->limits, 2); break;
	case F_ENABLE_LIMIT: snprintf (out, size, "%d", joint->enable_limit ? 1 : 0); break;
	case F_MASS: Number (out, size, joint->mass); break;
	case F_DAMPING: Number (out, size, joint->damping); break;
	case F_STOP_PLAYER: snprintf (out, size, "%s", (unsigned)joint->stop_player < 3 ? stop_names[joint->stop_player] : "off"); break;
	case F_MODEL_PATH: snprintf (out, size, "%s", model->path); break;
	case F_MINS: Numbers (out, size, model->mins, 3); break;
	case F_MAXS: Numbers (out, size, model->maxs, 3); break;
	case F_REF: snprintf (out, size, "%s", geo->ref); break;
	default: return false;
	}
	return true;
}

/* Exactly `count` finite numbers separated by spaces (or commas). */
static bool ReadNumbers (const char *text, float *out, int count)
{
	const char *p = text;
	for (int i = 0; i < count; ++i)
	{
		while (*p == ' ' || *p == '\t' || *p == ',') ++p;
		char  *end;
		double value = strtod (p, &end);
		if (end == p || !isfinite (value) || fabs (value) > 1e9) return false;
		out[i] = (float)value;
		p = end;
	}
	while (*p == ' ' || *p == '\t' || *p == ',') ++p;
	return *p == 0;
}

/* Text without the spaces about it, into out; false if it does not fit. */
static bool Trimmed (const char *text, char *out, size_t size)
{
	while (*text == ' ' || *text == '\t') ++text;
	size_t length = strlen (text);
	while (length && (text[length - 1] == ' ' || text[length - 1] == '\t')) --length;
	if (length >= size) return false;
	memcpy (out, text, length);
	out[length] = 0;
	return true;
}

static bool IsWord (const char *text)
{
	if (!*text) return false;
	for (const char *p = text; *p; ++p)
		if (isspace ((unsigned char)*p) || *p == '"' || !isprint ((unsigned char)*p)) return false;
	return true;
}

/* qs.Component.field: the component and the field, both identifiers. */
static bool ReadBool (const char *text, bool *out);
static bool ScriptKey (const char *key, char *component, size_t component_size, char *field, size_t field_size)
{
	if (!key || strncmp (key, "qs.", 3)) return false;
	const char *dot = strchr (key + 3, '.');
	if (!dot || dot == key + 3 || !dot[1] || strchr (dot + 1, '.')) return false;
	const size_t cn = (size_t)(dot - (key + 3)), fn = strlen (dot + 1);
	if (cn >= component_size || fn >= field_size || cn >= EDITOR_SCRIPT_NAME || fn >= EDITOR_SCRIPT_NAME) return false;
	memcpy (component, key + 3, cn);
	component[cn] = 0;
	memcpy (field, dot + 1, fn + 1);
	for (const char *s = component; *s; ++s)
		if (!(isalnum ((unsigned char)*s) || *s == '_') || (s == component && !isalpha ((unsigned char)*s) && *s != '_')) return false;
	if (!(isalpha ((unsigned char)component[0]) || component[0] == '_')) return false;
	if (!(isalpha ((unsigned char)field[0]) || field[0] == '_')) return false;
	for (const char *s = field; *s; ++s)
		if (!(isalnum ((unsigned char)*s) || *s == '_')) return false;
	return true;
}

static char ScriptKind (const editor_node_t *node, const char *component, const char *field)
{
	const editor_script_component_t *schema = EditorScript_Find (component);
	if (schema)
		for (int i = 0; i < schema->nfields; ++i)
			if (!strcmp (schema->fields[i].name, field)) return schema->fields[i].kind;
	const editor_script_field_value_t *stored = EditorNode_ScriptField (node, component, field);
	return stored ? stored->kind : 0;
}

static bool ScriptGet (const editor_document_t *doc, editor_node_id_t id, const char *key, char *out, size_t size)
{
	char component[EDITOR_SCRIPT_NAME], field[EDITOR_SCRIPT_NAME];
	if (!ScriptKey (key, component, sizeof (component), field, sizeof (field))) return false;
	const editor_node_t *node = FindNode (doc, id);
	if (!node || !EditorNode_FindScript (node, component)) return false;
	const char kind = ScriptKind (node, component, field);
	if (!kind) return false;
	const editor_script_field_value_t *stored = EditorNode_ScriptField (node, component, field);
	switch (kind)
	{
	case 'b': snprintf (out, size, "%d", stored && stored->number != 0 ? 1 : 0); break;
	case 'v':
	{
		static const float zero[3];
		Numbers (out, size, stored ? stored->vector : zero, 3);
		break;
	}
	case 'e':
	case 's': snprintf (out, size, "%s", stored ? stored->text : ""); break;
	default: Number (out, size, stored ? stored->number : 0); break;
	}
	return true;
}

static bool ScriptSet (editor_document_t *doc, editor_node_id_t id, const char *key, const char *text, char *error, size_t error_size, char *note, size_t note_size)
{
	char component[EDITOR_SCRIPT_NAME], field[EDITOR_SCRIPT_NAME];
	if (!ScriptKey (key, component, sizeof (component), field, sizeof (field))) return false;
	editor_node_t *node = FindNode (doc, id);
	if (!node) { Say (error, error_size, "No such node"); return false; }
	const char kind = ScriptKind (node, component, field);
	if (!kind)
	{
		Say (error, error_size, EditorScript_Find (component) ? "%s has no field %s" : "the map's script does not declare %s", EditorScript_Find (component) ? component : component, field);
		return false;
	}
	if (!text) text = "";
	char value[EDITOR_SCRIPT_TEXT];
	if (!Trimmed (text, value, sizeof (value))) { Say (error, error_size, "%s: too long", key); return false; }
	float		number = 0, vector[3] = {0, 0, 0};
	const char *store = "";
	switch (kind)
	{
	case 'f':
		if (!ReadNumbers (value, &number, 1)) { Say (error, error_size, "%s: a number", key); return false; }
		break;
	case 'b':
	{
		bool on;
		if (!ReadBool (value, &on)) { Say (error, error_size, "%s: 1 or 0", key); return false; }
		number = on ? 1.0f : 0.0f;
		break;
	}
	case 'v':
		if (!ReadNumbers (value, vector, 3)) { Say (error, error_size, "%s: three numbers, x y z", key); return false; }
		break;
	case 'e':
		if (value[0] && strcmp (value, "world") && strcmp (value, "none") && !IsWord (value))
		{
			Say (error, error_size, "%s: a targetname, or nothing for the world", key);
			return false;
		}
		if (!strcmp (value, "world") || !strcmp (value, "none")) value[0] = 0;
		store = value;
		break;
	default:
		store = value;
		break;
	}
	const bool had = EditorNode_FindScript (node, component) != NULL;
	if (!had && !EditorScript_AddToNode (node, component))
	{
		Say (error, error_size, "%s: could not add %s", key, component);
		return false;
	}
	if (!EditorNode_SetScriptField (node, component, field, kind, number, vector, store))
	{
		Say (error, error_size, "%s: could not be set", key);
		return false;
	}
	if (!had) Say (note, note_size, "%s added", component);
	return true;
}

static bool ReadBool (const char *text, bool *out)
{
	static const char *const yes[] = {"1", "yes", "true", "on"}, *const no[] = {"0", "no", "false", "off"};
	for (int i = 0; i < 4; ++i)
	{
		if (!strcmp (text, yes[i])) { *out = true; return true; }
		if (!strcmp (text, no[i])) { *out = false; return true; }
	}
	return false;
}

static bool Unsaid (const float v[3]) { return v[0] == 0 && v[1] == 0 && v[2] == 0; }

/* The node of a parent given as an id or a name, or none. */
static bool ReadParent (const editor_document_t *doc, const char *text, editor_node_id_t *out)
{
	if (!strcmp (text, "none") || !strcmp (text, "0") || !*text) { *out = EDITOR_NODE_NONE; return true; }
	char		 *end;
	unsigned long id = strtoul (text, &end, 10);
	if (*end == 0 && end != text && FindNode (doc, (editor_node_id_t)id)) { *out = (editor_node_id_t)id; return true; }
	for (size_t i = 0; i < doc->num_nodes; ++i)
		if (doc->nodes[i].name && !strcmp (doc->nodes[i].name, text)) { *out = doc->nodes[i].id; return true; }
	return false;
}

/* Whether `ancestor` is `id` or above it. */
static bool Above (const editor_document_t *doc, editor_node_id_t ancestor, editor_node_id_t id)
{
	for (size_t steps = 0; id != EDITOR_NODE_NONE && steps <= doc->num_nodes; ++steps)
	{
		if (id == ancestor) return true;
		const editor_node_t *node = FindNode (doc, id);
		id = node ? node->parent : EDITOR_NODE_NONE;
	}
	return false;
}

bool EditorNodeFields_Set (editor_document_t *doc, editor_node_id_t id, const char *key, const char *text, char *error, size_t error_size,
	char *note, size_t note_size)
{
	Say (error, error_size, "");
	Say (note, note_size, "");
	if (key && !strncmp (key, "qs.", 3)) return ScriptSet (doc, id, key, text, error, error_size, note, note_size);
	const editor_node_field_t *field = EditorNodeFields_Find (key);
	if (!field) { Say (error, error_size, "No node field \"%s\"", key ? key : ""); return false; }
	editor_node_t *node = FindNode (doc, id);
	if (!node) { Say (error, error_size, "No such node"); return false; }
	if (!text) text = "";
	char value[256];
	if (!Trimmed (text, value, sizeof (value))) { Say (error, error_size, "%s: too long", field->key); return false; }
	const int which = (int)(field - fields);

	/* The node's own fields. */
	if (which == F_NAME)
	{
		if (!IsWord (value) || strlen (value) > 63) { Say (error, error_size, "name: one word of at most 63 characters"); return false; }
		for (size_t i = 0; i < doc->num_nodes; ++i)
			if (doc->nodes[i].id != id && doc->nodes[i].name && !strcmp (doc->nodes[i].name, value))
			{
				Say (error, error_size, "name: node %u is already called %s", (unsigned)doc->nodes[i].id, value);
				return false;
			}
		char *copy = strdup (value);
		if (!copy) { Say (error, error_size, "name: out of memory"); return false; }
		free (node->name);
		node->name = copy;
		return true;
	}
	if (which == F_PARENT)
	{
		editor_node_id_t parent;
		if (!ReadParent (doc, value, &parent)) { Say (error, error_size, "parent: no node %s (an id, a name, or none)", value); return false; }
		if (parent != EDITOR_NODE_NONE && Above (doc, id, parent))
		{
			Say (error, error_size, parent == id ? "parent: a node cannot be its own parent" : "parent: that node is under this one; it would make a loop");
			return false;
		}
		if (!EditorNode_SetParent (doc, id, parent)) { Say (error, error_size, "parent: could not be set"); return false; }
		return true;
	}

	/* A component's: read and check into a copy, then store it. */
	union
	{
		editor_comp_transform_t		transform;
		editor_comp_interactable_t	interactable;
		editor_comp_physics_joint_t joint;
		editor_comp_model_t			model;
		editor_comp_geometry_t		geometry;
	} c;
	const size_t size = EditorNode_ComponentSize (field->component);
	void		*existing = EditorNode_GetComponent (node, field->component);
	if (!size || size > sizeof (c)) { Say (error, error_size, "%s: cannot be set", field->key); return false; }
	if (existing) memcpy (&c, existing, size);
	else EditorNode_DefaultComponent (field->component, &c, size);
	float v[3];
	switch (which)
	{
	case F_ORIGIN:
	case F_ANGLES:
		if (!ReadNumbers (value, v, 3)) { Say (error, error_size, "%s: three numbers, x y z", field->key); return false; }
		memcpy (which == F_ORIGIN ? c.transform.origin : c.transform.angles, v, sizeof (v));
		break;
	case F_KIND:
		if (!IsWord (value) || strlen (value) >= sizeof (c.interactable.type))
		{
			Say (error, error_size, "interactable.kind: one word of at most %zu characters", sizeof (c.interactable.type) - 1);
			return false;
		}
		strcpy (c.interactable.type, value);
		break;
	case F_PROMPT:
		if (strlen (value) >= sizeof (c.interactable.prompt) || strchr (value, '"'))
		{
			Say (error, error_size, "interactable.prompt: at most %zu characters, no quotes", sizeof (c.interactable.prompt) - 1);
			return false;
		}
		strcpy (c.interactable.prompt, value);
		break;
	case F_STRENGTH:
	case F_MASS:
	case F_DAMPING:
		if (!ReadNumbers (value, v, 1) || v[0] < 0) { Say (error, error_size, "%s: a number, 0 or more", field->key); return false; }
		if (which == F_STRENGTH) c.interactable.strength = v[0];
		else if (which == F_MASS) c.joint.mass = v[0];
		else c.joint.damping = v[0];
		break;
	case F_JOINT_TYPE:
	{
		int type = -1;
		for (int i = 0; i < 3; ++i)
			if (!strcmp (value, joint_names[i])) type = i;
		if (type < 0) { Say (error, error_size, "joint.type: revolute, prismatic or fixed"); return false; }
		c.joint.type = (editor_joint_type_t)type;
		/* Limits already set are read in the new type's unit: a hinge's are
		 * degrees and cannot pass a half turn. */
		if (c.joint.type == EDITOR_JOINT_REVOLUTE && (c.joint.limits[0] < -180 || c.joint.limits[1] > 180))
		{
			Say (error, error_size, "joint.type: limits %g %g are beyond -180 to 180 degrees; set joint.limits first", c.joint.limits[0], c.joint.limits[1]);
			return false;
		}
		break;
	}
	case F_AXIS:
	{
		if (!ReadNumbers (value, v, 3)) { Say (error, error_size, "joint.axis: three numbers, x y z"); return false; }
		const float length = sqrtf (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
		if (!(length > 1e-6f)) { Say (error, error_size, "joint.axis: cannot be zero"); return false; }
		for (int i = 0; i < 3; ++i) c.joint.axis[i] = v[i] / length;
		if (fabsf (length - 1) > 1e-6f) Say (note, note_size, "axis made unit length");
		break;
	}
	case F_ANCHOR:
		if (!ReadNumbers (value, v, 3)) { Say (error, error_size, "joint.anchor: three numbers, x y z"); return false; }
		memcpy (c.joint.anchor, v, sizeof (v));
		break;
	case F_LIMITS:
		const bool turns = c.joint.type == EDITOR_JOINT_REVOLUTE;
		if (!ReadNumbers (value, v, 2)) { Say (error, error_size, "joint.limits: two numbers, lower upper (%s)", turns ? "degrees" : "units"); return false; }
		if (v[0] > v[1]) { Say (error, error_size, "joint.limits: lower (%g) is above upper (%g)", v[0], v[1]); return false; }
		if (turns && (v[0] < -180 || v[1] > 180)) { Say (error, error_size, "joint.limits: each within -180 to 180 degrees for a revolute joint"); return false; }
		c.joint.limits[0] = v[0];
		c.joint.limits[1] = v[1];
		if (c.joint.enable_limit != (v[0] < v[1])) Say (note, note_size, v[0] < v[1] ? "limits turned on" : "limits turned off");
		c.joint.enable_limit = v[0] < v[1];
		break;
	case F_ENABLE_LIMIT:
	{
		bool on;
		if (!ReadBool (value, &on)) { Say (error, error_size, "joint.enable_limit: 1 or 0"); return false; }
		if (on && !(c.joint.limits[0] < c.joint.limits[1]))
		{
			Say (error, error_size, "joint.enable_limit: set joint.limits to a range first");
			return false;
		}
		c.joint.enable_limit = on;
		break;
	}
	case F_STOP_PLAYER:
	{
		int mode = -1;
		if (!strcmp (value, "off") || !strcmp (value, "0") || !strcmp (value, "false") || !strcmp (value, "no")) mode = EDITOR_STOP_OFF;
		else if (!strcmp (value, "always") || !strcmp (value, "1") || !strcmp (value, "true") || !strcmp (value, "on") || !strcmp (value, "yes"))
			mode = EDITOR_STOP_ALWAYS;
		else if (!strcmp (value, "limits") || !strcmp (value, "2") || !strcmp (value, "at_limits") || !strcmp (value, "limit"))
			mode = EDITOR_STOP_LIMITS;
		if (mode < 0) { Say (error, error_size, "joint.stop_player: off, limits or always"); return false; }
		c.joint.stop_player = (editor_stop_mode_t)mode;
		break;
	}
	case F_MODEL_PATH:
		if (strlen (value) >= sizeof (c.model.path) || strchr (value, '"') || strchr (value, ' '))
		{
			Say (error, error_size, "model.path: one path of at most %zu characters", sizeof (c.model.path) - 1);
			return false;
		}
		strcpy (c.model.path, value);
		break;
	case F_MINS:
	case F_MAXS:
	{
		if (!ReadNumbers (value, v, 3)) { Say (error, error_size, "%s: three numbers, x y z", field->key); return false; }
		const float *other = which == F_MINS ? c.model.maxs : c.model.mins;
		if (!Unsaid (other) && !Unsaid (v))
			for (int i = 0; i < 3; ++i)
				if (which == F_MINS ? v[i] > other[i] : v[i] < other[i])
				{
					Say (error, error_size, "%s: mins must not be above maxs on any axis", field->key);
					return false;
				}
		memcpy (which == F_MINS ? c.model.mins : c.model.maxs, v, sizeof (v));
		break;
	}
	case F_REF:
	{
		bool ok = !strcmp (value, "worldspawn");
		if (!ok && value[0] == '*' && value[1])
		{
			ok = true;
			for (const char *p = value + 1; *p; ++p) ok &= isdigit ((unsigned char)*p) != 0;
		}
		if (!ok && value[0] && strlen (value) < sizeof (c.geometry.ref))
		{
			ok = isalpha ((unsigned char)value[0]) || value[0] == '_';
			for (const char *p = value + 1; ok && *p; ++p) ok = isalnum ((unsigned char)*p) || *p == '_';
		}
		if (!ok || strlen (value) >= sizeof (c.geometry.ref)) { Say (error, error_size, "geometry.ref: worldspawn, *N, or a brush name"); return false; }
		strcpy (c.geometry.ref, value);
		break;
	}
	default: Say (error, error_size, "%s: cannot be set", field->key); return false;
	}
	if (existing)
	{
		memcpy (existing, &c, size);
		return true;
	}
	if (!EditorNode_AddComponent (node, field->component, &c, size)) { Say (error, error_size, "%s: could not add the component", field->key); return false; }
	static const char *const names[EDITOR_COMP_COUNT] = {"", "Transform", "Interactable", "PhysicsJoint", "Model", "Geometry"};
	char added[64];
	snprintf (added, sizeof (added), "%s added", names[field->component]);
	if (note && note_size && *note)
	{
		char both[128];
		snprintf (both, sizeof (both), "%s; %s", added, note);
		Say (note, note_size, "%s", both);
	}
	else Say (note, note_size, "%s", added);
	return true;
}
