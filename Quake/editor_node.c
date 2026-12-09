/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "editor_node.h"
#include "editor_script.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include <math.h>
#include <stdarg.h>

static void CopyText (char *to, size_t size, const char *from);

void EditorNode_Init (editor_document_t *doc)
{
	memset (doc, 0, sizeof (*doc));
	doc->next_id = 1;
}

static void FreeNode (editor_node_t *node)
{
	free (node->name);
	free (node->children);
	for (size_t i = 0; i < node->num_components; ++i)
		free (node->components[i].data);
	free (node->components);
	for (size_t i = 0; i < node->num_scripts; ++i)
		free (node->scripts[i].fields);
	free (node->scripts);
}

void EditorNode_Free (editor_document_t *doc)
{
	for (size_t i = 0; i < doc->num_nodes; ++i)
		FreeNode (&doc->nodes[i]);
	free (doc->nodes);
	memset (doc, 0, sizeof (*doc));
}

static editor_node_t *AllocNode (editor_document_t *doc)
{
	if (doc->num_nodes == SIZE_MAX) return NULL;
	editor_node_t *grown = realloc (doc->nodes, (doc->num_nodes + 1) * sizeof (*grown));
	if (!grown) return NULL;
	doc->nodes = grown;
	editor_node_t *node = &doc->nodes[doc->num_nodes++];
	memset (node, 0, sizeof (*node));
	node->id = doc->next_id++;
	return node;
}

editor_node_id_t EditorNode_Create (editor_document_t *doc, const char *name, editor_node_id_t parent)
{
	editor_node_t *node = AllocNode (doc);
	if (!node) return EDITOR_NODE_NONE;
	if (name) node->name = strdup (name);
	node->parent = parent;
	if (parent != EDITOR_NODE_NONE)
	{
		editor_node_t *p = EditorNode_Get (doc, parent);
		if (p)
		{
			editor_node_id_t *grown = realloc (p->children, (p->num_children + 1) * sizeof (*grown));
			if (grown)
			{
				p->children = grown;
				p->children[p->num_children++] = node->id;
			}
		}
	}
	return node->id;
}

editor_node_id_t EditorNode_CreatePoint (editor_document_t *doc, const char *name, const float origin[3], editor_node_id_t parent)
{
	editor_node_id_t id = EditorNode_Create (doc, name, parent);
	if (id == EDITOR_NODE_NONE) return id;
	editor_node_t *node = EditorNode_Get (doc, id);
	editor_comp_transform_t xf = {0};
	if (origin) memcpy (xf.origin, origin, sizeof (xf.origin));
	xf.scale = 1.0f;
	EditorNode_AddComponent (node, EDITOR_COMP_TRANSFORM, &xf, sizeof (xf));
	return id;
}

editor_node_t *EditorNode_Get (editor_document_t *doc, editor_node_id_t id)
{
	for (size_t i = 0; i < doc->num_nodes; ++i)
		if (doc->nodes[i].id == id) return &doc->nodes[i];
	return NULL;
}

bool EditorNode_AddComponent (editor_node_t *node, editor_component_type_t type, const void *data, size_t size)
{
	if (EditorNode_GetComponent (node, type)) return false;
	editor_component_t *grown = realloc (node->components, (node->num_components + 1) * sizeof (*grown));
	if (!grown) return false;
	node->components = grown;
	editor_component_t *c = &node->components[node->num_components++];
	c->type = type;
	c->data = malloc (size);
	if (!c->data) { --node->num_components; return false; }
	memcpy (c->data, data, size);
	return true;
}

void *EditorNode_GetComponent (const editor_node_t *node, editor_component_type_t type)
{
	for (size_t i = 0; i < node->num_components; ++i)
		if (node->components[i].type == type) return node->components[i].data;
	return NULL;
}

bool EditorNode_RemoveComponent (editor_node_t *node, editor_component_type_t type)
{
	for (size_t i = 0; i < node->num_components; ++i)
	{
		if (node->components[i].type != type) continue;
		free (node->components[i].data);
		memmove (&node->components[i], &node->components[i + 1], (node->num_components - i - 1) * sizeof (*node->components));
		--node->num_components;
		return true;
	}
	return false;
}

/* ------------------------------------------------------------------------
 * Script components (a map's QuiverScript). Several may sit on one node,
 * so they are not an editor_component_type_t.
 * ---------------------------------------------------------------------- */

static bool ScriptIdent (const char *s)
{
	size_t n = 0;
	if (!s || !(isalpha ((unsigned char)s[0]) || s[0] == '_')) return false;
	for (; s[n]; ++n)
		if (!(isalnum ((unsigned char)s[n]) || s[n] == '_')) return false;
	return n > 0 && n < EDITOR_SCRIPT_NAME;
}

editor_script_instance_t *EditorNode_FindScript (const editor_node_t *node, const char *name)
{
	if (!node || !name) return NULL;
	for (size_t i = 0; i < node->num_scripts; ++i)
		if (!strcmp (node->scripts[i].name, name)) return &node->scripts[i];
	return NULL;
}

bool EditorNode_AddScript (editor_node_t *node, const char *name)
{
	if (!node || !ScriptIdent (name) || EditorNode_FindScript (node, name)) return false;
	editor_script_instance_t *grown = realloc (node->scripts, (node->num_scripts + 1) * sizeof (*grown));
	if (!grown) return false;
	node->scripts = grown;
	editor_script_instance_t *inst = &node->scripts[node->num_scripts++];
	memset (inst, 0, sizeof (*inst));
	memcpy (inst->name, name, strlen (name) + 1);
	return true;
}

bool EditorNode_RemoveScript (editor_node_t *node, const char *name)
{
	if (!node) return false;
	for (size_t i = 0; i < node->num_scripts; ++i)
	{
		if (strcmp (node->scripts[i].name, name ? name : "")) continue;
		free (node->scripts[i].fields);
		memmove (&node->scripts[i], &node->scripts[i + 1], (node->num_scripts - i - 1) * sizeof (*node->scripts));
		--node->num_scripts;
		return true;
	}
	return false;
}

