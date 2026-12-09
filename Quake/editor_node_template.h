/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Node templates: a node (and its children) kept in a file of its own, to be
 * placed again and again, as a classname is in a Quake map.
 *
 * A template is a file templates/<name>.node.json with the same schema as a
 * map's nodes.json (editor_node.h, docs/node_integration.md): usually one
 * node, the template's root, with any children under it. Its Transform
 * origins are relative to the template's origin, which is the root's place
 * (saving makes the root's origin 0 0 0).
 *
 * Placing COPIES the template into the document: the nodes get fresh ids and
 * names no node has (the root is named after the template), the root is put
 * under the parent given, and every Transform origin is moved by where the
 * template is placed. A node without a Transform gets none. The copy keeps no
 * link to its template: editing the template later does not change it, and
 * the nodes.json it is saved in is an ordinary node document, which the
 * server loads as any other. Nothing here depends on the engine. */
#ifndef QUIVER_EDITOR_NODE_TEMPLATE_H
#define QUIVER_EDITOR_NODE_TEMPLATE_H

#include "editor_node.h"

#define EDITOR_NODE_TEMPLATE_NAME 48

/* A template's name is its file's: 1 to 47 of a-z, A-Z, 0-9, _ and -. */
bool EditorNodeTemplate_ValidName (const char *name);
/* `name` made into a valid template name (others become _; empty: "template"). */
void EditorNodeTemplate_CleanName (const char *name, char *out, size_t size);

/* Place the template whose file text this is into `doc` at `origin`, under
 * `parent` (EDITOR_NODE_NONE for the top). Its root's id, or EDITOR_NODE_NONE
 * if the text is not a node document or has no nodes (nothing is changed). */
editor_node_id_t EditorNodeTemplate_Place (editor_document_t *doc, const char *name, const char *text, size_t length, const float origin[3],
	editor_node_id_t parent);

/* The text of a template made of node `id` and every node under it, the
 * root's origin made 0 0 0 and theirs relative to it, the root named
 * `name`. `*out` is malloc'd. False if there is no such node. */
bool EditorNodeTemplate_Write (const editor_document_t *doc, editor_node_id_t id, const char *name, char **out, size_t *length);

#endif
