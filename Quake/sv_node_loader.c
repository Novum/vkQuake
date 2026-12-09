/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Turns an editor node document into entities when a map starts.
 * Map geometry stays under worldspawn; point nodes become free entities.
 *
 * A node with an Interactable and a PhysicsJoint is grabbable: it is given a
 * loose Box3D body and the joint its PhysicsJoint asks for, once the Box3D
 * world exists (SV_NodeLoader_Bind, from SV_Box3D_Tick), and from then on it
 * is moved by its body as a prop_movable is (sv_box3d.c). The joint's kind
 * comes from the component; nothing here is a door or a hinge by class.
 * The components' conventions are in editor_node.h. */
#include "quakedef.h"
#include "editor_node.h"
#include "phys_box3d_torque.h"
#include "sv_box3d.h"
#include "sv_node_loader.h"

/* What a grabbable node's body is made of when its components leave it
 * unsaid. */
#define NODE_DEFAULT_HALF	16.0f /* a cube of 32 units, a cubic metre */
#define NODE_DEFAULT_MASS	50.0f /* kilograms */
#define NODE_DEFAULT_DAMPING 1.0f /* per second: it does not spin on of itself */

typedef struct
{
	int					edict;
	editor_joint_type_t type;
	vec3_t				origin, angles;
	vec3_t				mins, maxs; /* the body's box about origin */
	vec3_t				pivot;		/* in the world */
	vec3_t				axis;		/* in the world, unit length */
	float				lower, upper; /* degrees for a revolute joint, units for a prismatic one */
	qboolean			limited;
	float				mass, damping;
	physb3_body_t		body; /* -1 until bound */
	qboolean			failed;
} sv_node_body_t;

static void Set3 (vec3_t v, float x, float y, float z)
{
	v[0] = x, v[1] = y, v[2] = z;
}

static editor_document_t loaded_doc;
static sv_node_body_t	*node_bodies;
static int				 node_body_count, node_body_room;

static void SV_NodeLoader_ClearBodies (void)
{
	free (node_bodies);
	node_bodies = NULL;
	node_body_count = node_body_room = 0;
}

static sv_node_body_t *SV_NodeLoader_NewBody (void)
{
	if (node_body_count == node_body_room)
	{
		const int		room = node_body_room ? node_body_room * 2 : 16;
		sv_node_body_t *grown = realloc (node_bodies, (size_t)room * sizeof (*grown));
		if (!grown) return NULL;
		node_bodies = grown;
		node_body_room = room;
	}
	sv_node_body_t *b = &node_bodies[node_body_count++];
	memset (b, 0, sizeof (*b));
	b->body = -1;
	return b;
}

/* Whether a box has size on every axis. */
static qboolean SV_NodeLoader_BoxOK (const float mins[3], const float maxs[3])
{
	for (int k = 0; k < 3; ++k)
		if (!(maxs[k] > mins[k])) return false;
	return true;
}

/* The model a path names, if the server has it or can precache it now (while
 * the map is loading): its index, or 0. Never an error: a path that is not
 * there is a node without a model. */
static int SV_NodeLoader_ModelIndex (const char *path)
{
	if (!path[0] || path[0] == '*') return 0;
	for (int i = 1; i < MAX_MODELS && sv.model_precache[i]; ++i)
		if (!strcmp (sv.model_precache[i], path)) return sv.models[i] ? i : 0;
	if (sv.state != ss_loading || !COM_FileExists (path, NULL)) return 0;
	char *copy;
	PR_AllocString ((int)strlen (path) + 1, &copy);
	if (!copy) return 0;
	strcpy (copy, path);
	const int index = SV_Precache_Model (copy);
	return index > 0 && sv.models[index] ? index : 0;
}

/* A brush model of the map by its name, "*N", or NULL. */
static qmodel_t *SV_NodeLoader_Brush (const char *ref)
{
	if (ref[0] != '*') return NULL;
	for (int i = 1; i < MAX_MODELS && sv.model_precache[i]; ++i)
		if (!strcmp (sv.model_precache[i], ref) && sv.models[i] && sv.models[i]->type == mod_brush) return sv.models[i];
	return NULL;
}

/* Reads what a node's PhysicsJoint says, with sensible values for what it
 * leaves at zero. See editor_node.h for what each means. */
