/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Turns an editor node document into ECS entities when a map starts.
 * Map geometry stays under worldspawn; point nodes become free entities. */
#include "quakedef.h"
#include "editor_node.h"
#include "sv_ecs.h"

static editor_document_t loaded_doc;

void SV_NodeLoader_Load (const char *json, size_t length)
{
	EditorNode_Free (&loaded_doc);
	if (!EditorNode_Parse (&loaded_doc, json, length))
	{
		Con_Printf ("NodeLoader: parse failed\n");
		return;
	}
	Con_Printf ("NodeLoader: %zu nodes\n", loaded_doc.num_nodes);
	for (size_t i = 0; i < loaded_doc.num_nodes; ++i)
	{
		editor_node_t *node = &loaded_doc.nodes[i];
		/* Spawn a point entity for any node that has Transform or Interactable. */
		if (!EditorNode_GetComponent (node, EDITOR_COMP_TRANSFORM) &&
			!EditorNode_GetComponent (node, EDITOR_COMP_INTERACTABLE))
			continue;
		edict_t *ent = ED_Alloc ();
		if (!ent) continue;
		ent->v.classname = PR_SetEngineString ("node_entity");
		const editor_comp_transform_t *xf = EditorNode_GetComponent (node, EDITOR_COMP_TRANSFORM);
		if (xf)
		{
			VectorCopy (xf->origin, ent->v.origin);
			VectorCopy (xf->angles, ent->v.angles);
		}
		/* Mark grabbable nodes so the grab system can find them. */
		if (EditorNode_GetComponent (node, EDITOR_COMP_INTERACTABLE) &&
			EditorNode_GetComponent (node, EDITOR_COMP_PHYSICS_JOINT))
		{
			ent->v.movetype = MOVETYPE_PUSH; /* or whatever the hinge path expects */
			/* Future: ecs_add the matching QuiverScript components here. */
		}
		SV_LinkEdict (ent, false);
	}
}

void SV_NodeLoader_Clear (void)
{
	EditorNode_Free (&loaded_doc);
}

