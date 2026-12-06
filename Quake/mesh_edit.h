/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A model's shape as something that can be changed: points, the triangles
 * between them and the joints that hold them, read from and written to MD5.
 * No engine dependencies. See docs/model-editor.md.
 *
 * A point is a place on the model and what holds it there: one joint or
 * several, each with a share. A triangle is three points, and for each of
 * its corners where on its surface's picture that corner is. Two triangles
 * that meet at a point share it, whatever their corners are on the picture:
 * MD5's own vertices, which are a place and a place on the picture together,
 * are made of these when a model is written and merged into them when one
 * is read.
 *
 * What is chosen, of points and of triangles, is kept with the shape, so
 * that a copy of a shape, kept to go back to, has it too.
 */
#ifndef QUIVER_MESH_EDIT_H
#define QUIVER_MESH_EDIT_H
#include <stdbool.h>
#include <stddef.h>

#define MESH_NAME		64
#define MESH_PATH		128
#define MESH_MOST_HOLDS 4 /* joints that share a point */

typedef struct
{
	char  name[MESH_NAME];
	int	  parent;  /* -1 for none */
	float at[3];   /* where it is, in the model's own space */
	float turn[4]; /* how it is turned there: x, y, z, w */
} mesh_joint_t;

typedef struct
{
	float at[3];
	int	  joints[MESH_MOST_HOLDS];
	float shares[MESH_MOST_HOLDS];
	int	  holds;
	bool  chosen;
} mesh_point_t;

typedef struct
{
	int	  points[3];
	float uv[3][2];
	bool  chosen;
} mesh_triangle_t;

typedef struct
{
	char			 shader[MESH_PATH]; /* its picture, as MD5 names it: a path with no ending */
	mesh_point_t	*points;
	int				 point_count, point_room;
	mesh_triangle_t *triangles;
	int				 triangle_count, triangle_room;
} mesh_surface_t;

typedef struct
{
	mesh_joint_t   *joints;
	int				joint_count;
	mesh_surface_t *surfaces;
	int				surface_count;
} mesh_t;

/* A shape with nothing in it; and letting go of all a shape has. */
void Mesh_Init (mesh_t *mesh);
void Mesh_Free (mesh_t *mesh);
/* A shape with one joint, "origin", at the model's origin, and no surfaces: what a new model begins as. */
bool Mesh_New (mesh_t *mesh);
/* `to`, which must be empty or freed, becomes a copy of `from`. False if there is no memory for it. */
bool Mesh_Copy (mesh_t *to, const mesh_t *from);

/* Reads an .md5mesh. False, with why, for text that is not one. */
bool Mesh_ReadMD5 (mesh_t *mesh, const char *text, char *error, size_t error_size);
/* The shape as an .md5mesh, and as an .md5anim of one frame in which it stands as it is. Text to be freed with
 * free, its length in `length` if that is not NULL; NULL if there is no memory. */
char *Mesh_WriteMD5 (const mesh_t *mesh, size_t *length);
char *Mesh_WriteMD5Anim (const mesh_t *mesh, size_t *length);

/* Reads a Wavefront .obj: its points, its places on the picture, and its faces, each with as many corners as it has,
 * made into triangles. Each material it uses (usemtl) is a surface, whose shader is `shader` and the material's name
 * after an underscore; with no material, `shader` alone. An .obj is taken to be as most programs write it, with up
 * toward its Y and its front toward -Z: Quake's up is Z and its front X. Everything is held by one joint, "origin".
 * False, with why, for text that is not one. */
bool Mesh_ReadOBJ (mesh_t *mesh, const char *text, const char *shader, char *error, size_t error_size);
/* The shape as an .obj, the other way about: up Y, front -Z, a material for each surface named for its shader's last
 * part. Joints are left behind. Text to be freed with free; NULL if there is no memory. */
char *Mesh_WriteOBJ (const mesh_t *mesh, size_t *length);

/* Adding to it. Each returns the number of what was added, or -1. A point added is held by one joint. */
int Mesh_AddSurface (mesh_t *mesh, const char *shader);
int Mesh_AddPoint (mesh_t *mesh, int surface, const float at[3], int joint);
int Mesh_AddTriangle (mesh_t *mesh, int surface, int a, int b, int c);
/* A box between two corners, and a prism of so many sides standing on a place: all of it left chosen, and nothing
 * else. Held by joint 0. */
bool Mesh_AddBox (mesh_t *mesh, int surface, const float low[3], const float high[3]);
bool Mesh_AddCylinder (mesh_t *mesh, int surface, const float base[3], float radius, float height, int sides);

/* What is chosen. A triangle that is chosen brings its three points with it wherever points are what is acted on. */
void Mesh_ChooseNone (mesh_t *mesh);
void Mesh_ChooseAll (mesh_t *mesh, bool triangles);
int	 Mesh_ChosenPoints (const mesh_t *mesh);	/* how many points would move */
int	 Mesh_ChosenTriangles (const mesh_t *mesh);
/* The middle of the points that would move. False if none would. */
bool Mesh_ChosenMiddle (const mesh_t *mesh, float middle[3]);

/* Changing it. Each acts on what is chosen. */
void Mesh_Move (mesh_t *mesh, const float by[3]);
void Mesh_Scale (mesh_t *mesh, const float about[3], const float by[3]);
void Mesh_Turn (mesh_t *mesh, const float about[3], int axis, float degrees);
/* The chosen triangles are pushed out along the way they face, with walls from where they were: false if none is
 * chosen. The triangles pushed out are left chosen. */