const editor_script_field_value_t *EditorNode_ScriptField (const editor_node_t *node, const char *component, const char *field)
{
	const editor_script_instance_t *inst = EditorNode_FindScript (node, component);
	if (!inst || !field) return NULL;
	for (size_t i = 0; i < inst->num_fields; ++i)
		if (!strcmp (inst->fields[i].name, field)) return &inst->fields[i];
	return NULL;
}

bool EditorNode_SetScriptField (editor_node_t *node, const char *component, const char *field, char kind, float number, const float vector[3], const char *text)
{
	editor_script_instance_t *inst = EditorNode_FindScript (node, component);
	if (!inst || !ScriptIdent (field) || !strchr ("fbves", kind)) return false;
	if (kind == 'b') number = number != 0 ? 1.0f : 0.0f;
	/* Copied first: the caller may pass this field's own text or vector, and
	 * a new field may move the array. */
	float vector_copy[3] = {0, 0, 0};
	char  text_copy[EDITOR_SCRIPT_TEXT];
	text_copy[0] = 0;
	if (kind == 'v' && vector) memcpy (vector_copy, vector, sizeof (vector_copy));
	if ((kind == 's' || kind == 'e') && text) CopyText (text_copy, sizeof (text_copy), text);
	editor_script_field_value_t *slot = NULL;
	for (size_t i = 0; i < inst->num_fields; ++i)
		if (!strcmp (inst->fields[i].name, field)) slot = &inst->fields[i];
	if (!slot)
	{
		if (inst->num_fields >= EDITOR_SCRIPT_FIELDS) return false;
		editor_script_field_value_t *grown = realloc (inst->fields, (inst->num_fields + 1) * sizeof (*grown));
		if (!grown) return false;
		inst->fields = grown;
		slot = &inst->fields[inst->num_fields++];
		memset (slot, 0, sizeof (*slot));
		memcpy (slot->name, field, strlen (field) + 1);
	}
	slot->kind = kind;
	slot->number = kind == 'f' || kind == 'b' ? number : 0;
	if (kind == 'v') memcpy (slot->vector, vector_copy, sizeof (slot->vector));
	else memset (slot->vector, 0, sizeof (slot->vector));
	CopyText (slot->text, sizeof (slot->text), (kind == 's' || kind == 'e') ? text_copy : "");
	return true;
}

bool EditorNode_CopyScripts (editor_node_t *to, const editor_node_t *from)
{
	if (!to || !from) return false;
	for (size_t i = 0; i < from->num_scripts; ++i)
	{
		const editor_script_instance_t *src = &from->scripts[i];
		if (!EditorNode_AddScript (to, src->name)) return false;
		for (size_t f = 0; f < src->num_fields; ++f)
		{
			const editor_script_field_value_t *field = &src->fields[f];
			if (!EditorNode_SetScriptField (to, src->name, field->name, field->kind, field->number, field->vector, field->text)) return false;
		}
	}
	return true;
}

/* ------------------------------------------------------------------------
 * Hierarchy
 * ---------------------------------------------------------------------- */

static bool IsAncestor (editor_document_t *doc, editor_node_id_t ancestor, editor_node_id_t id)
{
	for (size_t depth = 0; id != EDITOR_NODE_NONE && depth <= doc->num_nodes; ++depth)
	{
		if (id == ancestor) return true;
		editor_node_t *n = EditorNode_Get (doc, id);
		if (!n) return false;
		id = n->parent;
	}
	return id != EDITOR_NODE_NONE; /* ran out of depth: a loop, refuse */
}

bool EditorNode_SetParent (editor_document_t *doc, editor_node_id_t id, editor_node_id_t parent)
{
	editor_node_t *node = EditorNode_Get (doc, id);
	if (!node) return false;
	if (parent == node->parent) return true;
	editor_node_t *np = NULL;
	if (parent != EDITOR_NODE_NONE)
	{
		np = EditorNode_Get (doc, parent);
		if (!np || IsAncestor (doc, id, parent)) return false;
		editor_node_id_t *grown = realloc (np->children, (np->num_children + 1) * sizeof (*grown));
		if (!grown) return false;
		np->children = grown;
		np->children[np->num_children++] = id;
	}
	editor_node_t *op = node->parent != EDITOR_NODE_NONE ? EditorNode_Get (doc, node->parent) : NULL;
	if (op)
		for (size_t i = 0; i < op->num_children; ++i)
			if (op->children[i] == id)
			{
				memmove (&op->children[i], &op->children[i + 1], (op->num_children - i - 1) * sizeof (*op->children));
				--op->num_children;
				break;
			}
	node->parent = parent;
	return true;
}

/* Deletes a node. Its children are not deleted: they take its parent, since
 * the hierarchy is a relation, not ownership. */
bool EditorNode_Destroy (editor_document_t *doc, editor_node_id_t id)
{
	size_t at = doc ? doc->num_nodes : 0;
	for (size_t i = 0; doc && i < doc->num_nodes; ++i)
		if (doc->nodes[i].id == id) at = i;
	if (!doc || at == doc->num_nodes) return false;
	const editor_node_id_t parent = doc->nodes[at].parent;
	editor_node_t		  *up = parent != EDITOR_NODE_NONE ? EditorNode_Get (doc, parent) : NULL;
	if (up == &doc->nodes[at]) up = NULL;
	for (size_t i = 0; i < doc->num_nodes; ++i)
		if (i != at && doc->nodes[i].parent == id) doc->nodes[i].parent = parent;
	if (up)
	{
		size_t kept = 0;
		for (size_t i = 0; i < up->num_children; ++i)
		{
			const bool remove = up->children[i] == id;
			const editor_node_t *child = EditorNode_Get (doc, up->children[i]);
			if (remove || (child && child->parent != parent)) continue;
			up->children[kept++] = up->children[i];
		}
		up->num_children = kept;
		for (size_t i = 0; i < doc->num_nodes; ++i)
		{
			if (i == at || doc->nodes[i].parent != parent) continue;
			bool listed = false;
			for (size_t c = 0; c < up->num_children; ++c) listed |= up->children[c] == doc->nodes[i].id;
			if (listed) continue;
			editor_node_id_t *grown = realloc (up->children, (up->num_children + 1) * sizeof (*grown));
			if (grown)
			{
				up->children = grown;
				up->children[up->num_children++] = doc->nodes[i].id;
			}
		}
	}
	FreeNode (&doc->nodes[at]);
	memmove (&doc->nodes[at], &doc->nodes[at + 1], (doc->num_nodes - at - 1) * sizeof (*doc->nodes));
	--doc->num_nodes;
	return true;
}

