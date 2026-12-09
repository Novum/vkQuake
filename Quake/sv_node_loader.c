/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Turns an editor node document into entities when a map starts, and gives
 * jointed bodies to the entities that ask for one.
 * Map geometry stays under worldspawn; point nodes become free entities.
 *
 * A node's components are the engine's node components on its entity, in the
 * server's ECS (node_components.h), as a script's components are: game code
 * sees and changes them there, and they are saved with the game. A component
 * the map's QuiverScript declares (component Spin { ... } in the node file)
 * is given the same way, by the name the game code registered, with the
 * file's values in its fields. Nothing of the document is kept once the
 * entities are made.
 *
 * Any entity with a NodeInteractable and a NodeJoint is grabbable: its
 * NodeBody says what body it is given (described from its components when it
 * first has both), and SV_NodeLoader_Bind makes the loose Box3D body and the
 * joint its NodeJoint asks for, once the Box3D world exists; from then on it
 * is moved by its body as a prop_movable is (sv_box3d.c). The joint's kind
 * comes from the component; nothing here is a door or a hinge by class. */
#include "quakedef.h"
#include "editor_node.h"
#include "node_components.h"
#include "phys_box3d_torque.h"
#include "sv_box3d.h"
#include "sv_ecs.h"
#include "sv_node_loader.h"
#include "phys_box3d.h"

#include <stdlib.h>
#include <string.h>

/* What a grabbable node's body is made of when its components leave it
 * unsaid. */
#define NODE_DEFAULT_HALF	16.0f /* a cube of 32 units, a cubic metre */
#define NODE_DEFAULT_MASS	50.0f /* kilograms */
#define NODE_DEFAULT_DAMPING 1.0f /* per second: it does not spin on of itself */

/* The structures are the components' words. */
_Static_assert (sizeof (node_transform_t) == 7 * 4, "NodeTransform is vvf");
_Static_assert (sizeof (node_interactable_t) == 3 * 4, "NodeInteractable is ssf");
_Static_assert (sizeof (node_joint_t) == 13 * 4, "NodeJoint is fvvffffff");
_Static_assert (sizeof (node_model_t) == 7 * 4, "NodeModel is svv");
_Static_assert (sizeof (node_geometry_t) == 1 * 4, "NodeGeometry is s");
_Static_assert (sizeof (node_body_t) == 14 * 4, "NodeBody is ffvvvv");

static void Set3 (float *v, float x, float y, float z)
{
	v[0] = x, v[1] = y, v[2] = z;
}