bool Mesh_Extrude (mesh_t *mesh, float distance);
/* Chosen triangles go; with none chosen, chosen points go, and every triangle that had one. Points nothing uses
 * any more go too. */
void Mesh_Delete (mesh_t *mesh);
/* Chosen triangles face the other way. */
void Mesh_Flip (mesh_t *mesh);
/* Chosen points of a surface that are within a distance of each other become one. Returns how many went. */
int Mesh_Weld (mesh_t *mesh, float within);
/* Lays the picture on the chosen triangles from the side each most faces, so many units of the model to one
 * width of the picture. */
void Mesh_ProjectUV (mesh_t *mesh, float units_across);

/* More to begin with: a flat square facing up, and a ball of so many rings and sides. Left chosen, as a box is. */
bool Mesh_AddPlane (mesh_t *mesh, int surface, const float middle[3], float size);
bool Mesh_AddBall (mesh_t *mesh, int surface, const float middle[3], float radius, int rings, int sides);

/* A triangle between three chosen points, or triangles between more of them, in the order they lie round their
 * middle: made to face `eye`, and laid with the picture. Each surface's own chosen points. Returns how many
 * triangles were made. */
int Mesh_Fill (mesh_t *mesh, const float eye[3]);
/* Every side of a chosen triangle is cut in two at its middle, and every triangle that has such a side is made into
 * as many as it then needs, so that no gap is left: a chosen triangle becomes four. With no triangle chosen, every
 * side whose two ends are chosen points is cut instead. Returns how many sides were cut. */
int Mesh_Cut (mesh_t *mesh);
/* Each chosen point is drawn toward the middle of the points it shares a side with, by `amount` of the way (0 to 1),
 * so many times over. A point on the rim of an open shape stays where it is. */
void Mesh_Smooth (mesh_t *mesh, float amount, int times);
/* The chosen triangles again, on points of their own, in the same place: the new ones are chosen and the old are
 * not. Returns how many. */
int Mesh_Duplicate (mesh_t *mesh);
/* The chosen triangles again on the other side of the model: across the plane through the origin that an axis
 * stands on (1 for left and right), facing outward still. A point held by a joint whose name ends in _l is held by
 * the one that ends in _r, and the other way about, where there is one. The new ones are chosen. */
int Mesh_Mirror (mesh_t *mesh, int axis);
/* What is chosen grows to all that is joined to it: triangles that share points, and for points their points. */
void Mesh_ChooseLinked (mesh_t *mesh, bool triangles);
/* The chosen triangles are given points of their own wherever they shared one with a triangle that is not chosen:
 * the edge between them is then a hard one, and they come away when moved. Returns how many points were made. */
int Mesh_Detach (mesh_t *mesh);
/* The chosen points of each surface become one, at their middle. Returns how many went. */
int Mesh_Collapse (mesh_t *mesh);
/* The chosen points go to the nearest place that is a whole number of `grid` on each axis. */
void Mesh_Snap (mesh_t *mesh, float grid);
/* The picture slid across the chosen triangles, and made larger or smaller on them about its middle there. With no
 * triangle chosen, the corners at chosen points are what are moved: the picture can be laid by hand, a corner at a time. */
void Mesh_SlidePicture (mesh_t *mesh, const float by[2]);
void Mesh_ScalePicture (mesh_t *mesh, const float by[2]);

/* The chosen points are held by one joint alone; or by it for a share, and by what held them for the rest. */
void Mesh_Hold (mesh_t *mesh, int joint);
void Mesh_HoldShare (mesh_t *mesh, int joint, float share);
/* Chooses the points a joint holds more than any other does, or the triangles that have such a point. */
void Mesh_ChooseHeld (mesh_t *mesh, int joint, bool triangles);

/* The joints themselves. A joint added hangs from a parent (or none, -1), at a place, unturned, and comes after
 * every joint there is: a joint comes after the one it hangs from, as MD5 has it. Its name is given or, for NULL, made
 * up; a name a joint has already is refused. Returns its number, or -1. */
int Mesh_AddJoint (mesh_t *mesh, const char *name, int parent, const float at[3]);
/* A joint moved, and with it the joints that hang from it if `children`; the points stay where they are, and are
 * held from where the joints now are. */
bool Mesh_MoveJoint (mesh_t *mesh, int joint, const float by[3], bool children);
/* A joint taken away: what it held is held by the joint it hung from, and what hung from it hangs from that. The
 * one joint a shape has, or one that hangs from none, cannot be. */
bool Mesh_RemoveJoint (mesh_t *mesh, int joint);
bool Mesh_RenameJoint (mesh_t *mesh, int joint, const char *name);
int	 Mesh_FindJoint (const mesh_t *mesh, const char *name);

/* The first triangle a line from a place in a direction meets: which surface and which triangle, and how far. */
bool Mesh_PickTriangle (const mesh_t *mesh, const float from[3], const float direction[3], int *surface, int *triangle, float *distance);
/* The box the shape fills. False for a shape with no points. */
bool Mesh_Bounds (const mesh_t *mesh, float low[3], float high[3]);
int	 Mesh_TriangleCount (const mesh_t *mesh);
int	 Mesh_PointCount (const mesh_t *mesh);

#endif