/* ------------------------------------------------------------------------
 * Components
 * ---------------------------------------------------------------------- */

static const char *CompName (editor_component_type_t t)
{
	switch (t)
	{
	case EDITOR_COMP_TRANSFORM: return "Transform";
	case EDITOR_COMP_INTERACTABLE: return "Interactable";
	case EDITOR_COMP_PHYSICS_JOINT: return "PhysicsJoint";
	case EDITOR_COMP_MODEL: return "Model";
	case EDITOR_COMP_GEOMETRY: return "Geometry";
	default: return "Unknown";
	}
}

static editor_component_type_t CompFromName (const char *s)
{
	if (!strcmp (s, "Transform")) return EDITOR_COMP_TRANSFORM;
	if (!strcmp (s, "Interactable")) return EDITOR_COMP_INTERACTABLE;
	if (!strcmp (s, "PhysicsJoint")) return EDITOR_COMP_PHYSICS_JOINT;
	if (!strcmp (s, "Model")) return EDITOR_COMP_MODEL;
	if (!strcmp (s, "Geometry")) return EDITOR_COMP_GEOMETRY;
	return EDITOR_COMP_NONE;
}

size_t EditorNode_ComponentSize (editor_component_type_t type)
{
	switch (type)
	{
	case EDITOR_COMP_TRANSFORM: return sizeof (editor_comp_transform_t);
	case EDITOR_COMP_INTERACTABLE: return sizeof (editor_comp_interactable_t);
	case EDITOR_COMP_PHYSICS_JOINT: return sizeof (editor_comp_physics_joint_t);
	case EDITOR_COMP_MODEL: return sizeof (editor_comp_model_t);
	case EDITOR_COMP_GEOMETRY: return sizeof (editor_comp_geometry_t);
	default: return 0;
	}
}

static void CopyText (char *to, size_t size, const char *from)
{
	size_t n = strlen (from);
	if (n >= size) n = size - 1;
	memcpy (to, from, n);
	to[n] = 0;
}

void EditorNode_DefaultComponent (editor_component_type_t type, void *out, size_t size)
{
	if (size < EditorNode_ComponentSize (type) || !EditorNode_ComponentSize (type)) return;
	memset (out, 0, size);
	switch (type)
	{
	case EDITOR_COMP_TRANSFORM: ((editor_comp_transform_t *)out)->scale = 1.0f; break;
	case EDITOR_COMP_INTERACTABLE:
		CopyText (((editor_comp_interactable_t *)out)->type, sizeof (((editor_comp_interactable_t *)out)->type), "grab");
		((editor_comp_interactable_t *)out)->strength = 1.0f;
		break;
	case EDITOR_COMP_PHYSICS_JOINT:
		((editor_comp_physics_joint_t *)out)->type = EDITOR_JOINT_REVOLUTE;
		((editor_comp_physics_joint_t *)out)->axis[2] = 1.0f;
		break;
	default: break;
	}
}

/* ------------------------------------------------------------------------
 * Serialization. Schema, version 2:
 *
 * { "version": 2,
 *   "nodes": [
 *     { "id": 1, "name": "door", "parent": 0,
 *       "components": [
 *         { "type": "Transform", "origin": [x,y,z], "angles": [p,y,r], "scale": 1 },
 *         { "type": "Interactable", "kind": "grab", "prompt": "Open", "strength": 1 },
 *         { "type": "PhysicsJoint", "joint": "revolute", "axis": [x,y,z],
 *           "anchor": [x,y,z], "limits": [lower, upper], "enableLimit": true,
 *           "mass": 40, "damping": 1, "stopPlayer": "off" },
 *         { "type": "Model", "path": "progs/door.mdl", "mins": [..], "maxs": [..] },
 *         { "type": "Geometry", "ref": "*1" },
 *         { "type": "Spin", "turns": 1.5, "axis": [0,0,1], "fast": true } ] } ] }
 *
 * A component whose type is not one of those five is a script component: its
 * other keys are its fields (a number, a bool, a vector of three, or a
 * string). Every key but "type" may be left out, and keys not listed are
 * ignored on the five. Version 1 files have only {"type": ...} for a component.
 * ---------------------------------------------------------------------- */

typedef struct
{
	char  *s;
	size_t length, room;
	bool   failed;
} sbuf_t;

static void Put (sbuf_t *b, const char *fmt, ...)
{
	if (b->failed) return;
	va_list ap;
	va_start (ap, fmt);
	char	tmp[512];
	int		n = vsnprintf (tmp, sizeof (tmp), fmt, ap);
	va_end (ap);
	if (n < 0 || n >= (int)sizeof (tmp)) { b->failed = true; return; }
	if (b->length + (size_t)n + 1 > b->room)
	{
		size_t room = b->room ? b->room * 2 : 1024;
		while (room < b->length + (size_t)n + 1)
			room *= 2;
		char *grown = realloc (b->s, room);
		if (!grown) { b->failed = true; return; }
		b->s = grown;
		b->room = room;
	}
	memcpy (b->s + b->length, tmp, (size_t)n + 1);
	b->length += (size_t)n;
}

static void PutString (sbuf_t *b, const char *text)
{
	Put (b, "\"");
	for (; *text; ++text)
	{
		const unsigned char c = (unsigned char)*text;
		if (c == '"' || c == '\\') Put (b, "\\%c", c);
		else if (c == '\n') Put (b, "\\n");
		else if (c == '\t') Put (b, "\\t");
		else if (c < 0x20) Put (b, "\\u%04x", c);
		else Put (b, "%c", c);
	}
	Put (b, "\"");
}

