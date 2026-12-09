/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Node templates. See editor_node_template.h. */
#include "editor_node_template.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool EditorNodeTemplate_ValidName (const char *name)
{
	if (!name || !*name || strlen (name) >= EDITOR_NODE_TEMPLATE_NAME) return false;
	for (const char *c = name; *c; ++c)
		if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '_' || *c == '-')) return false;
	return true;
}
void EditorNodeTemplate_CleanName (const char *name, char *out, size_t size)
{
	if (!out || !size) return;
	size_t n = 0;
	for (const char *c = name ? name : ""; *c && n + 1 < size && n + 1 < EDITOR_NODE_TEMPLATE_NAME; ++c)
		out[n++] = ((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '-') ? *c : '_';
	out[n] = 0;
	if (!n) snprintf (out, size, "template");
}

static bool NameUsed (const editor_document_t *doc, const char *name)
{
	for (size_t i = 0; i < doc->num_nodes; ++i)
		if (doc->nodes[i].name && !strcmp (doc->nodes[i].name, name)) return true;
	return false;
}
/* `base`, or base_2, base_3... whichever no node has. */
static void FreeName (const editor_document_t *doc, const char *base, char *out, size_t size)
{
	snprintf (out, size, "%s", base && *base ? base : "node");
	for (unsigned n = 2; NameUsed (doc, out); ++n) snprintf (out, size, "%s_%u", base && *base ? base : "node", n);
}

editor_node_id_t EditorNodeTemplate_Place (editor_document_t *doc, const char *name, const char *text, size_t length, const float origin[3],
	editor_node_id_t parent)
{
	if (!doc || !text) return EDITOR_NODE_NONE;
	editor_document_t template_doc;
	if (!EditorNode_Parse (&template_doc, text, length)) return EDITOR_NODE_NONE;
	if (!template_doc.num_nodes || (parent != EDITOR_NODE_NONE && !EditorNode_Get (doc, parent)))
	{
		EditorNode_Free (&template_doc);
		return EDITOR_NODE_NONE;
	}
	const size_t count = template_doc.num_nodes;
	editor_node_id_t *made = calloc (count, sizeof (*made));
	if (!made)
	{
		EditorNode_Free (&template_doc);
		return EDITOR_NODE_NONE;
	}
	/* the template's root: its first node with no parent in it */
	size_t root = 0;
	for (size_t i = 0; i < count; ++i)
		if (template_doc.nodes[i].parent == EDITOR_NODE_NONE || !EditorNode_Get (&template_doc, template_doc.nodes[i].parent)) { root = i; break; }
	bool ok = true;
	for (size_t i = 0; i < count && ok; ++i)
	{
		const editor_node_t *from = &template_doc.nodes[i];
		char				 node_name[128];
		FreeName (doc, i == root && name && *name ? name : from->name, node_name, sizeof (node_name));
		made[i] = EditorNode_Create (doc, node_name, EDITOR_NODE_NONE);
		editor_node_t *to = made[i] != EDITOR_NODE_NONE ? EditorNode_Get (doc, made[i]) : NULL;
		ok = to != NULL;
		for (size_t c = 0; ok && c < from->num_components; ++c)
		{
			const editor_component_t *component = &from->components[c];
			const size_t			  size = EditorNode_ComponentSize (component->type);
			unsigned char			  data[512];
			if (!size || size > sizeof (data)) continue;
			memcpy (data, component->data, size);
			if (component->type == EDITOR_COMP_TRANSFORM && origin)
			{
				editor_comp_transform_t *xf = (editor_comp_transform_t *)data;
				for (int k = 0; k < 3; ++k) xf->origin[k] += origin[k];
			}
			ok = EditorNode_AddComponent (to, component->type, data, size);
		}
		ok = ok && EditorNode_CopyScripts (to, from);
	}
	/* the relation as the template has it; the root (and any other node
	 * whose parent is not in it) under `parent` */
	for (size_t i = 0; i < count && ok; ++i)
	{
		editor_node_id_t under = parent;
		for (size_t j = 0; j < count; ++j)
			if (j != i && template_doc.nodes[j].id == template_doc.nodes[i].parent) under = made[j];
		if (under != EDITOR_NODE_NONE) ok = EditorNode_SetParent (doc, made[i], under);
	}
	const editor_node_id_t result = ok ? made[root] : EDITOR_NODE_NONE;
	if (!ok)
		for (size_t i = 0; i < count; ++i)
			if (made[i] != EDITOR_NODE_NONE) EditorNode_Destroy (doc, made[i]);
	free (made);
	EditorNode_Free (&template_doc);
	return result;
}

static bool Under (const editor_document_t *doc, editor_node_id_t id, editor_node_id_t root)
{
	for (size_t guard = 0; id != EDITOR_NODE_NONE && guard <= doc->num_nodes; ++guard)
	{
		if (id == root) return true;
		const editor_node_t *node = EditorNode_Get ((editor_document_t *)doc, id);
		if (!node) return false;
		id = node->parent;
	}
	return false;
}
bool EditorNodeTemplate_Write (const editor_document_t *doc, editor_node_id_t id, const char *name, char **out, size_t *length)
{
	const editor_node_t *root = doc ? EditorNode_Get ((editor_document_t *)doc, id) : NULL;
	if (!root || !out || !length) return false;
	float						   base[3] = {0, 0, 0};
	const editor_comp_transform_t *root_xf = EditorNode_GetComponent (root, EDITOR_COMP_TRANSFORM);
	if (root_xf) memcpy (base, root_xf->origin, sizeof (base));
	editor_document_t copy;
	EditorNode_Init (&copy);
	/* the root first, then the nodes under it, keeping their order */
	editor_node_id_t map_from[1024], map_to[1024];
	size_t			 mapped = 0;
	bool			 ok = true;
	for (int pass = 0; pass < 2 && ok; ++pass)
		for (size_t i = 0; i < doc->num_nodes && ok; ++i)
		{
			const editor_node_t *from = &doc->nodes[i];
			if (pass == 0 ? from->id != id : (from->id == id || !Under (doc, from->id, id))) continue;
			if (mapped == sizeof (map_from) / sizeof (map_from[0])) { ok = false; break; }
			const editor_node_id_t made = EditorNode_Create (&copy, from->id == id && name && *name ? name : from->name, EDITOR_NODE_NONE);
			editor_node_t		  *to = made != EDITOR_NODE_NONE ? EditorNode_Get (&copy, made) : NULL;
			ok = to != NULL;
			for (size_t c = 0; ok && c < from->num_components; ++c)
			{
				const size_t  size = EditorNode_ComponentSize (from->components[c].type);
				unsigned char data[512];
				if (!size || size > sizeof (data)) continue;
				memcpy (data, from->components[c].data, size);
				if (from->components[c].type == EDITOR_COMP_TRANSFORM)
					for (int k = 0; k < 3; ++k) ((editor_comp_transform_t *)data)->origin[k] -= base[k];
				ok = EditorNode_AddComponent (to, from->components[c].type, data, size);
			}
			ok = ok && to && EditorNode_CopyScripts (to, from);
			map_from[mapped] = from->id;
			map_to[mapped++] = made;
		}
	for (size_t i = 1; i < mapped && ok; ++i)
	{
		const editor_node_t *from = EditorNode_Get ((editor_document_t *)doc, map_from[i]);
		for (size_t j = 0; j < mapped; ++j)
			if (map_from[j] == from->parent) ok = EditorNode_SetParent (&copy, map_to[i], map_to[j]);
	}
	ok = ok && EditorNode_Serialize (&copy, out, length);
	EditorNode_Free (&copy);
	return ok;
}
