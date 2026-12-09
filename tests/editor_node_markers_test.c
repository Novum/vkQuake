/* Node markers in the editor's views: where a node's marker is (its Transform
 * origin in the world, a child's too; none without a Transform), what it
 * shows (grabbable, selected, a revolute hinge's pivot and axis), and which
 * one a click picks in the perspective view (a ray against small boxes) and
 * in an orthographic one (the nearest within a radius). */
#include "editor_node_markers.h"
#include "editor_node_ui.h"
#include "editor_node_inspector.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures;
#define CHECK(cond, ...)                                    \
	do                                                      \
	{                                                       \
		if (!(cond))                                        \
		{                                                   \
			++failures;                                     \
			printf ("FAIL %s:%d: ", __FILE__, __LINE__);    \
			printf (__VA_ARGS__);                           \
			printf ("\n");                                  \
		}                                                   \
	} while (0)

static bool Near (const float a[3], float x, float y, float z)
{
	return fabsf (a[0] - x) < 1e-4f && fabsf (a[1] - y) < 1e-4f && fabsf (a[2] - z) < 1e-4f;
}

static void TestBuild (void)
{
	editor_document_t doc;
	EditorNode_Init (&doc);
	const float		 door_at[3] = {64, 0, 32}, handle_at[3] = {96, 8, 40};
	editor_node_id_t door = EditorNode_CreatePoint (&doc, "door", door_at, EDITOR_NODE_NONE);
	editor_node_id_t handle = EditorNode_CreatePoint (&doc, "handle", handle_at, door);
	editor_node_id_t group = EditorNode_Create (&doc, "group", EDITOR_NODE_NONE); /* no Transform */
	CHECK (door && handle && group, "nodes made");

	editor_comp_physics_joint_t joint;
	EditorNode_DefaultComponent (EDITOR_COMP_PHYSICS_JOINT, &joint, sizeof (joint));
	joint.type = EDITOR_JOINT_REVOLUTE;
	joint.axis[0] = 0; joint.axis[1] = 0; joint.axis[2] = 2; /* not unit */
	joint.anchor[0] = -32; joint.anchor[1] = 0; joint.anchor[2] = 0;
	editor_comp_interactable_t inter;
	EditorNode_DefaultComponent (EDITOR_COMP_INTERACTABLE, &inter, sizeof (inter));
	CHECK (EditorNode_AddComponent (EditorNode_Get (&doc, door), EDITOR_COMP_PHYSICS_JOINT, &joint, sizeof (joint)), "joint");
	CHECK (EditorNode_AddComponent (EditorNode_Get (&doc, door), EDITOR_COMP_INTERACTABLE, &inter, sizeof (inter)), "interactable");
	/* a joint alone is not grabbable */
	joint.type = EDITOR_JOINT_PRISMATIC;
	CHECK (EditorNode_AddComponent (EditorNode_Get (&doc, handle), EDITOR_COMP_PHYSICS_JOINT, &joint, sizeof (joint)), "handle joint");

	editor_node_marker_t m[8];
	size_t				 n = EditorNodeMarkers_Build (&doc, handle, m, 8);
	CHECK (n == 2, "a marker for each node with a Transform, not the group: %zu", n);
	CHECK (m[0].id == door && Near (m[0].origin, 64, 0, 32), "door at its origin");
	CHECK (m[0].grabbable && !m[0].selected, "door grabbable, not selected");
	CHECK (Near (m[0].pivot, 32, 0, 32) && Near (m[0].axis, 0, 0, 1), "hinge at origin + anchor, unit axis");
	/* Transform is in the world: a child is where its own origin says, the
	 * parent's is not added. */
	CHECK (m[1].id == handle && Near (m[1].origin, 96, 8, 40), "child at its own world origin");
	CHECK (!m[1].grabbable && m[1].selected, "handle not grabbable, selected");
	CHECK (m[1].slides && Near (m[1].axis, 0, 0, 1) && Near (m[1].pivot, 64, 8, 40), "a prismatic joint's slide: both ways along its axis, not a hinge");
	CHECK (!m[0].slides, "the hinge is not a slide");

	/* re-parenting moves nothing */
	EditorNode_SetParent (&doc, handle, EDITOR_NODE_NONE);
	n = EditorNodeMarkers_Build (&doc, EDITOR_NODE_NONE, m, 8);
	CHECK (n == 2 && Near (m[1].origin, 96, 8, 40), "hierarchy is a relation, not an offset");
	CHECK (EditorNodeMarkers_Build (&doc, EDITOR_NODE_NONE, m, 1) == 1, "at most max");
	CHECK (EditorNodeMarkers_Build (NULL, EDITOR_NODE_NONE, m, 8) == 0, "no document");

	/* a zero axis falls back to z */
	EditorNode_RemoveComponent (EditorNode_Get (&doc, door), EDITOR_COMP_PHYSICS_JOINT);
	joint.type = EDITOR_JOINT_REVOLUTE;
	joint.axis[0] = joint.axis[1] = joint.axis[2] = 0;
	EditorNode_AddComponent (EditorNode_Get (&doc, door), EDITOR_COMP_PHYSICS_JOINT, &joint, sizeof (joint));
	n = EditorNodeMarkers_Build (&doc, EDITOR_NODE_NONE, m, 8);
	CHECK (Near (m[0].axis, 0, 0, 1), "zero axis shown as z");

	/* a fixed joint has no line, but is still grabbable */
	EditorNode_RemoveComponent (EditorNode_Get (&doc, door), EDITOR_COMP_PHYSICS_JOINT);
	joint.type = EDITOR_JOINT_FIXED;
	EditorNode_AddComponent (EditorNode_Get (&doc, door), EDITOR_COMP_PHYSICS_JOINT, &joint, sizeof (joint));
	n = EditorNodeMarkers_Build (&doc, EDITOR_NODE_NONE, m, 8);
	CHECK (Near (m[0].axis, 0, 0, 0) && !m[0].slides && m[0].grabbable, "a fixed joint: no line, still grabbable");
	EditorNode_Free (&doc);
}