static void PutFloats (sbuf_t *b, const char *key, const float *v, int n)
{
	Put (b, ",\"%s\":[", key);
	for (int i = 0; i < n; ++i)
		Put (b, "%s%.9g", i ? "," : "", isfinite (v[i]) ? v[i] : 0.0f);
	Put (b, "]");
}

static void PutFloat (sbuf_t *b, const char *key, float v)
{
	Put (b, ",\"%s\":%.9g", key, isfinite (v) ? v : 0.0f);
}

static void PutText (sbuf_t *b, const char *key, const char *v)
{
	Put (b, ",\"%s\":", key);
	PutString (b, v);
}

static const char *JointName (editor_joint_type_t t)
{
	return t == EDITOR_JOINT_PRISMATIC ? "prismatic" : t == EDITOR_JOINT_FIXED ? "fixed" : "revolute";
}

static const char *StopName (editor_stop_mode_t mode)
{
	return mode == EDITOR_STOP_ALWAYS ? "always" : mode == EDITOR_STOP_LIMITS ? "limits" : "off";
}

static void PutComponent (sbuf_t *b, const editor_component_t *c)
{
	Put (b, "{\"type\":\"%s\"", CompName (c->type));
	switch (c->type)
	{
	case EDITOR_COMP_TRANSFORM:
	{
		const editor_comp_transform_t *t = c->data;
		PutFloats (b, "origin", t->origin, 3);
		PutFloats (b, "angles", t->angles, 3);
		PutFloat (b, "scale", t->scale);
		break;
	}
	case EDITOR_COMP_INTERACTABLE:
	{
		const editor_comp_interactable_t *i = c->data;
		PutText (b, "kind", i->type);
		PutText (b, "prompt", i->prompt);
		PutFloat (b, "strength", i->strength);
		break;
	}
	case EDITOR_COMP_PHYSICS_JOINT:
	{
		const editor_comp_physics_joint_t *j = c->data;
		PutText (b, "joint", JointName (j->type));
		PutFloats (b, "axis", j->axis, 3);
		PutFloats (b, "anchor", j->anchor, 3);
		PutFloats (b, "limits", j->limits, 2);
		Put (b, ",\"enableLimit\":%s", j->enable_limit ? "true" : "false");
		PutFloat (b, "mass", j->mass);
		PutFloat (b, "damping", j->damping);
		Put (b, ",\"stopPlayer\":\"%s\"", StopName (j->stop_player));
		break;
	}
	case EDITOR_COMP_MODEL:
	{
		const editor_comp_model_t *m = c->data;
		PutText (b, "path", m->path);
		PutFloats (b, "mins", m->mins, 3);
		PutFloats (b, "maxs", m->maxs, 3);
		break;
	}
	case EDITOR_COMP_GEOMETRY: PutText (b, "ref", ((const editor_comp_geometry_t *)c->data)->ref); break;
	default: break;
	}
	Put (b, "}");
}

static const editor_script_field_value_t *ScriptStored (const editor_script_instance_t *inst, const char *name)
{
	for (size_t i = 0; i < inst->num_fields; ++i)
		if (!strcmp (inst->fields[i].name, name)) return &inst->fields[i];
	return NULL;
}

static void PutScriptField (sbuf_t *b, const editor_script_field_value_t *field)
{
	if (!field) return;
	switch (field->kind)
	{
	case 'b': Put (b, ",\"%s\":%s", field->name, field->number != 0 ? "true" : "false"); break;
	case 'v': PutFloats (b, field->name, field->vector, 3); break;
	case 'e':
	case 's': PutText (b, field->name, field->text); break;
	default: PutFloat (b, field->name, field->number); break;
	}
}

/* Schema order when the map's script declares it, then any field the file
 * had that the script does not, so a value is not dropped because the script
 * was read after the nodes. */
static void PutScript (sbuf_t *b, const editor_script_instance_t *inst)
{
	const editor_script_component_t *schema = EditorScript_Find (inst->name);
	Put (b, "{\"type\":\"%s\"", inst->name);
	if (schema)
		for (int i = 0; i < schema->nfields; ++i)
			PutScriptField (b, ScriptStored (inst, schema->fields[i].name));
	for (size_t i = 0; i < inst->num_fields; ++i)
	{
		bool known = false;
		if (schema)
			for (int k = 0; k < schema->nfields && !known; ++k)
				known = !strcmp (schema->fields[k].name, inst->fields[i].name);
		if (!known) PutScriptField (b, &inst->fields[i]);
	}
	Put (b, "}");
}

bool EditorNode_Serialize (const editor_document_t *doc, char **out, size_t *out_length)
{
	if (!doc || !out || !out_length) return false;
	sbuf_t b = {0};
	Put (&b, "{\"version\":2,\"nodes\":[");
	for (size_t i = 0; i < doc->num_nodes; ++i)
	{
		const editor_node_t *node = &doc->nodes[i];
		Put (&b, "%s\n{\"id\":%u,\"name\":", i ? "," : "", node->id);
		PutString (&b, node->name ? node->name : "");
		Put (&b, ",\"parent\":%u,\"components\":[", node->parent);
		bool any = false;
		for (size_t c = 0; c < node->num_components; ++c)
		{
			if (any) Put (&b, ",");
			any = true;
			PutComponent (&b, &node->components[c]);
		}
		for (size_t c = 0; c < node->num_scripts; ++c)
		{
			if (any) Put (&b, ",");
			any = true;
			PutScript (&b, &node->scripts[c]);
		}
		Put (&b, "]}");
	}
	Put (&b, "\n]}\n");
	if (b.failed)
	{
		free (b.s);
		return false;
	}
	*out = b.s;
	*out_length = b.length;
	return true;
}

/* ------------------------------------------------------------------------
 * Parsing: a small JSON reader. Anything it does not know is skipped.
 * ---------------------------------------------------------------------- */

typedef struct
{
	const char *p, *end;
	int			depth;
} reader_t;

#define JSON_DEPTH 32

static void Ws (reader_t *r)
{
	while (r->p < r->end && isspace ((unsigned char)*r->p))
		++r->p;
}

static bool Eat (reader_t *r, char c)
{
	Ws (r);
	if (r->p < r->end && *r->p == c) { ++r->p; return true; }
	return false;
}

