/* SPDX-License-Identifier: GPL-2.0-or-later */
/* See editor_script.h. */
#include "editor_script.h"
#include "node_components.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static editor_script_registry_t registry;
static unsigned					generation = 1;

static void Note (editor_script_registry_t *out, const char *text)
{
	if (out && !out->error[0] && text) snprintf (out->error, sizeof (out->error), "%s", text);
}

static bool Ident (const char *s)
{
	size_t n = 0;
	if (!s || !(isalpha ((unsigned char)s[0]) || s[0] == '_')) return false;
	for (; s[n]; ++n)
		if (!(isalnum ((unsigned char)s[n]) || s[n] == '_')) return false;
	return n > 0 && n < EDITOR_SCRIPT_NAME;
}

/* Built-in node components, and the engine's own names for them: a script
 * uses those without declaring them, and their JSON types are the editor's. */
static bool Reserved (const char *name)
{
	static const char *const json_names[] = {"Transform", "Interactable", "PhysicsJoint", "Model", "Geometry"};
	for (size_t i = 0; i < sizeof (json_names) / sizeof (json_names[0]); ++i)
		if (!strcmp (name, json_names[i])) return true;
	for (int i = 0; i < NODE_COMP_COUNT; ++i)
		if (!strcmp (name, node_component_defs[i].name)) return true;
	return false;
}

static void SkipSpace (const char **p, const char *end)
{
	for (;;)
	{
		while (*p < end && isspace ((unsigned char)**p)) ++*p;
		if (*p + 1 < end && **p == '/' && (*p)[1] == '/')
		{
			*p += 2;
			while (*p < end && **p != '\n') ++*p;
			continue;
		}
		if (*p + 1 < end && **p == '/' && (*p)[1] == '*')
		{
			*p += 2;
			while (*p + 1 < end && !(**p == '*' && (*p)[1] == '/')) ++*p;
			if (*p + 1 < end) *p += 2;
			else *p = end;
			continue;
		}
		return;
	}
}

/* A "string" or a 'vector literal', so a brace or the word component inside
 * one is not a declaration. */
static void SkipLiteral (const char **p, const char *end)
{
	const char q = **p;
	++*p;
	while (*p < end && **p != q)
	{
		if (**p == '\\' && *p + 1 < end) *p += 2;
		else ++*p;
	}
	if (*p < end) ++*p;
}

static bool ReadIdent (const char **p, const char *end, char *out, size_t size)
{
	SkipSpace (p, end);
	if (*p >= end || !(isalpha ((unsigned char)**p) || **p == '_')) return false;
	size_t n = 0;
	while (*p < end && (isalnum ((unsigned char)**p) || **p == '_'))
	{
		if (n + 1 < size) out[n] = **p;
		++n;
		++*p;
	}
	if (!size) return false;
	if (n >= size) { out[0] = 0; return false; }
	out[n] = 0;
	return true;
}

static char KindOf (const char *type)
{
	if (!strcmp (type, "float")) return 'f';
	if (!strcmp (type, "bool")) return 'b';
	if (!strcmp (type, "vector")) return 'v';
	if (!strcmp (type, "entity")) return 'e';
	if (!strcmp (type, "string")) return 's';
	return 0;
}

/* The component's body, from the '{' . False, and nothing added, if it is
 * not one; `*p` is left where the scan can go on. */
static bool TakeComponent (editor_script_registry_t *out, const char **p, const char *end, bool persist)
{
	char name[EDITOR_SCRIPT_NAME];
	if (!ReadIdent (p, end, name, sizeof (name)) || !Ident (name))
	{
		Note (out, "expected: component Name { fields }");
		return false;
	}
	SkipSpace (p, end);
	if (*p >= end || **p != '{')
	{
		Note (out, "expected: component Name { fields }");
		return false;
	}
	++*p;
	if (Reserved (name))
	{
		Note (out, "that name is a node component already: use it, do not declare it");
		return false;
	}
	for (int i = 0; i < out->count; ++i)
		if (!strcmp (out->items[i].name, name))
		{
			Note (out, "two components have the same name");
			return false;
		}
	if (out->count >= EDITOR_SCRIPT_MAX)
	{
		Note (out, "too many components");
		return false;
	}
	editor_script_component_t *c = &out->items[out->count];
	memset (c, 0, sizeof (*c));
	memcpy (c->name, name, sizeof (c->name));
	c->persist = persist;
	for (;;)
	{
		SkipSpace (p, end);
		if (*p < end && **p == '}') { ++*p; break; }
		if (*p >= end)
		{
			Note (out, "unterminated component");
			return false;
		}
		char type[16];
		if (!ReadIdent (p, end, type, sizeof (type)) || !KindOf (type))
		{
			Note (out, "a component's fields are float, bool, vector, entity or string");
			return false;
		}
		char field[EDITOR_SCRIPT_NAME];
		if (!ReadIdent (p, end, field, sizeof (field)) || !Ident (field))
		{
			Note (out, "expected: type name; in a component");
			return false;
		}
		if (!strcmp (field, "type"))
		{
			Note (out, "a field cannot be named type: that is the component's name in the node file");
			return false;
		}
		for (int i = 0; i < c->nfields; ++i)
			if (!strcmp (c->fields[i].name, field))
			{
				Note (out, "two fields of a component have the same name");
				return false;
			}
		SkipSpace (p, end);
		if (*p >= end || **p != ';')
		{
			Note (out, "expected: type name; in a component");
			return false;
		}
		++*p;
		if (c->nfields >= EDITOR_SCRIPT_FIELDS)
		{
			Note (out, "a component may have at most 32 fields");
			return false;
		}
		memcpy (c->fields[c->nfields].name, field, sizeof (c->fields[c->nfields].name));
		c->fields[c->nfields].kind = KindOf (type);
		++c->nfields;
	}
	++out->count;
	return true;
}