static editor_node_marker_t At (float x, float y, float z)
{
	editor_node_marker_t m;
	memset (&m, 0, sizeof (m));
	m.origin[0] = x; m.origin[1] = y; m.origin[2] = z;
	return m;
}

static void TestRayBox (void)
{
	const float start[3] = {0, 0, 0}, dir[3] = {2, 0, 0}, center[3] = {100, 0, 0};
	float		t = -1;
	CHECK (EditorNodeMarkers_RayBox (start, dir, center, 4, &t) && fabsf (t - 96) < 1e-3f, "hits the near face, in units: %g", t);
	const float off[3] = {100, 5, 0};
	CHECK (!EditorNodeMarkers_RayBox (start, dir, off, 4, &t), "misses beside");
	const float behind[3] = {-100, 0, 0};
	CHECK (!EditorNodeMarkers_RayBox (start, dir, behind, 4, &t), "not behind");
	const float inside[3] = {1, 0, 0};
	CHECK (EditorNodeMarkers_RayBox (start, dir, inside, 4, &t) && t == 0, "from inside: 0");
	const float diag[3] = {1, 1, 1}, far[3] = {50, 50, 50};
	CHECK (EditorNodeMarkers_RayBox (start, diag, far, 1, &t) && fabsf (t - sqrtf (3) * 49) < 1e-2f, "diagonal");
	const float zero[3] = {0, 0, 0};
	CHECK (!EditorNodeMarkers_RayBox (start, zero, center, 4, &t), "no direction");
}

static void TestPick3D (void)
{
	editor_node_marker_t m[3] = {At (200, 0, 0), At (100, 1, 0), At (100, 0, 40)};
	const float			 start[3] = {0, 0, 0}, dir[3] = {1, 0, 0};
	float				 t;
	CHECK (EditorNodeMarkers_Pick3D (m, 3, start, dir, 2, 0, &t) == 1 && t < 100, "the nearest along the ray");
	CHECK (EditorNodeMarkers_Pick3D (m, 1, start, dir, 2, 0, &t) == 0 && fabsf (t - 198) < 1e-3f, "only one");
	/* off the ray by 3 units at 100: missed with a 2-unit box, hit when the box
	 * grows with distance (0.04 per unit: 4 at 100) */
	editor_node_marker_t side = At (100, 3, 0);
	CHECK (EditorNodeMarkers_Pick3D (&side, 1, start, dir, 2, 0, NULL) == -1, "small box missed");
	CHECK (EditorNodeMarkers_Pick3D (&side, 1, start, dir, 2, 0.04f, NULL) == 0, "far boxes grow");
	editor_node_marker_t back = At (-100, 0, 0);
	CHECK (EditorNodeMarkers_Pick3D (&back, 1, start, dir, 2, 0.04f, NULL) == -1, "not behind the camera");
	CHECK (EditorNodeMarkers_Pick3D (m, 0, start, dir, 2, 0, NULL) == -1, "none");
}

static void TestPick2D (void)
{
	editor_node_marker_t m[3] = {At (0, 0, 0), At (10, 0, 100), At (0, 50, 6)};
	float				 d2;
	/* top view: h = x, v = y; depth (z) ignored */
	CHECK (EditorNodeMarkers_Pick2D (m, 3, 0, 1, 7, 0, 8, &d2) == 1 && fabsf (d2 - 9) < 1e-4f, "nearest in the plane, depth ignored");
	CHECK (EditorNodeMarkers_Pick2D (m, 3, 0, 1, 30, 30, 8, NULL) == -1, "none within the radius");
	/* side view: h = y, v = z */
	CHECK (EditorNodeMarkers_Pick2D (m, 3, 1, 2, 50, 5, 8, NULL) == 2, "side view");
	CHECK (EditorNodeMarkers_Pick2D (m, 3, 3, 1, 0, 0, 8, NULL) == -1, "bad axis");
}

static void TestMove (void)
{
	EditorNodeUI_Init ();
	EditorNodeUI_Clear ();
	const float		 at[3] = {1, 2, 3}, to[3] = {16, 2, 3};
	editor_node_id_t id = EditorNodeUI_PlacePoint ("door", at, EDITOR_NODE_NONE);
	EditorNodeUI_MarkSaved ();
	CHECK (EditorNodeUI_SetOrigin (id, at) && !EditorNodeUI_Dirty (), "not moved, unchanged");
	CHECK (EditorNodeUI_SetOrigin (id, to) && EditorNodeUI_Dirty (), "moved, changed");
	editor_node_marker_t m[2];
	CHECK (EditorNodeMarkers_Build (EditorNodeUI_Document (), EditorNodeInspector_Selected (), m, 2) == 1 && Near (m[0].origin, 16, 2, 3) && m[0].selected,
		"marker follows, selected");
	editor_node_id_t bare = EditorNode_Create (EditorNodeUI_Document (), "bare", EDITOR_NODE_NONE);
	CHECK (!EditorNodeUI_SetOrigin (bare, to), "no Transform, no move");
	EditorNodeUI_Shutdown ();
}

int main (void)
{
	TestBuild ();
	TestRayBox ();
	TestPick3D ();
	TestPick2D ();
	TestMove ();
	if (failures) printf ("%d failure(s)\n", failures);
	else printf ("editor node markers: ok\n");
	return failures ? 1 : 0;
}