static bool Peek (reader_t *r, char c)
{
	Ws (r);
	return r->p < r->end && *r->p == c;
}

/* A string into out (cut to fit, always ended); NULL out to skip. */
static bool ReadString (reader_t *r, char *out, size_t size)
{
	if (!Eat (r, '"')) return false;
	size_t n = 0;
	while (r->p < r->end && *r->p != '"')
	{
		char c = *r->p++;
		if (c == '\\')
		{
			if (r->p >= r->end) return false;
			c = *r->p++;
			switch (c)
			{
			case 'n': c = '\n'; break;
			case 't': c = '\t'; break;
			case 'r': c = '\r'; break;
			case 'b': c = '\b'; break;
			case 'f': c = '\f'; break;
			case 'u':
			{
				unsigned v = 0;
				for (int i = 0; i < 4; ++i)
				{
					if (r->p >= r->end || !isxdigit ((unsigned char)*r->p)) return false;
					const char h = *r->p++;
					v = v * 16 + (unsigned)(h <= '9' ? h - '0' : (h | 32) - 'a' + 10);
				}
				c = v < 0x80 && v ? (char)v : '?';
				break;
			}
			default: break; /* \" \\ \/ as they are */
			}
		}
		if (out && n + 1 < size) out[n++] = c;
	}
	if (r->p >= r->end) return false;
	++r->p;
	if (out && size) out[n] = 0;
	return true;
}

static bool ReadNumber (reader_t *r, double *out)
{
	Ws (r);
	char n = 0, tmp[64];
	while (r->p < r->end && (isdigit ((unsigned char)*r->p) || strchr ("+-.eE", *r->p)))
	{
		if (n >= (char)sizeof (tmp) - 1) return false;
		tmp[(int)n++] = *r->p++;
	}
	if (!n) return false;
	tmp[(int)n] = 0;
	char *e;
	const double v = strtod (tmp, &e);
	if (*e || !isfinite (v)) return false;
	*out = v;
	return true;
}

static bool SkipValue (reader_t *r);

static bool SkipContainer (reader_t *r, char open, char close)
{
	if (++r->depth > JSON_DEPTH) return false;
	if (!Eat (r, open)) return false;
	if (Eat (r, close)) { --r->depth; return true; }
	for (;;)
	{
		if (open == '{' && (!ReadString (r, NULL, 0) || !Eat (r, ':'))) return false;
		if (!SkipValue (r)) return false;
		if (Eat (r, ',')) continue;
		if (!Eat (r, close)) return false;
		--r->depth;
		return true;
	}
}

static bool SkipValue (reader_t *r)
{
	Ws (r);
	if (r->p >= r->end) return false;
	if (*r->p == '"') return ReadString (r, NULL, 0);
	if (*r->p == '{') return SkipContainer (r, '{', '}');
	if (*r->p == '[') return SkipContainer (r, '[', ']');
	static const char *const words[] = {"true", "false", "null"};
	for (int i = 0; i < 3; ++i)
	{
		const size_t n = strlen (words[i]);
		if ((size_t)(r->end - r->p) >= n && !memcmp (r->p, words[i], n)) { r->p += n; return true; }
	}
	double v;
	return ReadNumber (r, &v);
}

static bool ReadBool (reader_t *r, bool *out)
{
	Ws (r);
	if ((size_t)(r->end - r->p) >= 4 && !memcmp (r->p, "true", 4)) { r->p += 4; *out = true; return true; }
	if ((size_t)(r->end - r->p) >= 5 && !memcmp (r->p, "false", 5)) { r->p += 5; *out = false; return true; }
	double v;
	if (!ReadNumber (r, &v)) return false;
	*out = v != 0;
	return true;
}

/* Up to n numbers of an array into v; extra ones are skipped, and a value that
 * is not an array is skipped and leaves v alone. */
static bool ReadFloats (reader_t *r, float *v, int n, bool *had)
{
	if (!Peek (r, '[')) return SkipValue (r);
	++r->p;
	float got[4] = {0};
	int	  count = 0;
	bool  ok = true;
	if (!Eat (r, ']'))
	{
		for (;;)
		{
			double d;
			if (Peek (r, '"') || Peek (r, '[') || Peek (r, '{'))
			{
				if (!SkipValue (r)) return false;
				ok = false;
			}
			else if (!ReadNumber (r, &d)) return false;
			else if (count < n) got[count++] = (float)d;
			else ++count;
			if (Eat (r, ',')) continue;
			if (!Eat (r, ']')) return false;
			break;
		}
	}
	if (ok && count >= n)
	{
		memcpy (v, got, (size_t)n * sizeof (float));
		if (had) *had = true;
	}
	return true;
}

static bool ReadFloat (reader_t *r, float *v, bool *had)
{
	if (Peek (r, '"') || Peek (r, '[') || Peek (r, '{') || Peek (r, 't') || Peek (r, 'f') || Peek (r, 'n')) return SkipValue (r);
	double d;
	if (!ReadNumber (r, &d)) return false;
	*v = (float)d;
	if (had) *had = true;
	return true;
}

/* Every key a component may have, with whether the file said it. */
typedef struct
{
	char	 type[32], kind[32], prompt[64], joint[32], path[128], ref[64];
	float	 origin[3], angles[3], scale, strength, axis[3], anchor[3], limits[2], mass, damping, mins[3], maxs[3];
	bool	 has_scale, has_strength, has_axis, has_limits, has_enable, enable, has_mass, has_damping, has_stop, has_mins, has_maxs, has_origin, has_angles, has_anchor;
	bool	 has_kind, has_prompt, has_joint, has_path, has_ref;
	int		 stop_player;
} bag_t;

/* A script field met while reading a component, in the order the file says
 * it. Known keys (origin, axis, ...) fill the bag and one of these. */
typedef struct
{
	char  name[EDITOR_SCRIPT_NAME];
	char  kind;
	float number;
	float vector[3];
	char  text[EDITOR_SCRIPT_TEXT];
} scratch_field_t;