/* A node component of an entity, by its NODE_COMP_ number, or NULL. */
static void *SV_NodeLoader_Of (uint32_t slot, int which)
{
	ecs_component_t id;
	return SV_ECS_NodeComponent (which, &id) ? ECS_SlotComponent (sv.qcvm.ecs_world, slot, id) : NULL;
}
static void *SV_NodeLoader_Give (uint32_t slot, int which)
{
	return SV_ECS_Give (slot, node_component_defs[which].name);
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
static qmodel_t *SV_NodeLoader_BrushModel (const char *ref)
{
	if (!ref || ref[0] != '*') return NULL;
	for (int i = 1; i < MAX_MODELS && sv.model_precache[i]; ++i)
		if (!strcmp (sv.model_precache[i], ref) && sv.models[i] && sv.models[i]->type == mod_brush) return sv.models[i];
	return NULL;
}
/* "*N", or the targetname of a referencable brush or group: that entity's model. */
static qmodel_t *SV_NodeLoader_Brush (const char *ref)
{
	if (!ref || !ref[0] || !strcmp (ref, "worldspawn")) return SV_NodeLoader_BrushModel (ref);
	if (ref[0] == '*') return SV_NodeLoader_BrushModel (ref);
	for (int i = 1; i < sv.qcvm.num_edicts; ++i)
	{
		edict_t *e = EDICT_NUM (i);
		if (!e || e->free) continue;
		const char *target = PR_GetString (e->v.targetname);
		if (!target || !target[0] || strcmp (target, ref)) continue;
		qmodel_t *brush = SV_NodeLoader_BrushModel (PR_GetString (e->v.model));
		if (brush) return brush;
	}
	return NULL;
}

/* The body's box about the entity's origin: the NodeModel's bounds, the
 * bounds of the model it names (or, without one, of the model the entity
 * shows, if that is not a brush model), the NodeGeometry's brush model, the
 * entity's own box, or the default. */
static void SV_NodeLoader_Box (node_body_t *b, const edict_t *ent, const node_model_t *model, const node_geometry_t *geometry)
{
	if (model && SV_NodeLoader_BoxOK (model->mins, model->maxs))
	{
		VectorCopy (model->mins, b->mins);
		VectorCopy (model->maxs, b->maxs);
		return;
	}
	int index = model ? SV_NodeLoader_ModelIndex (PR_GetString (model->path)) : 0;
	if (!index && ent->v.modelindex > 0 && ent->v.modelindex < MAX_MODELS && sv.models[(int)ent->v.modelindex] &&
		sv.models[(int)ent->v.modelindex]->type != mod_brush)
		index = (int)ent->v.modelindex;
	if (index > 0 && SV_NodeLoader_BoxOK (sv.models[index]->mins, sv.models[index]->maxs))
	{
		VectorCopy (sv.models[index]->mins, b->mins);
		VectorCopy (sv.models[index]->maxs, b->maxs);
		return;
	}
	const qmodel_t *brush = geometry ? SV_NodeLoader_Brush (PR_GetString (geometry->ref)) : NULL;
	if (brush)
	{
		/* A brush model's bounds are in the world. */
		vec3_t mins, maxs;
		VectorSubtract (brush->mins, ent->v.origin, mins);
		VectorSubtract (brush->maxs, ent->v.origin, maxs);
		if (SV_NodeLoader_BoxOK (mins, maxs))
		{
			VectorCopy (mins, b->mins);
			VectorCopy (maxs, b->maxs);
			return;
		}
	}
	if (SV_NodeLoader_BoxOK (ent->v.mins, ent->v.maxs))
	{
		VectorCopy (ent->v.mins, b->mins);
		VectorCopy (ent->v.maxs, b->maxs);
		return;
	}
	Set3 (b->mins, -NODE_DEFAULT_HALF, -NODE_DEFAULT_HALF, -NODE_DEFAULT_HALF);
	Set3 (b->maxs, NODE_DEFAULT_HALF, NODE_DEFAULT_HALF, NODE_DEFAULT_HALF);
}

/* Gives an entity with a NodeInteractable and a NodeJoint its NodeBody: the
 * pivot and axis in the world, from where the entity is now, and the box of
 * its body. Until the body is made, and if Box3D is off, it stands where it
 * is, solid as that box (if game code had not made it solid already). */
static node_body_t *SV_NodeLoader_Describe (edict_t *ent, uint32_t slot)
{
	const node_joint_t *joint = SV_NodeLoader_Of (slot, NODE_COMP_JOINT);
	node_body_t		   *b = joint ? SV_NodeLoader_Give (slot, NODE_COMP_BODY) : NULL;
	if (!b) return NULL;
	memset (b, 0, sizeof (*b));
	b->state = NODE_BODY_WAITING;
	VectorCopy (joint->axis, b->axis);
	if (VectorNormalize (b->axis) < 1e-6f) Set3 (b->axis, 0, 0, 1);
	VectorAdd (ent->v.origin, joint->anchor, b->pivot);
	SV_NodeLoader_Box (b, ent, SV_NodeLoader_Of (slot, NODE_COMP_MODEL), SV_NodeLoader_Of (slot, NODE_COMP_GEOMETRY));
	if (ent->v.solid == SOLID_NOT)
	{
		ent->v.movetype = MOVETYPE_NONE;
		ent->v.solid = SOLID_BBOX;
		VectorCopy (b->mins, ent->v.mins);
		VectorCopy (b->maxs, ent->v.maxs);
		VectorSubtract (b->maxs, b->mins, ent->v.size);
		SV_LinkEdict (ent, false);
	}
	return b;
}

static void SV_NodeLoader_GiveString (node_string_t *to, const char *text)
{
	*to = SV_ECS_NewString (text);
}

/* The node's own components on its entity. */
static void SV_NodeLoader_GiveComponents (edict_t *ent, const editor_node_t *node)
{
	const uint32_t slot = (uint32_t)NUM_FOR_EDICT (ent);
	for (size_t i = 0; i < node->num_components; ++i)
	{
		const void *data = node->components[i].data;
		switch (node->components[i].type)
		{
		case EDITOR_COMP_TRANSFORM:
		{
			const editor_comp_transform_t *from = data;
			node_transform_t			  *to = SV_NodeLoader_Give (slot, NODE_COMP_TRANSFORM);
			if (!to) break;
			VectorCopy (from->origin, to->origin);
			VectorCopy (from->angles, to->angles);
			to->scale = from->scale;
			break;
		}
		case EDITOR_COMP_INTERACTABLE:
		{
			const editor_comp_interactable_t *from = data;
			node_interactable_t				 *to = SV_NodeLoader_Give (slot, NODE_COMP_INTERACTABLE);
			if (!to) break;
			SV_NodeLoader_GiveString (&to->kind, from->type);
			SV_NodeLoader_GiveString (&to->prompt, from->prompt);
			to->strength = from->strength;
			break;
		}
		case EDITOR_COMP_PHYSICS_JOINT:
		{
			const editor_comp_physics_joint_t *from = data;
			node_joint_t					  *to = SV_NodeLoader_Give (slot, NODE_COMP_JOINT);
			if (!to) break;
			to->joint = from->type == EDITOR_JOINT_PRISMATIC ? NODE_JOINT_PRISMATIC : from->type == EDITOR_JOINT_FIXED ? NODE_JOINT_FIXED : NODE_JOINT_REVOLUTE;
			VectorCopy (from->axis, to->axis);
			VectorCopy (from->anchor, to->anchor);
			to->lower = from->limits[0];
			to->upper = from->limits[1];
			to->limited = from->enable_limit ? 1 : 0;
			to->mass = from->mass;
			to->damping = from->damping;
			to->stop = from->stop_player ? 1 : 0;
			break;
		}
		case EDITOR_COMP_MODEL:
		{
			const editor_comp_model_t *from = data;
			node_model_t			  *to = SV_NodeLoader_Give (slot, NODE_COMP_MODEL);
			if (!to) break;
			SV_NodeLoader_GiveString (&to->path, from->path);
			VectorCopy (from->mins, to->mins);
			VectorCopy (from->maxs, to->maxs);
			break;
		}
		case EDITOR_COMP_GEOMETRY:
		{
			node_geometry_t *to = SV_NodeLoader_Give (slot, NODE_COMP_GEOMETRY);
			if (to) SV_NodeLoader_GiveString (&to->ref, ((const editor_comp_geometry_t *)data)->ref);
			break;
		}
		default: break;
		}
	}
}

/* The field of that name on a script component, or NULL. */
static const editor_script_field_value_t *SV_NodeLoader_ScriptField (const editor_script_instance_t *inst, const char *name)
{
	if (!name || !name[0]) return NULL;
	for (size_t i = 0; i < inst->num_fields; ++i)
		if (!strcmp (inst->fields[i].name, name)) return &inst->fields[i];
	return NULL;
}

/* An entity a component's field names. Nothing, "world" and "none" are the
 * world. A targetname in the map wins; otherwise a node of this file, by the
 * name it was given. The word is the entity's number times the edict size,
 * as the ECS keeps an entity field. */
static uint32_t SV_NodeLoader_EntityWord (const char *name, edict_t *const *ents, const editor_node_t *const *nodes, size_t count)
{
	if (!name || !*name || !strcmp (name, "world") || !strcmp (name, "none")) return 0;
	for (int i = 1; i < sv.qcvm.num_edicts; ++i)
	{
		edict_t *e = EDICT_NUM (i);
		if (!e || e->free) continue;
		const char *target = PR_GetString (e->v.targetname);
		if (target && target[0] && !strcmp (target, name))
			return (uint32_t)i * (uint32_t)sv.qcvm.edict_size;
	}
	for (size_t i = 0; i < count; ++i)
		if (nodes[i] && nodes[i]->name && ents[i] && !strcmp (nodes[i]->name, name))
			return (uint32_t)NUM_FOR_EDICT (ents[i]) * (uint32_t)sv.qcvm.edict_size;
	Con_DPrintf ("NodeLoader: no entity \"%s\" for a component field\n", name);
	return 0;
}

/* A component the map's script declares, on the entity, with the file's
 * values. A component this game does not know is skipped: the progs were
 * built without it. A bool is the float the ECS stores; an entity field is
 * resolved once every node of the file exists. */
static void SV_NodeLoader_GiveScripts (edict_t *ent, const editor_node_t *node, edict_t *const *ents, const editor_node_t *const *nodes, size_t count)
{
	const uint32_t slot = (uint32_t)NUM_FOR_EDICT (ent);
	for (size_t s = 0; s < node->num_scripts; ++s)
	{
		const editor_script_instance_t *inst = &node->scripts[s];
		const char					   *layout = NULL;
		const char					   *fields[SV_ECS_FIELDS_MAX];
		memset (fields, 0, sizeof (fields));
		if (!SV_ECS_Describe (inst->name, &layout, fields) || !layout)
		{
			Con_DPrintf ("NodeLoader: %s is not a component of this game\n", inst->name);
			continue;
		}
		uint32_t *words = SV_ECS_Give (slot, inst->name);
		if (!words) continue;
		uint32_t total = 0;
		for (const char *p = layout; *p; ++p)
			total += *p == 'v' ? 3 : 1;
		if (total) memset (words, 0, total * sizeof (uint32_t));
		uint32_t *word = words;
		for (int f = 0; layout[f]; ++f)
		{
			const int							   n = layout[f] == 'v' ? 3 : 1;
			const editor_script_field_value_t	  *val = SV_NodeLoader_ScriptField (inst, fields[f]);
			if (layout[f] == 'v')
			{
				if (val && val->kind == 'v') memcpy (word, val->vector, 3 * sizeof (float));
			}
			else if (layout[f] == 's')
			{
				if (val && (val->kind == 's' || val->kind == 'e')) *word = (uint32_t)SV_ECS_NewString (val->text);
			}
			else if (layout[f] == 'e')
				*word = SV_NodeLoader_EntityWord (val && (val->kind == 'e' || val->kind == 's') ? val->text : "", ents, nodes, count);
			else if (val && (val->kind == 'f' || val->kind == 'b'))
			{
				const float number = val->number;
				memcpy (word, &number, sizeof (number));
			}
			word += n;
		}
	}
}

/* A brush named by a node's Geometry, and the pose it had when the map
 * started. Several nodes may name one brush; the first keeps it. */
typedef struct
{
	int	   node, brush;
	vec3_t node_origin, node_angles;
	vec3_t brush_origin, brush_angles;
	vec3_t model_mins, model_maxs; /* the brush model's own box, not one rewritten as it turns */
} node_brush_drive_t;

static node_brush_drive_t *node_drives;
static int					node_drive_count;

qboolean SV_NodeLoader_Drives (const edict_t *ent)
{
	if (!ent || ent->free || !node_drive_count) return false;
	const int n = NUM_FOR_EDICT ((edict_t *)ent);
	for (int i = 0; i < node_drive_count; ++i)
		if (node_drives[i].brush == n) return true;
	return false;
}

edict_t *SV_NodeLoader_Driver (const edict_t *brush)
{
	if (!brush || brush->free || !node_drive_count) return NULL;
	const int n = NUM_FOR_EDICT ((edict_t *)brush);
	for (int i = 0; i < node_drive_count; ++i)
		if (node_drives[i].brush == n)
		{
			edict_t *node = EDICT_NUM (node_drives[i].node);
			return node && !node->free ? node : NULL;
		}
	return NULL;
}

/* q = q1 * q2, the same product Box3D uses for a brush model's angles. */
static void NodeQuatMul (const float q1[4], const float q2[4], float out[4])
{
	out[0] = q1[3] * q2[0] + q2[3] * q1[0] + q1[1] * q2[2] - q1[2] * q2[1];
	out[1] = q1[3] * q2[1] + q2[3] * q1[1] + q1[2] * q2[0] - q1[0] * q2[2];
	out[2] = q1[3] * q2[2] + q2[3] * q1[2] + q1[0] * q2[1] - q1[1] * q2[0];
	out[3] = q1[3] * q2[3] - q1[0] * q2[0] - q1[1] * q2[1] - q1[2] * q2[2];
}

/* v turned by q, matching b3RotateVector. */
static void NodeQuatRotate (const float q[4], const float v[3], float out[3])
{
	const float qx = q[0], qy = q[1], qz = q[2], qs = q[3];
	const float t1x = qy * v[2] - qz * v[1];
	const float t1y = qz * v[0] - qx * v[2];
	const float t1z = qx * v[1] - qy * v[0];
	const float t2x = t1x + qs * v[0];
	const float t2y = t1y + qs * v[1];
	const float t2z = t1z + qs * v[2];
	out[0] = v[0] + 2.0f * (qy * t2z - qz * t2y);
	out[1] = v[1] + 2.0f * (qz * t2x - qx * t2z);
	out[2] = v[2] + 2.0f * (qx * t2y - qy * t2x);
}

static edict_t *SV_NodeLoader_BrushEntity (const char *ref, const edict_t *self)
{
	if (!ref || !ref[0] || !strcmp (ref, "worldspawn")) return NULL;
	for (int i = 1; i < sv.qcvm.num_edicts; ++i)
	{
		edict_t *e = EDICT_NUM (i);
		if (!e || e->free || e == self) continue;
		if (ref[0] == '*')
		{
			const char *model = PR_GetString (e->v.model);
			if (!model || strcmp (model, ref) || !SV_NodeLoader_BrushModel (model)) continue;
			return e;
		}
		const char *target = PR_GetString (e->v.targetname);
		if (!target || !target[0] || strcmp (target, ref)) continue;
		if (!SV_NodeLoader_BrushModel (PR_GetString (e->v.model))) continue;
		return e;
	}
	return NULL;
}

/* The named brush is the node's: it is no longer a prop of its own, and the
 * node does not keep a second, unturned box over the same shape. */
static void SV_NodeLoader_AttachBrushes (edict_t *const *ents, const editor_node_t *const *nodes, size_t count)
{
	if (!ents || !nodes) return;
	for (size_t i = 0; i < count; ++i)
	{
		const editor_node_t			 *node = nodes[i];
		edict_t						 *ent = ents[i];
		const editor_comp_geometry_t *geo = node ? EditorNode_GetComponent (node, EDITOR_COMP_GEOMETRY) : NULL;
		if (!ent || !geo || !geo->ref[0]) continue;
		edict_t *brush = SV_NodeLoader_BrushEntity (geo->ref, ent);
		if (!brush)
		{
			if (strcmp (geo->ref, "worldspawn"))
				Con_DPrintf ("NodeLoader: \"%s\" has no brush named %s\n", node->name ? node->name : "?", geo->ref);
			continue;
		}
		if (SV_NodeLoader_Drives (brush))
		{
			Con_DPrintf ("NodeLoader: brush %s is already part of a node\n", geo->ref);
			continue;
		}
		node_brush_drive_t *grown = (node_brush_drive_t *)realloc (node_drives, (size_t)(node_drive_count + 1) * sizeof (*grown));
		if (!grown) return;
		node_drives = grown;
		node_brush_drive_t *link = &node_drives[node_drive_count++];
		memset (link, 0, sizeof (*link));
		link->node = NUM_FOR_EDICT (ent);
		link->brush = NUM_FOR_EDICT (brush);
		VectorCopy (ent->v.origin, link->node_origin);
		VectorCopy (ent->v.angles, link->node_angles);
		VectorCopy (brush->v.origin, link->brush_origin);
		VectorCopy (brush->v.angles, link->brush_angles);
		VectorCopy (brush->v.mins, link->model_mins);
		VectorCopy (brush->v.maxs, link->model_maxs);
		/* PUSH, not toss: a prop_movable named by the door must not fall away
		 * on its own. BSP so the hull turns with the brush, as a door's does. */
		brush->v.movetype = MOVETYPE_PUSH;
		VectorCopy (vec3_origin, brush->v.velocity);
		VectorCopy (vec3_origin, brush->v.avelocity);
		if (brush->v.solid != SOLID_NOT) brush->v.solid = SOLID_BSP;
		SV_LinkEdict (brush, false);
		if (brush->v.solid == SOLID_BSP)
		{
			ent->v.solid = SOLID_NOT;
			SV_LinkEdict (ent, false);
		}
	}
}

/* Where the brush is drawn: origin + R(angles) * model point. That has to
 * stay fixed to the node. The model's points are not about the node, so the
 * brush entity's origin is not the node's. */
void SV_NodeLoader_DriveBrushes (void)
{
	for (int i = 0; i < node_drive_count; ++i)
	{
		const node_brush_drive_t *link = &node_drives[i];
		edict_t					 *node = EDICT_NUM (link->node);
		edict_t					 *brush = EDICT_NUM (link->brush);
		if (!node || node->free || !brush || brush->free) continue;
		float q_now[4], q_rest[4], q_brush[4], q_delta[4], q_out[4];
		PhysB3_AnglesToQuat (node->v.angles, q_now);
		PhysB3_AnglesToQuat (link->node_angles, q_rest);
		PhysB3_AnglesToQuat (link->brush_angles, q_brush);
		const float q_rest_inv[4] = {-q_rest[0], -q_rest[1], -q_rest[2], q_rest[3]};
		NodeQuatMul (q_now, q_rest_inv, q_delta); /* how the node has turned since the map started */
		NodeQuatMul (q_delta, q_brush, q_out);
		vec3_t origin, angles, offset, turned;
		PhysB3_QuatToAngles (q_out, angles);
		VectorSubtract (link->brush_origin, link->node_origin, offset);
		NodeQuatRotate (q_delta, offset, turned);
		VectorAdd (node->v.origin, turned, origin);
		vec3_t wmin, wmax, corner, spun;
		for (int c = 0; c < 8; ++c)
		{
			corner[0] = (c & 1) ? link->model_maxs[0] : link->model_mins[0];
			corner[1] = (c & 2) ? link->model_maxs[1] : link->model_mins[1];
			corner[2] = (c & 4) ? link->model_maxs[2] : link->model_mins[2];
			NodeQuatRotate (q_out, corner, spun);
			VectorAdd (origin, spun, spun);
			if (!c)
			{
				VectorCopy (spun, wmin);
				VectorCopy (spun, wmax);
				continue;
			}
			for (int k = 0; k < 3; ++k)
			{
				if (spun[k] < wmin[k]) wmin[k] = spun[k];
				if (spun[k] > wmax[k]) wmax[k] = spun[k];
			}
		}
		vec3_t mins, maxs;
		VectorSubtract (wmin, origin, mins);
		VectorSubtract (wmax, origin, maxs);
		if (origin[0] == brush->v.origin[0] && origin[1] == brush->v.origin[1] && origin[2] == brush->v.origin[2] &&
			angles[0] == brush->v.angles[0] && angles[1] == brush->v.angles[1] && angles[2] == brush->v.angles[2])
			continue;
		VectorCopy (origin, brush->v.origin);
		VectorCopy (angles, brush->v.angles);
		VectorCopy (mins, brush->v.mins);
		VectorCopy (maxs, brush->v.maxs);
		VectorSubtract (maxs, mins, brush->v.size);
		SV_LinkEdict (brush, false);
	}
}

void SV_NodeLoader_Load (const char *json, size_t length)
{
	editor_document_t doc;
	if (!EditorNode_Parse (&doc, json, length))
	{
		Con_Printf ("NodeLoader: parse failed\n");
		return;
	}
	Con_Printf ("NodeLoader: %zu nodes\n", doc.num_nodes);
	edict_t			   **made_ent = doc.num_nodes ? calloc (doc.num_nodes, sizeof (*made_ent)) : NULL;
	const editor_node_t **made_node = doc.num_nodes ? calloc (doc.num_nodes, sizeof (*made_node)) : NULL;
	size_t				 made = 0;
	if (doc.num_nodes && (!made_ent || !made_node))
	{
		free (made_ent);
		free (made_node);
		made_ent = NULL;
		made_node = NULL;
	}
	for (size_t i = 0; i < doc.num_nodes; ++i)
	{
		editor_node_t *node = &doc.nodes[i];
		/* A node with a Transform, an Interactable, or a script component is an entity.
		 * One with nothing of those has nowhere to be and nothing to carry. */
		if (!EditorNode_GetComponent (node, EDITOR_COMP_TRANSFORM) && !EditorNode_GetComponent (node, EDITOR_COMP_INTERACTABLE) && !node->num_scripts)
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
		/* A model to show, if there is one to be had. */
		const editor_comp_model_t *model = EditorNode_GetComponent (node, EDITOR_COMP_MODEL);
		const int				   model_index = model ? SV_NodeLoader_ModelIndex (model->path) : 0;
		if (model_index > 0)
		{
			ent->v.model = PR_SetEngineString (sv.model_precache[model_index]);
			ent->v.modelindex = model_index;
		}
		SV_NodeLoader_GiveComponents (ent, node);
		/* Grabbable: its body is described now, so that it is solid from the
		 * start, and made in SV_NodeLoader_Bind. */
		const uint32_t slot = (uint32_t)NUM_FOR_EDICT (ent);
		if (SV_NodeLoader_Of (slot, NODE_COMP_INTERACTABLE) && SV_NodeLoader_Of (slot, NODE_COMP_JOINT))
			SV_NodeLoader_Describe (ent, slot);
		SV_LinkEdict (ent, false);
		if (made_ent && made < doc.num_nodes)
		{
			made_ent[made] = ent;
			made_node[made] = node;
			++made;
		}
		else SV_NodeLoader_GiveScripts (ent, node, NULL, NULL, 0);
	}
	/* Script components after every node exists, so a field can name one of them. */
	for (size_t i = 0; i < made; ++i)
		SV_NodeLoader_GiveScripts (made_ent[i], made_node[i], made_ent, made_node, made);
	SV_NodeLoader_AttachBrushes (made_ent, made_node, made);
	free (made_ent);
	free (made_node);
	EditorNode_Free (&doc);
}

/* Makes one entity's body and joint. False if it cannot be, and is not to be
 * tried again. */
static qboolean SV_NodeLoader_Make (physb3_t *world, node_body_t *b, const node_joint_t *joint, edict_t *ent)
{
	const int type = (int)joint->joint;
	if (type != NODE_JOINT_REVOLUTE && type != NODE_JOINT_PRISMATIC && type != NODE_JOINT_FIXED)
	{
		Con_DPrintf ("NodeLoader: entity %d: joint type %g is not known\n", NUM_FOR_EDICT (ent), joint->joint);
		return false;
	}
	/* limits keep the unit they are given in: degrees to a hinge, units to a slider */
	const qboolean limited = joint->limited != 0 && joint->lower != joint->upper;
	const float	   lower = q_min (joint->lower, joint->upper), upper = q_max (joint->lower, joint->upper);
	const float	   mass = joint->mass > 0 ? joint->mass : NODE_DEFAULT_MASS;
	const float	   damping = joint->damping > 0 ? joint->damping : NODE_DEFAULT_DAMPING;
	const physb3_body_t body = PhysB3_AddLooseBox (world, b->mins, b->maxs, ent->v.origin, ent->v.angles, mass, damping);
	if (body < 0) return false;
	qboolean made;
	switch (type)
	{
	case NODE_JOINT_REVOLUTE: made = PhysB3_CreateHinge (world, body, b->pivot, b->axis, lower, upper, limited); break;
	case NODE_JOINT_PRISMATIC:
		made = PhysB3_CreateSlider (world, body, b->pivot, b->axis, lower, upper, limited);
		if (made) PhysB3_SetLinearDamping (world, body, damping); /* the joint's damping: a slider's is linear */
		break;
	default: made = PhysB3_CreateWeld (world, body, b->pivot); break;
	}
	if (!made)
	{
		PhysB3_Remove (world, body);
		return false;
	}
	SV_Box3D_Adopt (ent, body);
	if (SV_Box3D_BodyOf (ent) != body) return false;
	b->body = (float)body;
	b->state = NODE_BODY_BOUND;
	return true;
}

void SV_NodeLoader_Bind (void)
{
	if (!sv.qcvm.ecs_world) return;
	const uint64_t required = SV_ECS_Mask (node_component_defs[NODE_COMP_INTERACTABLE].name) | SV_ECS_Mask (node_component_defs[NODE_COMP_JOINT].name);
	if (!(SV_ECS_Mask (node_component_defs[NODE_COMP_INTERACTABLE].name) && SV_ECS_Mask (node_component_defs[NODE_COMP_JOINT].name))) return;
	physb3_t *world = NULL;
	for (uint32_t slot = 1; (slot = ECS_NextMatchUntil (sv.qcvm.ecs_world, slot, (uint32_t)qcvm->num_edicts, required, 0)) != ECS_INVALID_INDEX; ++slot)
	{
		edict_t *ent = EDICT_NUM (slot);
		if (ent->free) continue;
		node_body_t *b = SV_NodeLoader_Of (slot, NODE_COMP_BODY);
		if (!b && !(b = SV_NodeLoader_Describe (ent, slot))) continue;
		if (b->state == NODE_BODY_FAILED) continue;
		/* Still moved by its body: nothing to do. Otherwise (it is new, a
		 * saved game was loaded, Box3D was turned off and on, the body was
		 * lost) it is made where the entity is now. */
		if (b->state == NODE_BODY_BOUND && SV_Box3D_BodyOf (ent) == (physb3_body_t)b->body) continue;
		b->state = NODE_BODY_WAITING;
		if (!world && !(world = SV_Box3D_World ())) return;
		if (!SV_NodeLoader_Make (world, b, SV_NodeLoader_Of (slot, NODE_COMP_JOINT), ent)) b->state = NODE_BODY_FAILED;
	}
}

qboolean SV_NodeLoader_Joint (const edict_t *ent, editor_joint_type_t *type, vec3_t pivot, vec3_t axis)
{
	if (!ent || ent->free || !sv.qcvm.ecs_world) return false;
	const uint32_t		slot = (uint32_t)NUM_FOR_EDICT ((edict_t *)ent);
	const node_body_t  *b = SV_NodeLoader_Of (slot, NODE_COMP_BODY);
	const node_joint_t *joint = SV_NodeLoader_Of (slot, NODE_COMP_JOINT);
	if (!b || !joint || !SV_NodeLoader_Of (slot, NODE_COMP_INTERACTABLE) || b->state != NODE_BODY_BOUND) return false;
	if (SV_Box3D_BodyOf (ent) != (physb3_body_t)b->body) return false;
	*type = (int)joint->joint == NODE_JOINT_PRISMATIC ? EDITOR_JOINT_PRISMATIC : (int)joint->joint == NODE_JOINT_FIXED ? EDITOR_JOINT_FIXED : EDITOR_JOINT_REVOLUTE;
	VectorCopy (b->pivot, pivot);
	VectorCopy (b->axis, axis);
	return true;
}

/* A node with a joint is a physics object. `*stops` is whether walking into
 * it stops the player: Stop Player is on, or the joint is fixed. False if
 * `ent` is not one. */
qboolean SV_NodeLoader_StopPlayer (const edict_t *ent, qboolean *stops)
{
	if (!ent || ent->free || !stops || !sv.qcvm.ecs_world) return false;
	const node_joint_t *joint = SV_NodeLoader_Of ((uint32_t)NUM_FOR_EDICT ((edict_t *)ent), NODE_COMP_JOINT);
	if (!joint) return false;
	/* A weld cannot be pushed, so it is a wall whatever Stop Player says: a
	 * locked door stops the player. A hinge or a slider stops only when that
	 * option is on; otherwise the player walks into it and shoves it. */
	*stops = joint->stop != 0 || (int)joint->joint == NODE_JOINT_FIXED;
	return true;
}

/* Nearest first. One further than every one already kept is dropped. */
static void SV_NodeLoader_KeepPrompt (sv_node_prompt_t *out, int *count, int max, const sv_node_prompt_t *item)
{
	if (*count == max && !(item->distance < out[max - 1].distance)) return;
	int place = *count < max ? *count : max - 1;
	while (place > 0 && item->distance < out[place - 1].distance)
		--place;
	for (int i = (*count < max ? *count : max - 1); i > place; --i)
		out[i] = out[i - 1];
	out[place] = *item;
	if (*count < max) ++*count;
}

int SV_NodeLoader_Prompts (const vec3_t eye, int ignore, sv_node_prompt_t *out, int max)
{
	if (!sv.active || !eye || !out || max < 1 || !sv.qcvm.ecs_world) return 0;
	if (max > SV_NODE_PROMPTS) max = SV_NODE_PROMPTS;
	const uint64_t mask = SV_ECS_Mask (node_component_defs[NODE_COMP_INTERACTABLE].name);
	if (!mask) return 0;

	qcvm_t *was = qcvm;
	if (was != &sv.qcvm)
	{
		if (was) PR_SwitchQCVM (NULL);
		PR_SwitchQCVM (&sv.qcvm);
	}

	edict_t *skip = ignore > 0 && ignore < qcvm->num_edicts ? EDICT_NUM (ignore) : NULL;
	int		 count = 0;
	for (uint32_t slot = (uint32_t)svs.maxclients + 1;
		 (slot = ECS_NextMatchUntil (sv.qcvm.ecs_world, slot, (uint32_t)sv.qcvm.num_edicts, mask, 0)) != ECS_INVALID_INDEX; ++slot)
	{
		edict_t *ent = EDICT_NUM ((int)slot);
		if (!ent || ent->free) continue;
		const node_interactable_t *it = SV_NodeLoader_Of (slot, NODE_COMP_INTERACTABLE);
		if (!it) continue;
		const char *prompt = SV_ECS_String ((uint32_t)it->prompt);
		const char *kind = SV_ECS_String ((uint32_t)it->kind);
		const char *text = prompt && prompt[0] ? prompt : kind;
		if (!text || !text[0]) continue;

		/* The brush it drives is what the player sees. The node itself may
		 * be only the hinge, and not solid. */
		edict_t *show = ent;
		for (int i = 0; i < node_drive_count; ++i)
		{
			if (node_drives[i].node != (int)slot) continue;
			edict_t *brush = EDICT_NUM (node_drives[i].brush);
			if (brush && !brush->free) show = brush;
			break;
		}
		vec3_t center;
		qboolean sized = false;
		for (int k = 0; k < 3; ++k)
			if (show->v.absmax[k] > show->v.absmin[k] + 1.0f) sized = true;
		if (sized)
			for (int k = 0; k < 3; ++k)
				center[k] = (show->v.absmin[k] + show->v.absmax[k]) * 0.5f;
		else
			VectorCopy (show->v.origin, center);
		vec3_t away;
		VectorSubtract (center, eye, away);
		const float distance = VectorLength (away);
		if (!(distance < SV_NODE_PROMPT_REACH)) continue;

		vec3_t from, to;
		VectorCopy (eye, from);
		VectorCopy (center, to);
		const trace_t trace = SV_Move (from, vec3_origin, vec3_origin, to, MOVE_NOMONSTERS, skip);
		/* A wall in the way hides it. Hitting the thing itself, or nothing, does not. */
		if (!trace.startsolid && trace.fraction < 1 && trace.ent != show && trace.ent != ent) continue;

		sv_node_prompt_t item;
		memset (&item, 0, sizeof (item));
		VectorCopy (center, item.center);
		VectorCopy (center, item.at);
		item.at[2] = show->v.absmax[2] + 8.0f;
		if (item.at[2] < center[2] + 16.0f) item.at[2] = center[2] + 24.0f;
		item.distance = distance;
		q_strlcpy (item.text, text, sizeof (item.text));
		SV_NodeLoader_KeepPrompt (out, &count, max, &item);
	}

	if (was != &sv.qcvm)
	{
		PR_SwitchQCVM (NULL);
		if (was) PR_SwitchQCVM (was);
	}
	return count;
}

void SV_NodeLoader_Clear (void)
{
	/* Nothing is kept between maps: what a node is, is on its entity.
	 * A brush it was driving is the next map's, or none. */
	free (node_drives);
	node_drives = NULL;
	node_drive_count = 0;
}