static void SV_NodeLoader_Describe (sv_node_body_t *b, const editor_comp_physics_joint_t *joint)
{
	b->type = joint->type;
	VectorCopy (joint->axis, b->axis);
	if (VectorNormalize (b->axis) < 1e-6f) Set3 (b->axis, 0, 0, 1);
	VectorAdd (b->origin, joint->anchor, b->pivot);
	/* limits keep the unit they are given in: degrees to a hinge, units to a slider */
	b->limited = joint->enable_limit && joint->limits[0] != joint->limits[1];
	b->lower = q_min (joint->limits[0], joint->limits[1]);
	b->upper = q_max (joint->limits[0], joint->limits[1]);
	b->mass = joint->mass > 0 ? joint->mass : NODE_DEFAULT_MASS;
	b->damping = joint->damping > 0 ? joint->damping : NODE_DEFAULT_DAMPING;
}

/* The body's box about the node's origin: the Model's bounds, the bounds of
 * the model it names, the Geometry's brush model, or the default. */
static void SV_NodeLoader_Box (sv_node_body_t *b, const editor_comp_model_t *model, int model_index, const editor_comp_geometry_t *geometry)
{
	if (model && SV_NodeLoader_BoxOK (model->mins, model->maxs))
	{
		VectorCopy (model->mins, b->mins);
		VectorCopy (model->maxs, b->maxs);
		return;
	}
	if (model_index > 0 && SV_NodeLoader_BoxOK (sv.models[model_index]->mins, sv.models[model_index]->maxs))
	{
		VectorCopy (sv.models[model_index]->mins, b->mins);
		VectorCopy (sv.models[model_index]->maxs, b->maxs);
		return;
	}
	const qmodel_t *brush = geometry ? SV_NodeLoader_Brush (geometry->ref) : NULL;
	if (brush)
	{
		/* A brush model's bounds are in the world. */
		vec3_t mins, maxs;
		VectorSubtract (brush->mins, b->origin, mins);
		VectorSubtract (brush->maxs, b->origin, maxs);
		if (SV_NodeLoader_BoxOK (mins, maxs))
		{
			VectorCopy (mins, b->mins);
			VectorCopy (maxs, b->maxs);
			return;
		}
	}
	Set3 (b->mins, -NODE_DEFAULT_HALF, -NODE_DEFAULT_HALF, -NODE_DEFAULT_HALF);
	Set3 (b->maxs, NODE_DEFAULT_HALF, NODE_DEFAULT_HALF, NODE_DEFAULT_HALF);
}

void SV_NodeLoader_Load (const char *json, size_t length)
{
	EditorNode_Free (&loaded_doc);
	SV_NodeLoader_ClearBodies ();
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
		if (!EditorNode_GetComponent (node, EDITOR_COMP_TRANSFORM) && !EditorNode_GetComponent (node, EDITOR_COMP_INTERACTABLE)) continue;
		edict_t *ent = ED_Alloc ();
		if (!ent) continue;
		ent->v.classname = PR_SetEngineString ("node_entity");
		const editor_comp_transform_t *xf = EditorNode_GetComponent (node, EDITOR_COMP_TRANSFORM);
		if (xf)
		{
			VectorCopy (xf->origin, ent->v.origin);
			VectorCopy (xf->angles, ent->v.angles);
		}
		const editor_comp_physics_joint_t *joint = EditorNode_GetComponent (node, EDITOR_COMP_PHYSICS_JOINT);
		const editor_comp_model_t		  *model = EditorNode_GetComponent (node, EDITOR_COMP_MODEL);
		const editor_comp_geometry_t	  *geometry = EditorNode_GetComponent (node, EDITOR_COMP_GEOMETRY);
		/* A model to show, if there is one to be had. */
		const int model_index = model ? SV_NodeLoader_ModelIndex (model->path) : 0;
		if (model_index > 0)
		{
			ent->v.model = PR_SetEngineString (sv.model_precache[model_index]);
			ent->v.modelindex = model_index;
		}
		if (EditorNode_GetComponent (node, EDITOR_COMP_INTERACTABLE) && joint)
		{
			/* Grabbable: a body is made for it in SV_NodeLoader_Bind. Until
			 * then, and if Box3D is off, it stands where it is, solid as its
			 * box. */
			sv_node_body_t *b = SV_NodeLoader_NewBody ();
			if (b)
			{
				b->edict = NUM_FOR_EDICT (ent);
				VectorCopy (ent->v.origin, b->origin);
				VectorCopy (ent->v.angles, b->angles);
				SV_NodeLoader_Describe (b, joint);
				SV_NodeLoader_Box (b, model, model_index, geometry);
				ent->v.movetype = MOVETYPE_NONE;
				ent->v.solid = SOLID_BBOX;
				VectorCopy (b->mins, ent->v.mins);
				VectorCopy (b->maxs, ent->v.maxs);
				VectorSubtract (b->maxs, b->mins, ent->v.size);
			}
		}
		SV_LinkEdict (ent, false);
	}
}

