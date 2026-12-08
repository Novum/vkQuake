/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "editor_node.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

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

/* Minimal JSON writer for the first slice. */
bool EditorNode_Serialize (const editor_document_t *doc, char **out, size_t *out_length)
{
	char buf[65536];
	int n = snprintf (buf, sizeof (buf), "{\"version\":1,\"nodes\":[");
	for (size_t i = 0; i < doc->num_nodes && n < (int)sizeof (buf) - 256; ++i)
	{
		const editor_node_t *node = &doc->nodes[i];
		n += snprintf (buf + n, sizeof (buf) - n,
			"%s{\"id\":%u,\"name\":\"%s\",\"parent\":%u,\"components\":%zu}",
			i ? "," : "", node->id, node->name ? node->name : "", node->parent, node->num_components);
	}
	n += snprintf (buf + n, sizeof (buf) - n, "]}");
	*out = strdup (buf);
	if (!*out) return false;
	*out_length = (size_t)n;
	return true;
}

bool EditorNode_Parse (editor_document_t *doc, const char *text, size_t length)
{
	(void)text; (void)length;
	EditorNode_Init (doc);
	/* Full parser is the next step. */
	return true;
}
