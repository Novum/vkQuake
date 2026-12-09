/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What the editor shows of the node document. See editor_node_inspector.h. */
#include "editor_node_inspector.h"
#include "editor_node_ui.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static editor_document_t *insp_doc;
static editor_node_id_t	  insp_selected;

void EditorNodeInspector_SetDocument (editor_document_t *doc)
{
	if (doc != insp_doc) insp_selected = EDITOR_NODE_NONE;
	insp_doc = doc;
}

void EditorNodeInspector_Select (editor_node_id_t id)
{
	insp_selected = insp_doc && id != EDITOR_NODE_NONE && EditorNode_Get (insp_doc, id) ? id : EDITOR_NODE_NONE;
}

editor_node_id_t EditorNodeInspector_Selected (void)
{
	/* A node that has gone is not selected. */
	if (insp_doc && insp_selected != EDITOR_NODE_NONE && !EditorNode_Get (insp_doc, insp_selected)) insp_selected = EDITOR_NODE_NONE;
	return insp_doc ? insp_selected : EDITOR_NODE_NONE;
}

bool EditorNodeInspector_SelectByName (const char *name)
{
	if (!insp_doc || !name || !*name) return false;
	for (size_t i = 0; i < insp_doc->num_nodes; ++i)
		if (insp_doc->nodes[i].name && !strcmp (insp_doc->nodes[i].name, name))
		{
			insp_selected = insp_doc->nodes[i].id;
			return true;
		}
	return false;
}

bool EditorNodeInspector_SelectByText (const char *text)
{
	if (!insp_doc || !text || !*text) return false;
	char *end;
	const unsigned long id = strtoul (text, &end, 10);
	if (!*end && id > 0 && id < 0xffffffffUL && EditorNode_Get (insp_doc, (editor_node_id_t)id))
	{
		insp_selected = (editor_node_id_t)id;
		return true;
	}
	return EditorNodeInspector_SelectByName (text);
}

static bool AddDefault (editor_component_type_t type)
{
	editor_node_t *node = insp_doc ? EditorNode_Get (insp_doc, EditorNodeInspector_Selected ()) : NULL;
	if (!node) return false;
	union
	{
		editor_comp_interactable_t i;
		editor_comp_physics_joint_t j;
	} c;
	EditorNode_DefaultComponent (type, &c, sizeof (c));
	/* on the shared document, one undo step */
	char	  *before = EditorNodeUI_IsDocument (insp_doc) ? EditorNodeUI_BeginStep () : NULL;
	const bool added = EditorNode_AddComponent (node, type, &c, EditorNode_ComponentSize (type));
	if (before) EditorNodeUI_EndStep (before);
	if (added) EditorNodeUI_MarkDirty ();
	return added;
}

bool EditorNodeInspector_AddInteractable (void) { return AddDefault (EDITOR_COMP_INTERACTABLE); }
bool EditorNodeInspector_AddJoint (void) { return AddDefault (EDITOR_COMP_PHYSICS_JOINT); }

static void Line (char lines[][EDITOR_NODE_LINE_SIZE], size_t max, size_t *n, const char *fmt, ...)
{
	if (*n >= max) return;
	va_list ap;
	va_start (ap, fmt);
	vsnprintf (lines[*n], EDITOR_NODE_LINE_SIZE, fmt, ap);
	va_end (ap);
	++*n;
}

static void Components (const editor_node_t *node, char lines[][EDITOR_NODE_LINE_SIZE], size_t max, size_t *n)
{
	for (size_t c = 0; c < node->num_components; ++c)
	{
		const void *d = node->components[c].data;
		switch (node->components[c].type)
		{
		case EDITOR_COMP_TRANSFORM:
		{
			const editor_comp_transform_t *t = d;
			Line (lines, max, n, "    Transform  %g %g %g  angles %g %g %g", t->origin[0], t->origin[1], t->origin[2], t->angles[0], t->angles[1], t->angles[2]);
			break;
		}
		case EDITOR_COMP_INTERACTABLE:
		{
			const editor_comp_interactable_t *i = d;
			Line (lines, max, n, "    Interactable  %s \"%s\" x%g", i->type, i->prompt, i->strength);
			break;
		}
		case EDITOR_COMP_PHYSICS_JOINT:
		{
			const editor_comp_physics_joint_t *j = d;
			Line (lines, max, n, "    PhysicsJoint  %s axis %g %g %g", j->type == EDITOR_JOINT_PRISMATIC ? "prismatic" : j->type == EDITOR_JOINT_FIXED ? "fixed" : "revolute",
				j->axis[0], j->axis[1], j->axis[2]);
			if (j->enable_limit) Line (lines, max, n, "      limits %g to %g, %g kg", j->limits[0], j->limits[1], j->mass);
			else Line (lines, max, n, "      no limits, %g kg", j->mass);
			if (j->type != EDITOR_JOINT_FIXED)
				Line (lines, max, n, "      stop player %s", j->stop_player == EDITOR_STOP_ALWAYS ? "always" : j->stop_player == EDITOR_STOP_LIMITS ? "when at limits" : "off");
			break;
		}
		case EDITOR_COMP_MODEL:
		{
			const editor_comp_model_t *m = d;
			Line (lines, max, n, "    Model  %s", m->path[0] ? m->path : "(none)");
			break;
		}
		case EDITOR_COMP_GEOMETRY: Line (lines, max, n, "    Geometry  %s", ((const editor_comp_geometry_t *)d)->ref); break;
		default: break;
		}
	}
}

size_t EditorNodeInspector_Lines (char lines[][EDITOR_NODE_LINE_SIZE], size_t max)
{
	size_t n = 0;
	if (!insp_doc || !insp_doc->num_nodes || !lines) return 0;
	const editor_node_id_t selected = EditorNodeInspector_Selected ();
	Line (lines, max, &n, "NODES %zu%s", insp_doc->num_nodes, EditorNodeUI_Dirty () ? " *" : "");
	/* A window of the nodes about the selected one. */
	const size_t rows = 5;
	size_t		 at = 0;
	for (size_t i = 0; i < insp_doc->num_nodes; ++i)
		if (insp_doc->nodes[i].id == selected) at = i;
	size_t first = at > rows / 2 ? at - rows / 2 : 0;
	if (first + rows > insp_doc->num_nodes) first = insp_doc->num_nodes > rows ? insp_doc->num_nodes - rows : 0;
	for (size_t i = first; i < insp_doc->num_nodes && i < first + rows; ++i)
	{
		const editor_node_t *node = &insp_doc->nodes[i];
		Line (lines, max, &n, "%c [%u] %s%s", node->id == selected ? '>' : ' ', node->id, node->name ? node->name : "(unnamed)",
			node->parent ? " (child)" : "");
	}
	const editor_node_t *node = selected ? EditorNode_Get (insp_doc, selected) : NULL;
	if (node)
	{
		if (node->parent) Line (lines, max, &n, "    parent [%u]", node->parent);
		Components (node, lines, max, &n);
	}
	return n;
}
