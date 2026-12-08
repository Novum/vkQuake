/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "editor_node.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>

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

bool EditorNode_Serialize (const editor_document_t *doc, char **out, size_t *out_length)
{
	char buf[131072];
	int n = snprintf (buf, sizeof (buf), "{\"version\":1,\"nodes\":[");
	for (size_t i = 0; i < doc->num_nodes && n < (int)sizeof (buf) - 1024; ++i)
	{
		const editor_node_t *node = &doc->nodes[i];
		n += snprintf (buf + n, sizeof (buf) - n,
			"%s{\"id\":%u,\"name\":\"%s\",\"parent\":%u,\"components\":[",
			i ? "," : "", node->id, node->name ? node->name : "", node->parent);
		for (size_t c = 0; c < node->num_components; ++c)
		{
			n += snprintf (buf + n, sizeof (buf) - n, "%s{\"type\":\"%s\"}",
				c ? "," : "", CompName (node->components[c].type));
		}
		n += snprintf (buf + n, sizeof (buf) - n, "]}");
	}
	n += snprintf (buf + n, sizeof (buf) - n, "]}");
	*out = strdup (buf);
	if (!*out) return false;
	*out_length = (size_t)n;
	return true;
}

/* Minimal constrained parser for the format we emit. */
static const char *SkipWs (const char *p, const char *end)
{
	while (p < end && isspace ((unsigned char)*p)) ++p;
	return p;
}

static const char *Expect (const char *p, const char *end, char c)
{
	p = SkipWs (p, end);
	return (p < end && *p == c) ? p + 1 : NULL;
}

static const char *ParseString (const char *p, const char *end, char *out, size_t out_size)
{
	p = SkipWs (p, end);
	if (p >= end || *p != '"') return NULL;
	++p;
	size_t n = 0;
	while (p < end && *p != '"')
	{
		if (n + 1 < out_size) out[n++] = *p;
		++p;
	}
	if (p >= end || *p != '"') return NULL;
	out[n] = 0;
	return p + 1;
}

static const char *ParseUint (const char *p, const char *end, unsigned *out)
{
	p = SkipWs (p, end);
	if (p >= end || !isdigit ((unsigned char)*p)) return NULL;
	unsigned v = 0;
	while (p < end && isdigit ((unsigned char)*p))
	{
		v = v * 10 + (*p - '0');
		++p;
	}
	*out = v;
	return p;
}

bool EditorNode_Parse (editor_document_t *doc, const char *text, size_t length)
{
	EditorNode_Init (doc);
	if (!text || !length) return true;
	const char *p = text, *end = text + length;
	p = Expect (p, end, '{');
	if (!p) return false;
	/* skip "version":1, */
	p = SkipWs (p, end);
	if (strncmp (p, "\"version\"", 9) == 0)
	{
		p += 9;
		p = Expect (p, end, ':');
		unsigned ver;
		p = ParseUint (p, end, &ver);
		if (!p) return false;
		p = Expect (p, end, ',');
	}
	p = SkipWs (p, end);
	if (strncmp (p, "\"nodes\"", 7) != 0) return false;
	p += 7;
	p = Expect (p, end, ':');
	p = Expect (p, end, '[');
	if (!p) return false;
	while (p < end)
	{
		p = SkipWs (p, end);
		if (p < end && *p == ']') break;
		p = Expect (p, end, '{');
		if (!p) return false;
		unsigned id = 0, parent = 0;
		char name[128] = {0};
		/* id */
		p = SkipWs (p, end);
		if (strncmp (p, "\"id\"", 4) == 0)
		{
			p += 4;
			p = Expect (p, end, ':');
			p = ParseUint (p, end, &id);
			p = Expect (p, end, ',');
		}
		/* name */
		p = SkipWs (p, end);
		if (strncmp (p, "\"name\"", 6) == 0)
		{
			p += 6;
			p = Expect (p, end, ':');
			p = ParseString (p, end, name, sizeof (name));
			p = Expect (p, end, ',');
		}
		/* parent */
		p = SkipWs (p, end);
		if (strncmp (p, "\"parent\"", 8) == 0)
		{
			p += 8;
			p = Expect (p, end, ':');
			p = ParseUint (p, end, &parent);
			p = Expect (p, end, ',');
		}
		editor_node_id_t nid = EditorNode_Create (doc, name[0] ? name : NULL, parent);
		if (nid == EDITOR_NODE_NONE) return false;
		/* force the id if the file had one (simple case: sequential) */
		if (id && doc->num_nodes)
			doc->nodes[doc->num_nodes - 1].id = id;
		/* components array */
		p = SkipWs (p, end);
		if (strncmp (p, "\"components\"", 12) == 0)
		{
			p += 12;
			p = Expect (p, end, ':');
			p = Expect (p, end, '[');
			editor_node_t *node = &doc->nodes[doc->num_nodes - 1];
			while (p && p < end)
			{
				p = SkipWs (p, end);
				if (*p == ']') { ++p; break; }
				p = Expect (p, end, '{');
				p = SkipWs (p, end);
				if (strncmp (p, "\"type\"", 6) == 0)
				{
					p += 6;
					p = Expect (p, end, ':');
					char tname[64] = {0};
					p = ParseString (p, end, tname, sizeof (tname));
					editor_component_type_t ct = CompFromName (tname);
					if (ct != EDITOR_COMP_NONE)
					{
						/* zero-init a placeholder of the right size */
						size_t sz = 0;
						switch (ct)
						{
						case EDITOR_COMP_TRANSFORM: sz = sizeof (editor_comp_transform_t); break;
						case EDITOR_COMP_INTERACTABLE: sz = sizeof (editor_comp_interactable_t); break;
						case EDITOR_COMP_PHYSICS_JOINT: sz = sizeof (editor_comp_physics_joint_t); break;
						default: sz = 8; break;
						}
						void *zero = calloc (1, sz);
						if (zero)
						{
							EditorNode_AddComponent (node, ct, zero, sz);
							free (zero);
						}
					}
				}
				p = Expect (p, end, '}');
				p = SkipWs (p, end);
				if (p < end && *p == ',') ++p;
			}
		}
		p = Expect (p, end, '}');
		p = SkipWs (p, end);
		if (p < end && *p == ',') ++p;
	}
	return true;
}
