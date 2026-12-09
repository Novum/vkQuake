/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Node markers for the editor's views. See editor_node_markers.h. */
#include "editor_node_markers.h"
#include <stdio.h>

#include <math.h>
#include <string.h>

size_t EditorNodeMarkers_Build (const editor_document_t *doc, editor_node_id_t selected, editor_node_marker_t *out, size_t max)
{
	size_t count = 0;
	if (!doc || !out) return 0;
	for (size_t i = 0; i < doc->num_nodes && count < max; ++i)
	{
		const editor_node_t			   *node = &doc->nodes[i];
		const editor_comp_transform_t *xf = EditorNode_GetComponent (node, EDITOR_COMP_TRANSFORM);
		if (!xf) continue;
		editor_node_marker_t *m = &out[count++];
		memset (m, 0, sizeof (*m));
		m->id = node->id;
		m->selected = selected != EDITOR_NODE_NONE && node->id == selected;
		memcpy (m->origin, xf->origin, sizeof (m->origin));
		memcpy (m->pivot, xf->origin, sizeof (m->pivot));
		memcpy (m->angles, xf->angles, sizeof (m->angles));
		const editor_comp_model_t *model = EditorNode_GetComponent (node, EDITOR_COMP_MODEL);
		if (model)
		{
			snprintf (m->model, sizeof (m->model), "%s", model->path);
			m->has_box = model->mins[0] < model->maxs[0] && model->mins[1] < model->maxs[1] && model->mins[2] < model->maxs[2];
			for (int k = 0; k < 3; ++k) { m->mins[k] = xf->origin[k] + model->mins[k]; m->maxs[k] = xf->origin[k] + model->maxs[k]; }
		}
		const editor_comp_physics_joint_t *joint = EditorNode_GetComponent (node, EDITOR_COMP_PHYSICS_JOINT);
		m->grabbable = joint && EditorNode_GetComponent (node, EDITOR_COMP_INTERACTABLE);
		if (joint && (joint->type == EDITOR_JOINT_REVOLUTE || joint->type == EDITOR_JOINT_PRISMATIC))
		{
			m->slides = joint->type == EDITOR_JOINT_PRISMATIC;
			const float length = sqrtf (joint->axis[0] * joint->axis[0] + joint->axis[1] * joint->axis[1] + joint->axis[2] * joint->axis[2]);
			for (int k = 0; k < 3; ++k)
			{
				m->pivot[k] = xf->origin[k] + joint->anchor[k];
				m->axis[k] = length > 1e-6f ? joint->axis[k] / length : (k == 2 ? 1.0f : 0.0f);
			}
		}
	}
	return count;
}

bool EditorNodeMarkers_RayBox (const float start[3], const float dir[3], const float center[3], float half, float *distance)
{
	const float length = sqrtf (dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
	if (!(length > 1e-8f) || !(half > 0)) return false;
	float near = -INFINITY, far = INFINITY;
	for (int k = 0; k < 3; ++k)
	{
		const float d = dir[k] / length, low = center[k] - half - start[k], high = center[k] + half - start[k];
		if (fabsf (d) < 1e-12f)
		{
			if (low > 0 || high < 0) return false; /* beside the slab, going along it */
			continue;
		}
		float t0 = low / d, t1 = high / d;
		if (t0 > t1)
		{
			const float t = t0;
			t0 = t1;
			t1 = t;
		}
		if (t0 > near) near = t0;
		if (t1 < far) far = t1;
		if (near > far) return false;
	}
	if (far < 0) return false;
	if (distance) *distance = near > 0 ? near : 0;
	return true;
}

int EditorNodeMarkers_Pick3D (const editor_node_marker_t *markers, size_t count, const float start[3], const float dir[3], float min_half, float half_per_unit,
	float *distance)
{
	const float length = sqrtf (dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
	if (!markers || !(length > 1e-8f)) return -1;
	int	  best = -1;
	float best_t = INFINITY;
	for (size_t i = 0; i < count; ++i)
	{
		const float *c = markers[i].origin;
		const float	 along = ((c[0] - start[0]) * dir[0] + (c[1] - start[1]) * dir[1] + (c[2] - start[2]) * dir[2]) / length;
		if (along <= 0) continue;
		const float half = fmaxf (min_half, along * half_per_unit);
		float		t;
		if (EditorNodeMarkers_RayBox (start, dir, c, half, &t) && t < best_t)
		{
			best_t = t;
			best = (int)i;
		}
	}
	if (best >= 0 && distance) *distance = best_t;
	return best;
}

int EditorNodeMarkers_Pick2D (const editor_node_marker_t *markers, size_t count, int h, int v, float x, float y, float radius, float *distance2)
{
	if (!markers || h < 0 || h > 2 || v < 0 || v > 2) return -1;
	int	  best = -1;
	float best_d = radius * radius;
	for (size_t i = 0; i < count; ++i)
	{
		const float dx = markers[i].origin[h] - x, dy = markers[i].origin[v] - y, d = dx * dx + dy * dy;
		if (d <= best_d)
		{
			best_d = d;
			best = (int)i;
		}
	}
	if (best >= 0 && distance2) *distance2 = best_d;
	return best;
}