static bool Remember (scratch_field_t *extra, int *nextra, const char *key, char kind, float number, const float *vector, const char *text)
{
	if (!extra || !nextra || *nextra >= EDITOR_SCRIPT_FIELDS || !ScriptIdent (key) || !strcmp (key, "type")) return true;
	for (int i = 0; i < *nextra; ++i)
		if (!strcmp (extra[i].name, key)) return true;
	scratch_field_t *f = &extra[(*nextra)++];
	memset (f, 0, sizeof (*f));
	memcpy (f->name, key, strlen (key) + 1);
	f->kind = kind;
	f->number = number;
	if (kind == 'v' && vector) memcpy (f->vector, vector, sizeof (f->vector));
	if ((kind == 's' || kind == 'e') && text) CopyText (f->text, sizeof (f->text), text);
	return true;
}

static bool ReadScriptValue (reader_t *r, scratch_field_t *f)
{
	if (Peek (r, '"')) { f->kind = 's'; return ReadString (r, f->text, sizeof (f->text)); }
	if (Peek (r, 't') || Peek (r, 'f'))
	{
		bool on;
		if (!ReadBool (r, &on)) return false;
		f->kind = 'b';
		f->number = on ? 1.0f : 0.0f;
		return true;
	}
	if (Peek (r, '['))
	{
		bool had = false;
		if (!ReadFloats (r, f->vector, 3, &had)) return false;
		if (had) f->kind = 'v';
		return true;
	}
	if (Peek (r, '{') || Peek (r, 'n')) return SkipValue (r);
	double d;
	if (!ReadNumber (r, &d)) return false;
	f->kind = 'f';
	f->number = (float)d;
	return true;
}

static bool ReadComponentObject (reader_t *r, bag_t *g, scratch_field_t *extra, int *nextra)
{
	memset (g, 0, sizeof (*g));
	if (nextra) *nextra = 0;
	if (!Eat (r, '{')) return false;
	if (Eat (r, '}')) return true;
	for (;;)
	{
		char key[48];
		if (!ReadString (r, key, sizeof (key)) || !Eat (r, ':')) return false;
		bool ok = true;
#define STR(name, field, flag)                                  \
	if (!strcmp (key, name) && Peek (r, '"'))                   \
	{                                                           \
		ok = ReadString (r, g->field, sizeof (g->field));       \
		flag = true;                                            \
		if (ok) Remember (extra, nextra, key, 's', 0, NULL, g->field); \
	}                                                           \
	else
		if (!strcmp (key, "type") && Peek (r, '"')) ok = ReadString (r, g->type, sizeof (g->type));
		else STR ("kind", kind, g->has_kind)
		STR ("prompt", prompt, g->has_prompt)
		STR ("joint", joint, g->has_joint)
		STR ("path", path, g->has_path)
		STR ("ref", ref, g->has_ref)
		if (!strcmp (key, "origin")) { ok = ReadFloats (r, g->origin, 3, &g->has_origin); if (ok && g->has_origin) Remember (extra, nextra, key, 'v', 0, g->origin, NULL); }
		else if (!strcmp (key, "angles")) { ok = ReadFloats (r, g->angles, 3, &g->has_angles); if (ok && g->has_angles) Remember (extra, nextra, key, 'v', 0, g->angles, NULL); }
		else if (!strcmp (key, "scale")) { ok = ReadFloat (r, &g->scale, &g->has_scale); if (ok && g->has_scale) Remember (extra, nextra, key, 'f', g->scale, NULL, NULL); }
		else if (!strcmp (key, "strength")) { ok = ReadFloat (r, &g->strength, &g->has_strength); if (ok && g->has_strength) Remember (extra, nextra, key, 'f', g->strength, NULL, NULL); }
		else if (!strcmp (key, "axis")) { ok = ReadFloats (r, g->axis, 3, &g->has_axis); if (ok && g->has_axis) Remember (extra, nextra, key, 'v', 0, g->axis, NULL); }
		else if (!strcmp (key, "anchor")) { ok = ReadFloats (r, g->anchor, 3, &g->has_anchor); if (ok && g->has_anchor) Remember (extra, nextra, key, 'v', 0, g->anchor, NULL); }
		else if (!strcmp (key, "limits")) ok = ReadFloats (r, g->limits, 2, &g->has_limits);
		else if (!strcmp (key, "enableLimit") && (Peek (r, 't') || Peek (r, 'f') || isdigit ((unsigned char)(r->p < r->end ? *r->p : 0))))
		{
			ok = ReadBool (r, &g->enable);
			g->has_enable = true;
			if (ok) Remember (extra, nextra, key, 'b', g->enable ? 1.0f : 0.0f, NULL, NULL);
		}
		else if (!strcmp (key, "mass")) { ok = ReadFloat (r, &g->mass, &g->has_mass); if (ok && g->has_mass) Remember (extra, nextra, key, 'f', g->mass, NULL, NULL); }
		else if (!strcmp (key, "damping")) { ok = ReadFloat (r, &g->damping, &g->has_damping); if (ok && g->has_damping) Remember (extra, nextra, key, 'f', g->damping, NULL, NULL); }
		else if (!strcmp (key, "stopPlayer"))
		{
			if (Peek (r, '"'))
			{
				char word[32];
				ok = ReadString (r, word, sizeof (word));
				if (ok)
					g->stop_player = !strcmp (word, "always") || !strcmp (word, "on") ? EDITOR_STOP_ALWAYS
									 : !strcmp (word, "limits") || !strcmp (word, "at_limits") || !strcmp (word, "limit") ? EDITOR_STOP_LIMITS
																													  : EDITOR_STOP_OFF;
			}
			else if (Peek (r, 't') || Peek (r, 'f'))
			{
				bool on;
				ok = ReadBool (r, &on);
				if (ok) g->stop_player = on ? EDITOR_STOP_ALWAYS : EDITOR_STOP_OFF;
			}
			else if (r->p < r->end && (isdigit ((unsigned char)*r->p) || *r->p == '-' || *r->p == '.'))
			{
				double v;
				ok = ReadNumber (r, &v);
				if (ok)
				{
					const int n = (int)v;
					g->stop_player = n == EDITOR_STOP_LIMITS ? EDITOR_STOP_LIMITS : n == EDITOR_STOP_ALWAYS ? EDITOR_STOP_ALWAYS : EDITOR_STOP_OFF;
				}
			}
			else ok = SkipValue (r);
			if (ok)
			{
				g->has_stop = true;
				Remember (extra, nextra, key, 'f', (float)g->stop_player, NULL, NULL);
			}
		}
		else if (!strcmp (key, "mins")) { ok = ReadFloats (r, g->mins, 3, &g->has_mins); if (ok && g->has_mins) Remember (extra, nextra, key, 'v', 0, g->mins, NULL); }
		else if (!strcmp (key, "maxs")) { ok = ReadFloats (r, g->maxs, 3, &g->has_maxs); if (ok && g->has_maxs) Remember (extra, nextra, key, 'v', 0, g->maxs, NULL); }
		else if (ScriptIdent (key) && extra && nextra && *nextra < EDITOR_SCRIPT_FIELDS)
		{
			scratch_field_t got;
			memset (&got, 0, sizeof (got));
			ok = ReadScriptValue (r, &got);
			if (ok && got.kind) Remember (extra, nextra, key, got.kind, got.number, got.vector, got.text);
		}
		else ok = SkipValue (r);
#undef STR
		if (!ok) return false;
		if (Eat (r, ',')) continue;
		return Eat (r, '}');
	}
}