/* Makes one node's body and joint. False if it cannot be, and is not to be
 * tried again. */
static qboolean SV_NodeLoader_Make (physb3_t *world, sv_node_body_t *b, edict_t *ent)
{
	if (b->type != EDITOR_JOINT_REVOLUTE && b->type != EDITOR_JOINT_PRISMATIC && b->type != EDITOR_JOINT_FIXED)
	{
		Con_DPrintf ("NodeLoader: entity %d: joint type %d is not known\n", b->edict, (int)b->type);
		return false;
	}
	const physb3_body_t body = PhysB3_AddLooseBox (world, b->mins, b->maxs, b->origin, b->angles, b->mass, b->damping);
	if (body < 0) return false;
	qboolean made;
	switch (b->type)
	{
	case EDITOR_JOINT_REVOLUTE: made = PhysB3_CreateHinge (world, body, b->pivot, b->axis, b->lower, b->upper, b->limited); break;
	case EDITOR_JOINT_PRISMATIC:
		made = PhysB3_CreateSlider (world, body, b->pivot, b->axis, b->lower, b->upper, b->limited);
		if (made) PhysB3_SetLinearDamping (world, body, b->damping); /* the joint's damping: a slider's is linear */
		break;
	default: made = PhysB3_CreateWeld (world, body, b->pivot); break;
	}
	if (!made)
	{
		PhysB3_Remove (world, body);
		return false;
	}
	b->body = body;
	SV_Box3D_Adopt (ent, body);
	return SV_Box3D_BodyOf (ent) == body;
}

void SV_NodeLoader_Bind (void)
{
	if (!node_body_count) return;
	physb3_t *world = NULL;
	for (int i = 0; i < node_body_count; ++i)
	{
		sv_node_body_t *b = &node_bodies[i];
		if (b->failed || b->edict <= 0 || b->edict >= qcvm->num_edicts) continue;
		edict_t *ent = EDICT_NUM (b->edict);
		if (ent->free || strcmp (PR_GetString (ent->v.classname), "node_entity"))
		{
			b->failed = true; /* the game took it away */
			continue;
		}
		/* Still moved by its body: nothing to do. Otherwise (Box3D was
		 * turned off and on, the body was lost) it is made again where the
		 * entity is now. */
		if (b->body >= 0 && SV_Box3D_BodyOf (ent) == b->body) continue;
		b->body = -1;
		if (!world && !(world = SV_Box3D_World ())) return;
		VectorCopy (ent->v.origin, b->origin);
		VectorCopy (ent->v.angles, b->angles);
		if (!SV_NodeLoader_Make (world, b, ent))
		{
			b->failed = true;
			b->body = -1;
		}
	}
}

qboolean SV_NodeLoader_Joint (const edict_t *ent, editor_joint_type_t *type, vec3_t pivot, vec3_t axis)
{
	if (!ent || ent->free) return false;
	const int e = NUM_FOR_EDICT ((edict_t *)ent);
	for (int i = 0; i < node_body_count; ++i)
	{
		const sv_node_body_t *b = &node_bodies[i];
		if (b->edict != e || b->body < 0) continue;
		if (SV_Box3D_BodyOf (ent) != b->body) return false;
		*type = b->type;
		VectorCopy (b->pivot, pivot);
		VectorCopy (b->axis, axis);
		return true;
	}
	return false;
}

void SV_NodeLoader_Clear (void)
{
	EditorNode_Free (&loaded_doc);
	SV_NodeLoader_ClearBodies ();
}