/* After a component that failed: on to its '}', so the rest of the script
 * can still be read. Braces inside strings are not the component's. */
static void SkipBody (const char **p, const char *end)
{
	int depth = 1;
	while (*p < end && depth)
	{
		SkipSpace (p, end);
		if (*p >= end) return;
		if (**p == '"' || **p == '\'') { SkipLiteral (p, end); continue; }
		if (**p == '{') ++depth;
		else if (**p == '}') --depth;
		if (*p < end) ++*p;
	}
}

bool EditorScript_Parse (editor_script_registry_t *out, const char *text, size_t length)
{
	if (!out) return false;
	memset (out, 0, sizeof (*out));
	if (!text || !length) return true;
	const char *p = text, *end = text + length;
	int			depth = 0;
	while (p < end)
	{
		SkipSpace (&p, end);
		if (p >= end) break;
		if (*p == '"' || *p == '\'') { SkipLiteral (&p, end); continue; }
		if (*p == '{') { ++depth; ++p; continue; }
		if (*p == '}') { if (depth) --depth; ++p; continue; }
		if (depth == 0 && (isalpha ((unsigned char)*p) || *p == '_'))
		{
			char		word[EDITOR_SCRIPT_NAME];
			const char *at = p;
			if (!ReadIdent (&p, end, word, sizeof (word))) { p = at + 1; continue; }
			if (!strcmp (word, "component"))
			{
				const char *body = p;
				if (!TakeComponent (out, &p, end, false))
				{
					const char *stuck = p;
					p = body;
					SkipSpace (&p, end);
					char skip[EDITOR_SCRIPT_NAME];
					ReadIdent (&p, end, skip, sizeof (skip));
					SkipSpace (&p, end);
					if (p < end && *p == '{') { ++p; SkipBody (&p, end); }
					if (p == stuck && p < end) ++p;
				}
				continue;
			}
			if (!strcmp (word, "persist"))
			{
				const char *save = p;
				char		next[EDITOR_SCRIPT_NAME];
				if (ReadIdent (&p, end, next, sizeof (next)) && !strcmp (next, "component"))
				{
					const char *body = p;
					if (!TakeComponent (out, &p, end, true))
					{
						const char *stuck = p;
						p = body;
						SkipSpace (&p, end);
						char skip[EDITOR_SCRIPT_NAME];
						ReadIdent (&p, end, skip, sizeof (skip));
						SkipSpace (&p, end);
						if (p < end && *p == '{') { ++p; SkipBody (&p, end); }
						if (p == stuck && p < end) ++p;
					}
				}
				else p = save; /* a persist variable: the scanner goes on from here */
				continue;
			}
			continue;
		}
		++p;
	}
	return true;
}

void EditorScript_Clear (void)
{
	memset (&registry, 0, sizeof (registry));
	++generation;
}

void EditorScript_Set (const editor_script_registry_t *reg)
{
	if (!reg) EditorScript_Clear ();
	else { registry = *reg; ++generation; }
}

const editor_script_registry_t *EditorScript_Registry (void) { return &registry; }
unsigned						EditorScript_Generation (void) { return generation; }

const editor_script_component_t *EditorScript_Find (const char *name)
{
	if (!name) return NULL;
	for (int i = 0; i < registry.count; ++i)
		if (!strcmp (registry.items[i].name, name)) return &registry.items[i];
	return NULL;
}

bool EditorScript_AddToNode (editor_node_t *node, const char *name)
{
	const editor_script_component_t *schema = EditorScript_Find (name);
	if (!node || !schema || !EditorNode_AddScript (node, schema->name)) return false;
	for (int i = 0; i < schema->nfields; ++i)
	{
		const editor_script_field_t *field = &schema->fields[i];
		const float					 z[3] = {0, 0, 0};
		if (!EditorNode_SetScriptField (node, schema->name, field->name, field->kind, 0, z, ""))
			return false;
	}
	return true;
}

static const editor_script_field_value_t *Stored (const editor_script_instance_t *inst, const char *name)
{
	for (size_t i = 0; i < inst->num_fields; ++i)
		if (!strcmp (inst->fields[i].name, name)) return &inst->fields[i];
	return NULL;
}

void EditorScript_Align (editor_document_t *doc)
{
	if (!doc) return;
	for (size_t n = 0; n < doc->num_nodes; ++n)
	{
		editor_node_t *node = &doc->nodes[n];
		for (size_t s = 0; s < node->num_scripts; ++s)
		{
			editor_script_instance_t		*inst = &node->scripts[s];
			const editor_script_component_t *schema = EditorScript_Find (inst->name);
			if (!schema) continue;
			for (int f = 0; f < schema->nfields; ++f)
			{
				const editor_script_field_t		 *field = &schema->fields[f];
				const editor_script_field_value_t *have = Stored (inst, field->name);
				const float						  z[3] = {0, 0, 0};
				if (!have)
				{
					EditorNode_SetScriptField (node, inst->name, field->name, field->kind, 0, z, "");
					continue;
				}
				char  kind = have->kind;
				float number = have->number;
				if (kind == 'f' && field->kind == 'b') { kind = 'b'; number = number != 0; }
				else if (kind == 'b' && field->kind == 'f') kind = 'f';
				else if ((kind == 's' && field->kind == 'e') || (kind == 'e' && field->kind == 's')) kind = field->kind;
				else continue;
				EditorNode_SetScriptField (node, inst->name, field->name, kind, number, have->vector, have->text);
			}
		}
	}
}