static void Finite (float *v, int n)
{
	for (int i = 0; i < n; ++i)
		if (!isfinite (v[i])) v[i] = 0;
}

/* A component of what the file said and the defaults for the rest. */
static bool AddFromBag (editor_node_t *node, editor_component_type_t type, const bag_t *g)
{
	union
	{
		editor_comp_transform_t	   t;
		editor_comp_interactable_t i;
		editor_comp_physics_joint_t j;
		editor_comp_model_t		   m;
		editor_comp_geometry_t	   geo;
	} c;
	EditorNode_DefaultComponent (type, &c, sizeof (c));
	switch (type)
	{
	case EDITOR_COMP_TRANSFORM:
		if (g->has_origin) memcpy (c.t.origin, g->origin, sizeof (c.t.origin));
		if (g->has_angles) memcpy (c.t.angles, g->angles, sizeof (c.t.angles));
		if (g->has_scale) c.t.scale = g->scale;
		break;
	case EDITOR_COMP_INTERACTABLE:
		if (g->has_kind) CopyText (c.i.type, sizeof (c.i.type), g->kind);
		if (g->has_prompt) CopyText (c.i.prompt, sizeof (c.i.prompt), g->prompt);
		if (g->has_strength) c.i.strength = g->strength;
		break;
	case EDITOR_COMP_PHYSICS_JOINT:
		if (g->has_joint)
			c.j.type = !strcmp (g->joint, "prismatic") ? EDITOR_JOINT_PRISMATIC : !strcmp (g->joint, "fixed") ? EDITOR_JOINT_FIXED : EDITOR_JOINT_REVOLUTE;
		if (g->has_axis) memcpy (c.j.axis, g->axis, sizeof (c.j.axis));
		if (g->has_anchor) memcpy (c.j.anchor, g->anchor, sizeof (c.j.anchor));
		if (g->has_limits) memcpy (c.j.limits, g->limits, sizeof (c.j.limits));
		/* Limits said and no enableLimit: they are meant, unless 0/0. */
		c.j.enable_limit = g->has_enable ? g->enable : (g->has_limits && g->limits[0] != g->limits[1]);
		if (g->has_mass) c.j.mass = g->mass;
		if (g->has_damping) c.j.damping = g->damping;
		if (g->has_stop) c.j.stop_player = (editor_stop_mode_t)g->stop_player;
		break;
	case EDITOR_COMP_MODEL:
		if (g->has_path) CopyText (c.m.path, sizeof (c.m.path), g->path);
		if (g->has_mins) memcpy (c.m.mins, g->mins, sizeof (c.m.mins));
		if (g->has_maxs) memcpy (c.m.maxs, g->maxs, sizeof (c.m.maxs));
		break;
	case EDITOR_COMP_GEOMETRY:
		if (g->has_ref) CopyText (c.geo.ref, sizeof (c.geo.ref), g->ref);
		break;
	default: return true;
	}
	if (type == EDITOR_COMP_TRANSFORM) { Finite (c.t.origin, 3); Finite (c.t.angles, 3); }
	if (type == EDITOR_COMP_PHYSICS_JOINT) { Finite (c.j.axis, 3); Finite (c.j.anchor, 3); Finite (c.j.limits, 2); Finite (&c.j.mass, 1); Finite (&c.j.damping, 1); }
	if (type == EDITOR_COMP_MODEL) { Finite (c.m.mins, 3); Finite (c.m.maxs, 3); }
	if (type == EDITOR_COMP_INTERACTABLE) Finite (&c.i.strength, 1);
	return EditorNode_AddComponent (node, type, &c, EditorNode_ComponentSize (type));
}

static const scratch_field_t *ScratchFind (const scratch_field_t *extra, int count, const char *name)
{
	for (int i = 0; i < count; ++i)
		if (!strcmp (extra[i].name, name)) return &extra[i];
	return NULL;
}

/* A component the five built-in types do not name. Its fields are whatever
 * the file said; if the map's script declares it, those fields are stored in
 * the script's order and the ones the file left out are the defaults. */
