/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Where the editor shows the node document's nodes, and which one a click
 * picks. Nothing here depends on the engine.
 *
 * A node has a marker where its Transform origin is. Transform origins are
 * in the world (editor_node.h): the hierarchy is a relation and is not walked,
 * so a child's marker is at its own origin. A node with no Transform has no
 * place and no marker. A revolute PhysicsJoint's hinge is drawn at the pivot,
 * origin + anchor, as a line from it along its axis (one way: the way the
 * axis points). A prismatic one's slide is drawn through the pivot as a
 * line both ways along its axis, with a tick at each end. A fixed one has
 * no line. A node with a Model has its model drawn at the origin, turned by
 * the Transform's angles, and the Model's bounds as a box about the origin. */
#ifndef QUIVER_EDITOR_NODE_MARKERS_H
#define QUIVER_EDITOR_NODE_MARKERS_H

#include "editor_node.h"

typedef struct
{
	editor_node_id_t id;
	float			 origin[3];
	float			 pivot[3]; /* a revolute or prismatic joint's: origin + anchor */
	float			 axis[3];  /* unit; zero unless there is a revolute or prismatic joint */
	bool			 slides;   /* the joint is prismatic: its axis is drawn both ways */
	bool			 grabbable; /* an Interactable and a PhysicsJoint */
	bool			 selected;
	float			 angles[3];		/* the Transform's */
	char			 model[128];	/* the Model's path, or empty */
	bool			 has_box;		/* a Model with bounds that are a box */
	float			 mins[3], maxs[3]; /* the Model's bounds in the world: origin + its mins and maxs */
} editor_node_marker_t;

/* The markers of a document, at most `max`; how many there are. */
size_t EditorNodeMarkers_Build (const editor_document_t *doc, editor_node_id_t selected, editor_node_marker_t *out, size_t max);

/* Where a ray from `start` along `dir` (need not be unit length) first meets
 * the box of half size `half` about `center`, as a distance along the unit
 * ray; false if it does not, or only behind `start`. */
bool EditorNodeMarkers_RayBox (const float start[3], const float dir[3], const float center[3], float half, float *distance);

/* The nearest marker a ray meets, its index or -1. Each marker is a box whose
 * half size is `min_half` units, or `half_per_unit` times its distance from
 * `start` along the ray if that is more: so that one far away is as easy to
 * click as one near. `distance`, if not NULL, is given how far along the ray. */
int EditorNodeMarkers_Pick3D (const editor_node_marker_t *markers, size_t count, const float start[3], const float dir[3], float min_half, float half_per_unit,
	float *distance);

/* The nearest marker to (x, y) on the plane of axes h and v (0 x, 1 y, 2 z),
 * within `radius`; its index or -1. `distance2`, if not NULL, is given the
 * square of how far. */
int EditorNodeMarkers_Pick2D (const editor_node_marker_t *markers, size_t count, int h, int v, float x, float y, float radius, float *distance2);

#endif