static bool AddScriptFrom (editor_node_t *node, const char *type, const scratch_field_t *extra, int nextra)
{
	if (!EditorNode_AddScript (node, type)) return false;
	const editor_script_component_t *schema = EditorScript_Find (type);
	if (!schema)
	{
		for (int i = 0; i < nextra; ++i)
			if (!EditorNode_SetScriptField (node, type, extra[i].name, extra[i].kind, extra[i].number, extra[i].vector, extra[i].text)) return false;
		return true;
	}
	for (int i = 0; i < schema->nfields; ++i)
	{
		const editor_script_field_t *field = &schema->fields[i];
		const scratch_field_t		 *got = ScratchFind (extra, nextra, field->name);
		float						  number = 0, vector[3] = {0, 0, 0};
		const char					 *text = "";
		bool						  compatible = got == NULL;
		if (got)
		{
			const bool number_ok = (got->kind == 'f' || got->kind == 'b') && (field->kind == 'f' || field->kind == 'b');
			const bool text_ok = (got->kind == 's' || got->kind == 'e') && (field->kind == 's' || field->kind == 'e');
			compatible = number_ok || text_ok || got->kind == field->kind;
			if (compatible)
			{
				number = field->kind == 'b' ? (got->number != 0) : got->number;
				memcpy (vector, got->vector, sizeof (vector));
				text = got->text;
			}
		}
		if (!compatible) { number = 0; text = ""; memset (vector, 0, sizeof (vector)); }
		if (!EditorNode_SetScriptField (node, type, field->name, field->kind, number, vector, text)) return false;
	}
	for (int i = 0; i < nextra; ++i)
	{
		bool known = false;
		for (int k = 0; k < schema->nfields && !known; ++k)
			known = !strcmp (schema->fields[k].name, extra[i].name);
		if (!known && !EditorNode_SetScriptField (node, type, extra[i].name, extra[i].kind, extra[i].number, extra[i].vector, extra[i].text)) return false;
	}
	return true;
}

static bool ReadNode (reader_t *r, editor_document_t *doc, editor_node_id_t *parents, size_t *parent_room)
{
	if (!Eat (r, '{')) return false;
	editor_node_t *node = AllocNode (doc);
	if (!node) return false;
	const size_t index = doc->num_nodes - 1;
	unsigned	 id = 0, parent = 0;
	if (index >= *parent_room) return false;
	if (!Eat (r, '}'))
	{
		for (;;)
		{
			char key[48];
			if (!ReadString (r, key, sizeof (key)) || !Eat (r, ':')) return false;
			bool ok = true;
			double d;
			if (!strcmp (key, "id") || !strcmp (key, "parent"))
			{
				if (Peek (r, '"') || Peek (r, '[') || Peek (r, '{') || Peek (r, 't') || Peek (r, 'f') || Peek (r, 'n')) ok = SkipValue (r);
				else if ((ok = ReadNumber (r, &d)))
				{
					const unsigned v = d >= 0 && d < 4294967295.0 ? (unsigned)d : 0;
					if (key[0] == 'i') id = v;
					else parent = v;
				}
			}
			else if (!strcmp (key, "name"))
			{
				if (Peek (r, '"'))
				{
					char name[128];
					ok = ReadString (r, name, sizeof (name));
					free (node->name);
					node->name = ok && name[0] ? strdup (name) : NULL;
				}
				else ok = SkipValue (r);
			}
			else if (!strcmp (key, "components") && Peek (r, '['))
			{
				++r->p;
				if (!Eat (r, ']'))
					for (;;)
					{
						bag_t *g = malloc (sizeof (*g));
						scratch_field_t extra[EDITOR_SCRIPT_FIELDS];
						int				nextra = 0;
						if (!g) return false;
						if (Peek (r, '{')) ok = ReadComponentObject (r, g, extra, &nextra);
						else ok = SkipValue (r) && (memset (g, 0, sizeof (*g)), true);
						if (ok && g->type[0])
						{
							const editor_component_type_t ct = CompFromName (g->type);
							if (ct != EDITOR_COMP_NONE) AddFromBag (node, ct, g);
							else if (ScriptIdent (g->type)) AddScriptFrom (node, g->type, extra, nextra);
						}
						free (g);
						if (!ok) return false;
						if (Eat (r, ',')) continue;
						if (!Eat (r, ']')) return false;
						break;
					}
			}
			else ok = SkipValue (r);
			if (!ok) return false;
			if (Eat (r, ',')) continue;
			if (!Eat (r, '}')) return false;
			break;
		}
	}
	/* The file's id, unless it has none, or another node has it. */
	node->id = 0; /* so that it is not found as its own twin */
	if (id && !EditorNode_Get (doc, id)) node->id = id;
	else
	{
		editor_node_id_t fresh = doc->next_id;
		while (fresh == EDITOR_NODE_NONE || EditorNode_Get (doc, fresh))
			++fresh;
		node->id = fresh;
	}
	if (node->id >= doc->next_id) doc->next_id = node->id + 1;
	parents[index] = parent;
	return true;
}

bool EditorNode_Parse (editor_document_t *doc, const char *text, size_t length)
{
	EditorNode_Init (doc);
	if (!text || !length) return true;
	reader_t r = {text, text + length, 0};
	editor_node_id_t *parents = NULL;
	size_t			  room = 0;
	bool			  ok = false;
	if (!Eat (&r, '{')) return false;
	bool found = false;
	if (!Eat (&r, '}'))
		for (;;)
		{
			char key[48];
			if (!ReadString (&r, key, sizeof (key)) || !Eat (&r, ':')) goto done;
			if (!strcmp (key, "nodes") && Peek (&r, '['))
			{
				found = true;
				++r.p;
				if (!Eat (&r, ']'))
					for (;;)
					{
						if (doc->num_nodes >= room)
						{
							const size_t more = room ? room * 2 : 16;
							editor_node_id_t *grown = realloc (parents, more * sizeof (*grown));
							if (!grown) goto done;
							parents = grown;
							room = more;
						}
						if (!ReadNode (&r, doc, parents, &room)) goto done;
						if (Eat (&r, ',')) continue;
						if (!Eat (&r, ']')) goto done;
						break;
					}
			}
			else if (!SkipValue (&r)) goto done;
			if (Eat (&r, ',')) continue;
			if (!Eat (&r, '}')) goto done;
			break;
		}
	if (!found) goto done; /* some other object, not a node document */
	/* Hierarchy last: a parent may come after its children in the file. */
	for (size_t i = 0; i < doc->num_nodes; ++i)
		if (parents[i] != EDITOR_NODE_NONE) EditorNode_SetParent (doc, doc->nodes[i].id, parents[i]);
	ok = true;
done:
	free (parents);
	if (!ok) EditorNode_Free (doc), EditorNode_Init (doc);
	return ok;
}
