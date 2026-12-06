/* A model's shape changed and written: Quake/mesh_edit.c, with no engine. Given a real .md5mesh as its argument, it
 * also reads that, writes it, and reads what it wrote. */
#undef NDEBUG
#include "mesh_edit.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Whether every triangle of a shape that bulges everywhere faces away from its middle. */
static bool faces_out (const mesh_t *mesh)
{
	float low[3], high[3];
	if (!Mesh_Bounds (mesh, low, high)) return false;
	const float middle[3] = {(low[0] + high[0]) / 2, (low[1] + high[1]) / 2, (low[2] + high[2]) / 2};
	for (int i = 0; i < mesh->surface_count; ++i)
		for (int k = 0; k < mesh->surfaces[i].triangle_count; ++k)
		{
			const mesh_surface_t *s = &mesh->surfaces[i];
			const float			 *a = s->points[s->triangles[k].points[0]].at, *b = s->points[s->triangles[k].points[1]].at, *c = s->points[s->triangles[k].points[2]].at;
			const float			  u[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]}, v[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
			const float			  n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
			const float			  from[3] = {(a[0] + b[0] + c[0]) / 3 - middle[0], (a[1] + b[1] + c[1]) / 3 - middle[1], (a[2] + b[2] + c[2]) / 3 - middle[2]};
			if (n[0] * from[0] + n[1] * from[1] + n[2] * from[2] <= 0) return false;
		}
	return true;
}

static int count_of (const char *text, const char *word)
{
	int found = 0;
	for (const char *at = text; (at = strstr (at, word)) != NULL; at += strlen (word))
		++found;
	return found;
}

static bool near (float a, float b)
{
	return fabsf (a - b) < 1e-4f;
}

static char *file_text (const char *path)
{
	FILE *file = fopen (path, "rb");
	if (!file) return NULL;
	fseek (file, 0, SEEK_END);
	const long size = ftell (file);
	fseek (file, 0, SEEK_SET);
	char *text = malloc ((size_t)size + 1);
	if (fread (text, 1, (size_t)size, file) != (size_t)size) size == 0 ? (void)0 : abort ();
	text[size] = 0;
	fclose (file);
	return text;
}

int main (int argc, char **argv)
{
	mesh_t		mesh, copy, back;
	char		error[200] = "";
	float		low[3], high[3], middle[3];
	const float corner_low[3] = {-8, -4, 0}, corner_high[3] = {8, 4, 16}, origin[3] = {0, 0, 0};

	/* A new model is one joint and nothing else. A box is eight points and twelve triangles that face outward, all of it chosen. */
	assert (Mesh_New (&mesh) && mesh.joint_count == 1 && !strcmp (mesh.joints[0].name, "origin") && mesh.joints[0].parent == -1);
	assert (Mesh_AddSurface (&mesh, "models/crate") == 0 && Mesh_AddBox (&mesh, 0, corner_low, corner_high));
	assert (Mesh_PointCount (&mesh) == 8 && Mesh_TriangleCount (&mesh) == 12 && faces_out (&mesh));
	assert (Mesh_ChosenTriangles (&mesh) == 12 && Mesh_ChosenPoints (&mesh) == 8);
	assert (Mesh_Bounds (&mesh, low, high) && low[0] == -8 && low[2] == 0 && high[1] == 4 && high[2] == 16);
	assert (Mesh_ChosenMiddle (&mesh, middle) && near (middle[0], 0) && near (middle[2], 8));
	assert (!Mesh_AddBox (&mesh, 3, corner_low, corner_high) && Mesh_AddTriangle (&mesh, 0, 0, 0, 1) < 0 && Mesh_AddTriangle (&mesh, 0, 0, 1, 99) < 0);

	/* Written, each side has its own place on the picture, so the file has three vertices at each corner, but they are
	 * held as one: read back, it is eight points again where they were. */
	size_t length = 0;
	char  *text = Mesh_WriteMD5 (&mesh, &length);
	assert (text && strlen (text) == length && strstr (text, "numJoints 1\nnumMeshes 1") && strstr (text, "shader \"models/crate\""));
	assert (strstr (text, "numverts 24\n") && strstr (text, "numtris 12\n") && strstr (text, "numweights 8\n") && count_of (text, "\tweight ") == 8);
	assert (Mesh_ReadMD5 (&back, text, error, sizeof (error)));
	assert (back.joint_count == 1 && back.surface_count == 1 && Mesh_PointCount (&back) == 8 && Mesh_TriangleCount (&back) == 12 && faces_out (&back));
	assert (Mesh_Bounds (&back, low, high) && low[0] == -8 && high[2] == 16 && !strcmp (back.surfaces[0].shader, "models/crate"));
	for (int k = 0; k < 12; ++k)
		for (int c = 0; c < 3; ++c)
			assert (near (back.surfaces[0].triangles[k].uv[c][0], mesh.surfaces[0].triangles[k].uv[c][0]) && near (back.surfaces[0].triangles[k].uv[c][1], mesh.surfaces[0].triangles[k].uv[c][1]));
	Mesh_Free (&back);
	free (text);
	char *anim = Mesh_WriteMD5Anim (&mesh, NULL);
	assert (anim && strstr (anim, "numFrames 1\nnumJoints 1") && strstr (anim, "\"origin\" -1 0 0") && strstr (anim, "( -8 -4 0 ) ( 8 4 16 )") && strstr (anim, "frame 0 {"));
	free (anim);

	/* The top pushed out: the box is taller, has walls where the top was, still faces outward, and the top is what is chosen. */
	Mesh_ChooseNone (&mesh);
	int found_surface = -1, found = -1;
	float far_off = 0;
	const float above[3] = {1, 1, 100}, down[3] = {0, 0, -1};
	assert (Mesh_PickTriangle (&mesh, above, down, &found_surface, &found, &far_off) && found_surface == 0 && near (far_off, 84));
	const float aside[3] = {100, 100, 100};
	assert (!Mesh_PickTriangle (&mesh, aside, down, NULL, NULL, NULL));
	for (int k = 0; k < mesh.surfaces[0].triangle_count; ++k)
	{
		const mesh_triangle_t *t = &mesh.surfaces[0].triangles[k];
		const mesh_point_t	  *p = mesh.surfaces[0].points;
		mesh.surfaces[0].triangles[k].chosen = p[t->points[0]].at[2] == 16 && p[t->points[1]].at[2] == 16 && p[t->points[2]].at[2] == 16;
	}
	assert (Mesh_ChosenTriangles (&mesh) == 2 && Mesh_Copy (&copy, &mesh));
	assert (Mesh_Extrude (&mesh, 4));
	assert (Mesh_PointCount (&mesh) == 12 && Mesh_TriangleCount (&mesh) == 20 && faces_out (&mesh) && Mesh_ChosenTriangles (&mesh) == 2);
	assert (Mesh_Bounds (&mesh, low, high) && high[2] == 20 && low[2] == 0 && Mesh_ChosenMiddle (&mesh, middle) && near (middle[2], 20));
	/* The copy made before is as it was. */
	assert (Mesh_PointCount (&copy) == 8 && Mesh_TriangleCount (&copy) == 12 && Mesh_ChosenTriangles (&copy) == 2);
	Mesh_ChooseNone (&copy);
	assert (!Mesh_Extrude (&copy, 4) && Mesh_TriangleCount (&copy) == 12);

	/* What is chosen moves, and nothing else; turned and made larger about a place. */
	const float up[3] = {0, 0, 2}, twice[3] = {2, 2, 1};
	Mesh_Move (&mesh, up);
	assert (Mesh_Bounds (&mesh, low, high) && high[2] == 22 && low[2] == 0);
	Mesh_Scale (&mesh, origin, twice);
	assert (Mesh_Bounds (&mesh, low, high) && high[0] == 16 && high[1] == 8 && high[2] == 22 && faces_out (&mesh));
	Mesh_Turn (&mesh, origin, 2, 90);
	assert (Mesh_ChosenMiddle (&mesh, middle) && Mesh_Bounds (&mesh, low, high) && near (high[0], 8) && near (high[1], 16) && near (low[1], -16));

	/* Chosen triangles turned over face inward; turned back they face outward. Deleted, they are gone, and the points only they used. */
	Mesh_Turn (&mesh, origin, 2, -90);
	Mesh_Scale (&mesh, origin, (const float[3]){0.5f, 0.5f, 1});
	assert (faces_out (&mesh));
	Mesh_Flip (&mesh);
	assert (!faces_out (&mesh));
	Mesh_Flip (&mesh);
	assert (faces_out (&mesh));
	Mesh_Delete (&mesh);
	assert (Mesh_TriangleCount (&mesh) == 18 && Mesh_PointCount (&mesh) == 12 && Mesh_ChosenTriangles (&mesh) == 0);
	/* With no triangle chosen, a chosen point goes, with every triangle that had it. */
	mesh.surfaces[0].points[0].chosen = true;
	Mesh_Delete (&mesh);
	assert (Mesh_PointCount (&mesh) == 11 && Mesh_TriangleCount (&mesh) < 18 && Mesh_ChosenPoints (&mesh) == 0);
	Mesh_Free (&mesh);

	/* Two boxes in one place are sixteen points; made one, they are eight, and no triangle is lost. */
	assert (Mesh_Copy (&mesh, &copy) && Mesh_AddBox (&mesh, 0, corner_low, corner_high) && Mesh_PointCount (&mesh) == 16);
	Mesh_ChooseAll (&mesh, false);
	assert (Mesh_ChosenPoints (&mesh) == 16 && Mesh_Weld (&mesh, 0.01f) == 8 && Mesh_PointCount (&mesh) == 8 && Mesh_TriangleCount (&mesh) == 24);
	assert (Mesh_Weld (&mesh, 0.01f) == 0);
	Mesh_Free (&mesh);
	Mesh_Free (&copy);

	/* A prism of eight sides: a point at each end, sixteen round it, and it faces outward. */
	const float base[3] = {0, 0, -5};
	assert (Mesh_New (&mesh) && Mesh_AddSurface (&mesh, "") == 0 && Mesh_AddCylinder (&mesh, 0, base, 6, 10, 8));
	assert (Mesh_PointCount (&mesh) == 18 && Mesh_TriangleCount (&mesh) == 32 && faces_out (&mesh) && !Mesh_AddCylinder (&mesh, 0, base, 6, 10, 2));
	/* The picture laid on from the side each triangle faces: across a wall, from one side of it to the other is its width over what the picture covers. */
	Mesh_ChooseAll (&mesh, true);
	Mesh_ProjectUV (&mesh, 10);
	float least = 1e9f, most = -1e9f;
	for (int k = 0; k < mesh.surfaces[0].triangle_count; ++k)
		for (int c = 0; c < 3; ++c)
		{
			least = fminf (least, mesh.surfaces[0].triangles[k].uv[c][1]);
			most = fmaxf (most, mesh.surfaces[0].triangles[k].uv[c][1]);
		}
	assert (most - least > 0.9f && most - least < 1.3f);
	Mesh_Free (&mesh);

	/* A point held by a joint that is somewhere else and turned: written, it is where the joint sees it; read, it is
	 * where it was; moved and written and read again, it is where it was moved to. */
	const char *jointed = "MD5Version 10\ncommandline \"\"\n\nnumJoints 2\nnumMeshes 1\n\njoints {\n"
						  "\t\"root\" -1 ( 0 0 0 ) ( 0 0 0 ) // the model's origin\n"
						  "\t\"arm\" 0 ( 1 2 3 ) ( 0 0 -0.70710678 )\n}\n\n"
						  "mesh {\n\tshader \"parts/arm\"\n\tnumverts 4\n"
						  "\tvert 0 ( 0 0 ) 0 1\n\tvert 1 ( 1 0 ) 1 1\n\tvert 2 ( 0 1 ) 2 2\n\tvert 3 ( 0.5 0.5 ) 2 2\n"
						  "\tnumtris 2\n\ttri 0 0 1 2\n\ttri 1 0 3 1\n"
						  "\tnumweights 4\n\tweight 0 1 1 ( 0 -4 0 )\n\tweight 1 0 1 ( 0 9 0 )\n\tweight 2 0 0.25 ( 0 0 8 )\n\tweight 3 1 0.75 ( 0 0 4 )\n}\n";
	assert (Mesh_ReadMD5 (&mesh, jointed, error, sizeof (error)));
	assert (mesh.joint_count == 2 && mesh.joints[1].parent == 0 && near (fabsf (mesh.joints[1].turn[3]), 0.70710678f));
	/* Vertices 2 and 3 are one place held one way, with two places on the picture: one point. */
	assert (mesh.surfaces[0].point_count == 3 && mesh.surfaces[0].triangle_count == 2);
	const mesh_point_t *point = &mesh.surfaces[0].points[0];
	assert (point->holds == 1 && point->joints[0] == 1 && near (point->at[0], 5) && near (point->at[1], 2) && near (point->at[2], 3));
	point = &mesh.surfaces[0].points[2];
	assert (point->holds == 2 && near (point->shares[0] + point->shares[1], 1) && near (point->at[0], 0.75f) && near (point->at[1], 1.5f) && near (point->at[2], 0.25f * 8 + 0.75f * 7));
	mesh.surfaces[0].points[0].chosen = true;
	const float along[3] = {1, 0, 0};
	Mesh_Move (&mesh, along);
	text = Mesh_WriteMD5 (&mesh, NULL);
	assert (text && strstr (text, "numverts 4\n") && strstr (text, "numweights 4\n") && strstr (text, "\"arm\" 0 ( 1 2 3 )"));
	assert (Mesh_ReadMD5 (&back, text, error, sizeof (error)) && back.surfaces[0].point_count == 3);
	assert (near (back.surfaces[0].points[0].at[0], 6) && near (back.surfaces[0].points[0].at[1], 2) && near (back.surfaces[0].points[0].at[2], 3));
	assert (near (back.surfaces[0].points[2].at[2], 0.25f * 8 + 0.75f * 7) && back.surfaces[0].points[2].holds == 2);
	anim = Mesh_WriteMD5Anim (&mesh, NULL);
	assert (anim && strstr (anim, "\"arm\" 0 0 0") && strstr (anim, "( 1 2 3 ) ( 0 0 -0.707106"));
	free (anim);
	free (text);
	Mesh_Free (&back);
	Mesh_Free (&mesh);

	/* Text that is not a model says so. */
	static const char *const wrong[] = {
		"", "MD5Version 9\n", "MD5Version 10\nnumJoints 1\nmesh {\n}\n", "MD5Version 10\nnumJoints 1\njoints {\n\t\"a\" -1 ( 0 0 0 ) ( 0 0\n",
		"MD5Version 10\nnumJoints 1\njoints {\n\t\"a\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\n\tnumverts 1\n\tvert 0 ( 0 0 ) 0 1\n\tnumtris 0\n\tnumweights 0\n}\n",
		"MD5Version 10\nnumJoints 1\njoints {\n\t\"a\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nmesh {\n\tnumweights 1\n\tweight 0 7 1 ( 0 0 0 )\n}\n",
		"MD5Version 10\nnumJoints 1\njoints {\n\t\"a\" -1 ( 0 0 0 ) ( 0 0 0 )\n}\nhats 3\n",
	};
	for (size_t i = 0; i < sizeof (wrong) / sizeof (wrong[0]); ++i)
	{
		error[0] = 0;
		assert (!Mesh_ReadMD5 (&mesh, wrong[i], error, sizeof (error)) && error[0] && mesh.joint_count == 0 && mesh.surface_count == 0);
	}

	/* More to begin with: a square of two triangles facing up, and a ball that faces outward. */
	assert (Mesh_New (&mesh) && Mesh_AddSurface (&mesh, "") == 0 && Mesh_AddPlane (&mesh, 0, origin, 16));
	assert (Mesh_PointCount (&mesh) == 4 && Mesh_TriangleCount (&mesh) == 2 && Mesh_PickTriangle (&mesh, above, down, NULL, NULL, &far_off) && near (far_off, 100));
	{
		const mesh_surface_t *s = &mesh.surfaces[0];
		const float			 *a = s->points[s->triangles[0].points[0]].at, *b = s->points[s->triangles[0].points[1]].at, *c = s->points[s->triangles[0].points[2]].at;
		assert ((c[0] - a[0]) * (b[1] - a[1]) - (c[1] - a[1]) * (b[0] - a[0]) > 0); /* it faces up */
	}
	/* Cut, a triangle is four, and so is the one beside it, which is chosen too: nine points, eight triangles. */
	assert (Mesh_Cut (&mesh) == 5 && Mesh_PointCount (&mesh) == 9 && Mesh_TriangleCount (&mesh) == 8 && Mesh_ChosenTriangles (&mesh) == 8);
	for (int k = 0; k < 8; ++k)
	{
		const mesh_surface_t *s = &mesh.surfaces[0];
		const float			 *a = s->points[s->triangles[k].points[0]].at, *b = s->points[s->triangles[k].points[1]].at, *c = s->points[s->triangles[k].points[2]].at;
		assert (near ((c[0] - a[0]) * (b[1] - a[1]) - (c[1] - a[1]) * (b[0] - a[0]), 64)); /* each faces up still, and is a quarter of what it was cut from */
	}
	/* With one triangle chosen, the triangles beside it are cut too where they share a side, and no gap is left:
	 * every side is shared by two triangles or is on the rim of the square. */
	Mesh_ChooseNone (&mesh);
	mesh.surfaces[0].triangles[0].chosen = true;
	const int before_cut = Mesh_TriangleCount (&mesh);
	assert (Mesh_Cut (&mesh) == 3 && Mesh_TriangleCount (&mesh) > before_cut + 3 && Mesh_ChosenTriangles (&mesh) == 4);
	{
		const mesh_surface_t *s = &mesh.surfaces[0];
		double				  area = 0;
		for (int k = 0; k < s->triangle_count; ++k)
		{
			const float *a = s->points[s->triangles[k].points[0]].at, *b = s->points[s->triangles[k].points[1]].at, *c = s->points[s->triangles[k].points[2]].at;
			const float	 twice = (c[0] - a[0]) * (b[1] - a[1]) - (c[1] - a[1]) * (b[0] - a[0]);
			assert (twice > 0);
			area += twice / 2;
			for (int e = 0; e < 3; ++e)
			{
				const int from = s->triangles[k].points[e], to = s->triangles[k].points[(e + 1) % 3];
				int		  other = 0;
				for (int j = 0; j < s->triangle_count; ++j)
					for (int d = 0; d < 3; ++d)
						other += s->triangles[j].points[d] == to && s->triangles[j].points[(d + 1) % 3] == from;
				const float *p = s->points[from].at, *q = s->points[to].at;
				const bool	 rim = (fabsf (p[0]) == 8 && p[0] == q[0]) || (fabsf (p[1]) == 8 && p[1] == q[1]);
				assert (other == (rim ? 0 : 1));
			}
		}
		assert (near ((float)area, 256));
	}
	/* With no triangle chosen, the one side whose ends are chosen is cut: the two triangles that share it become four,
	 * and the square is as large as it was. */
	{
		mesh_t one;
		assert (Mesh_New (&one) && Mesh_AddSurface (&one, "") == 0 && Mesh_AddPlane (&one, 0, origin, 16));
		Mesh_ChooseNone (&one);
		const mesh_triangle_t *t = &one.surfaces[0].triangles[0];
		/* The side the two triangles share is the one whose ends are in both. */
		int shared[2], found_ends = 0;
		for (int c = 0; c < 3; ++c)
			for (int d = 0; d < 3; ++d)
				if (t->points[c] == one.surfaces[0].triangles[1].points[d] && found_ends < 2) shared[found_ends++] = t->points[c];
		assert (found_ends == 2);
		one.surfaces[0].points[shared[0]].chosen = one.surfaces[0].points[shared[1]].chosen = true;
		assert (Mesh_Cut (&one) == 1 && Mesh_TriangleCount (&one) == 4 && Mesh_PointCount (&one) == 5);
		/* One end alone cuts nothing. */
		Mesh_ChooseNone (&one);
		one.surfaces[0].points[0].chosen = true;
		assert (Mesh_Cut (&one) == 0 && Mesh_TriangleCount (&one) == 4);
		Mesh_Free (&one);
	}

	/* What is chosen grows to all that is joined to it; a second square is not. */
	const float beside[3] = {100, 0, 0};
	const int	in_first = Mesh_TriangleCount (&mesh);
	assert (Mesh_AddPlane (&mesh, 0, beside, 16));
	Mesh_ChooseNone (&mesh);
	mesh.surfaces[0].triangles[0].chosen = true;
	Mesh_ChooseLinked (&mesh, true);
	assert (Mesh_ChosenTriangles (&mesh) == in_first);
	Mesh_ChooseLinked (&mesh, false);
	assert (Mesh_ChosenTriangles (&mesh) == 0 && Mesh_ChosenPoints (&mesh) == Mesh_PointCount (&mesh) - 4);
	Mesh_Free (&mesh);

	/* Smoothed, a box's corners come in toward one another: it is smaller, the same about its middle, and still faces out.
	 * A flat square's points are all on its rim, and stay. */
	{
		mesh_t box;
		const float lo[3] = {-8, -8, -8}, hi[3] = {8, 8, 8};
		assert (Mesh_New (&box) && Mesh_AddSurface (&box, "") == 0 && Mesh_AddBox (&box, 0, lo, hi));
		Mesh_ChooseAll (&box, false);
		Mesh_Smooth (&box, 0.5f, 2);
		float l[3], h[3];
		assert (Mesh_Bounds (&box, l, h) && h[0] < 8 && h[0] > 2 && near (l[0], -h[0]) && near (h[2], h[1]) && faces_out (&box));
		Mesh_Free (&box);
		assert (Mesh_New (&box) && Mesh_AddSurface (&box, "") == 0 && Mesh_AddPlane (&box, 0, origin, 16));
		Mesh_ChooseAll (&box, false);
		Mesh_Smooth (&box, 1, 3);
		assert (Mesh_Bounds (&box, l, h) && h[0] == 8 && l[1] == -8);
		Mesh_Free (&box);
	}

	/* A ball faces outward; half of it again on the other side is as many triangles more, facing outward, and where it was mirrored. */
	assert (Mesh_New (&mesh) && Mesh_AddSurface (&mesh, "") == 0 && Mesh_AddBall (&mesh, 0, origin, 10, 6, 8));
	assert (Mesh_PointCount (&mesh) == 2 + 5 * 8 && Mesh_TriangleCount (&mesh) == 16 + 4 * 16 && faces_out (&mesh) && !Mesh_AddBall (&mesh, 0, origin, 10, 1, 8));
	Mesh_Free (&mesh);
	const float left_low[3] = {-4, 2, 0}, left_high[3] = {4, 10, 8};
	assert (Mesh_New (&mesh) && Mesh_AddSurface (&mesh, "") == 0 && Mesh_AddBox (&mesh, 0, left_low, left_high));
	assert (Mesh_Mirror (&mesh, 1) == 12 && Mesh_TriangleCount (&mesh) == 24 && Mesh_PointCount (&mesh) == 16 && Mesh_ChosenTriangles (&mesh) == 12);
	assert (Mesh_Bounds (&mesh, low, high) && low[1] == -10 && high[1] == 10 && Mesh_ChosenMiddle (&mesh, middle) && near (middle[1], -6));
	/* Each box faces away from its own middle. */
	for (int half = 0; half < 2; ++half)
		for (int k = half * 12; k < half * 12 + 12; ++k)
		{
			const mesh_surface_t *s = &mesh.surfaces[0];
			const float			 *a = s->points[s->triangles[k].points[0]].at, *b = s->points[s->triangles[k].points[1]].at, *c = s->points[s->triangles[k].points[2]].at;
			const float			  u[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]}, v[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
			const float			  n[3] = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
			const float			  from[3] = {(a[0] + b[0] + c[0]) / 3, (a[1] + b[1] + c[1]) / 3 - (half ? -6.0f : 6.0f), (a[2] + b[2] + c[2]) / 3 - 4};
			assert (n[0] * from[0] + n[1] * from[1] + n[2] * from[2] > 0);
		}
	/* The same again in the same place is as many more, chosen, on points of their own. */
	assert (Mesh_Duplicate (&mesh) == 12 && Mesh_TriangleCount (&mesh) == 36 && Mesh_PointCount (&mesh) == 24 && Mesh_ChosenTriangles (&mesh) == 12);
	/* Chosen triangles that shared points with others come away on points of their own. */
	Mesh_ChooseNone (&mesh);
	mesh.surfaces[0].triangles[0].chosen = mesh.surfaces[0].triangles[1].chosen = true;
	const float lift[3] = {0, 0, 5};
	assert (Mesh_Detach (&mesh) == 4 && Mesh_PointCount (&mesh) == 28);
	Mesh_Move (&mesh, lift);
	assert (Mesh_Bounds (&mesh, low, high) && high[2] == 13 && Mesh_Detach (&mesh) == 0);
	/* Chosen points go to whole numbers of a grid; and all of them to one place. */
	Mesh_ChooseAll (&mesh, false);
	const float askew[3] = {0.3f, -0.2f, 0.4f};
	Mesh_Move (&mesh, askew);
	Mesh_Snap (&mesh, 1);
	assert (Mesh_Bounds (&mesh, low, high) && low[0] == -4 && high[1] == 10 && high[2] == 13 && low[2] == 0);
	Mesh_ChooseNone (&mesh);
	int at_top = 0;
	for (int k = 0; k < mesh.surfaces[0].point_count; ++k)
		at_top += mesh.surfaces[0].points[k].chosen = mesh.surfaces[0].points[k].at[2] == 13;
	/* (The square that came away is nothing once its corners are one: it goes, and its point with it.) */
	assert (at_top == 4 && Mesh_Collapse (&mesh) == 3 && Mesh_PointCount (&mesh) == 24 && Mesh_TriangleCount (&mesh) == 34);
	/* The top of a box brought to one point is a pyramid: three points fewer, and two triangles, which had no size left. */
	Mesh_Free (&mesh);
	assert (Mesh_New (&mesh) && Mesh_AddSurface (&mesh, "") == 0 && Mesh_AddBox (&mesh, 0, left_low, left_high));
	Mesh_ChooseNone (&mesh);
	for (int k = 0; k < mesh.surfaces[0].point_count; ++k)
		mesh.surfaces[0].points[k].chosen = mesh.surfaces[0].points[k].at[2] == 8;
	assert (Mesh_Collapse (&mesh) == 3 && Mesh_PointCount (&mesh) == 5 && Mesh_TriangleCount (&mesh) == 6 && faces_out (&mesh));
	Mesh_Free (&mesh);

	/* Three chosen points are made a triangle that faces the eye, whichever side the eye is; four, two triangles. */
	assert (Mesh_New (&mesh) && Mesh_AddSurface (&mesh, "") == 0);
	const float corners[4][3] = {{0, 0, 0}, {10, 0, 0}, {10, 10, 0}, {0, 10, 0}}, from_above[3] = {5, 5, 50}, from_below[3] = {5, 5, -50};
	for (int k = 0; k < 4; ++k)
		assert (Mesh_AddPoint (&mesh, 0, corners[k], 0) == k);
	assert (Mesh_Fill (&mesh, from_above) == 0);
	mesh.surfaces[0].points[0].chosen = mesh.surfaces[0].points[1].chosen = mesh.surfaces[0].points[2].chosen = true;
	assert (Mesh_Fill (&mesh, from_above) == 1 && Mesh_PickTriangle (&mesh, from_above, down, NULL, NULL, NULL));
	{
		const mesh_surface_t *s = &mesh.surfaces[0];
		const float			 *a = s->points[s->triangles[0].points[0]].at, *b = s->points[s->triangles[0].points[1]].at, *c = s->points[s->triangles[0].points[2]].at;
		assert ((c[0] - a[0]) * (b[1] - a[1]) - (c[1] - a[1]) * (b[0] - a[0]) > 0);
	}
	mesh.surfaces[0].triangle_count = 0;
	mesh.surfaces[0].points[3].chosen = true;
	assert (Mesh_Fill (&mesh, from_below) == 2);
	for (int k = 0; k < 2; ++k)
	{
		const mesh_surface_t *s = &mesh.surfaces[0];
		const float			 *a = s->points[s->triangles[k].points[0]].at, *b = s->points[s->triangles[k].points[1]].at, *c = s->points[s->triangles[k].points[2]].at;
		assert (near ((c[0] - a[0]) * (b[1] - a[1]) - (c[1] - a[1]) * (b[0] - a[0]), -100)); /* each half of the square, facing down */
	}
	/* The picture slid and made larger on what is chosen. */
	Mesh_ChooseAll (&mesh, true);
	const float u_before = mesh.surfaces[0].triangles[0].uv[0][0], slide[2] = {0.5f, 0}, larger[2] = {2, 2};
	Mesh_SlidePicture (&mesh, slide);
	assert (near (mesh.surfaces[0].triangles[0].uv[0][0], u_before + 0.5f));
	float u_low = 1e9f, u_high = -1e9f;
	Mesh_ScalePicture (&mesh, larger);
	for (int k = 0; k < 2; ++k)
		for (int c = 0; c < 3; ++c)
			u_low = fminf (u_low, mesh.surfaces[0].triangles[k].uv[c][0]), u_high = fmaxf (u_high, mesh.surfaces[0].triangles[k].uv[c][0]);
	assert (near (u_high - u_low, 2 * 10.0f / 64));
	/* With a point chosen and no triangle, only the corners at it move on the picture: two of them, one in each half. */
	Mesh_ChooseNone (&mesh);
	mesh.surfaces[0].points[0].chosen = true;
	float uv_before[2][3][2];
	memcpy (uv_before[0], mesh.surfaces[0].triangles[0].uv, sizeof (uv_before[0]));
	memcpy (uv_before[1], mesh.surfaces[0].triangles[1].uv, sizeof (uv_before[1]));
	const float nudge_uv[2] = {0.1f, -0.2f};
	Mesh_SlidePicture (&mesh, nudge_uv);
	int moved_corners = 0;
	for (int k = 0; k < 2; ++k)
		for (int c = 0; c < 3; ++c)
		{
			const bool at_point = mesh.surfaces[0].triangles[k].points[c] == 0, moved = !near (mesh.surfaces[0].triangles[k].uv[c][0], uv_before[k][c][0]);
			assert (moved == at_point && (!moved || near (mesh.surfaces[0].triangles[k].uv[c][1], uv_before[k][c][1] - 0.2f)));
			moved_corners += moved;
		}
	assert (moved_corners == 2);
	Mesh_Free (&mesh);

	/* Joints: chosen points are given to one, or to one for a share; and those a joint holds most are chosen by it. */
	assert (Mesh_ReadMD5 (&mesh, jointed, error, sizeof (error)));
	Mesh_ChooseAll (&mesh, false);
	Mesh_Hold (&mesh, 0);
	for (int k = 0; k < 3; ++k)
		assert (mesh.surfaces[0].points[k].holds == 1 && mesh.surfaces[0].points[k].joints[0] == 0 && mesh.surfaces[0].points[k].shares[0] == 1);
	Mesh_ChooseNone (&mesh);
	mesh.surfaces[0].points[1].chosen = true;
	Mesh_HoldShare (&mesh, 1, 0.75f);
	point = &mesh.surfaces[0].points[1];
	assert (point->holds == 2 && near (point->shares[0] + point->shares[1], 1) && near (point->shares[point->joints[0] == 1 ? 0 : 1], 0.75f));
	const float where[3] = {point->at[0], point->at[1], point->at[2]};
	Mesh_ChooseHeld (&mesh, 1, false);
	assert (Mesh_ChosenPoints (&mesh) == 1 && mesh.surfaces[0].points[1].chosen);
	Mesh_ChooseHeld (&mesh, 0, true);
	assert (Mesh_ChosenTriangles (&mesh) == 2);
	/* Held another way, it is where it was: written and read, it has not moved. */
	text = Mesh_WriteMD5 (&mesh, NULL);
	assert (text && Mesh_ReadMD5 (&back, text, error, sizeof (error)) && back.surfaces[0].points[1].holds == 2);
	for (int a = 0; a < 3; ++a)
		assert (near (back.surfaces[0].points[1].at[a], where[a]));
	free (text);
	Mesh_Free (&back);
	Mesh_Free (&mesh);
	/* A point on the left held by a joint of the left is, mirrored, on the right and held by the joint of the right. */
	assert (Mesh_ReadMD5 (&mesh, "MD5Version 10\nnumJoints 3\nnumMeshes 1\njoints {\n\t\"root\" -1 ( 0 0 0 ) ( 0 0 0 )\n\t\"arm_l\" 0 ( 0 5 0 ) ( 0 0 0 )\n\t\"arm_r\" 0 ( 0 -5 0 ) ( 0 0 0 )\n}\n"
							   "mesh {\n\tshader \"x\"\n\tnumverts 3\n\tvert 0 ( 0 0 ) 0 1\n\tvert 1 ( 1 0 ) 1 1\n\tvert 2 ( 0 1 ) 2 1\n\tnumtris 1\n\ttri 0 0 1 2\n"
							   "\tnumweights 3\n\tweight 0 1 1 ( 0 0 0 )\n\tweight 1 1 1 ( 2 1 0 )\n\tweight 2 1 1 ( 0 1 3 )\n}\n",
						error, sizeof (error)));
	Mesh_ChooseAll (&mesh, true);
	assert (Mesh_Mirror (&mesh, 1) == 1 && mesh.surfaces[0].point_count == 6);
	for (int k = 3; k < 6; ++k)
		assert (mesh.surfaces[0].points[k].joints[0] == 2 && mesh.surfaces[0].points[k].at[1] < 0);
	Mesh_Free (&mesh);

	/* Joints added, moved, renamed and taken away. A point keeps its place whatever its joints do; written and read
	 * back, it is where it was. */
	assert (Mesh_ReadMD5 (&mesh, jointed, error, sizeof (error)));
	{
		const float hand_at[3] = {1, 6, 3}, nudge[3] = {0, 0, 2};
		const int	hand = Mesh_AddJoint (&mesh, "hand", 1, hand_at), spare = Mesh_AddJoint (&mesh, NULL, 2, hand_at);
		assert (hand == 2 && spare == 3 && mesh.joint_count == 4 && mesh.joints[2].parent == 1 && !strcmp (mesh.joints[3].name, "joint_3"));
		assert (Mesh_AddJoint (&mesh, "hand", 0, hand_at) < 0 && Mesh_AddJoint (&mesh, "two words", 0, hand_at) < 0 && Mesh_AddJoint (&mesh, "x", 9, hand_at) < 0);
		assert (Mesh_FindJoint (&mesh, "hand") == 2 && Mesh_FindJoint (&mesh, "nobody") == -1);
		assert (Mesh_RenameJoint (&mesh, 3, "finger") && !Mesh_RenameJoint (&mesh, 3, "arm") && Mesh_RenameJoint (&mesh, 3, "finger") && !strcmp (mesh.joints[3].name, "finger"));
		/* Moved with what hangs from it, the arm takes the hand and the finger along; without, only itself. */
		assert (Mesh_MoveJoint (&mesh, 1, nudge, true) && near (mesh.joints[1].at[2], 5) && near (mesh.joints[2].at[2], 5) && near (mesh.joints[3].at[2], 5));
		assert (Mesh_MoveJoint (&mesh, 1, nudge, false) && near (mesh.joints[1].at[2], 7) && near (mesh.joints[2].at[2], 5) && !Mesh_MoveJoint (&mesh, 7, nudge, false));
		/* Points given to the finger; then the hand is taken away, and the finger hangs from the arm and is one number nearer. */
		Mesh_ChooseNone (&mesh);
		mesh.surfaces[0].points[1].chosen = true;
		Mesh_HoldShare (&mesh, 3, 0.5f);
		Mesh_ChooseNone (&mesh);
		mesh.surfaces[0].points[0].chosen = true;
		Mesh_Hold (&mesh, 2);
		float kept_at[3][3];
		for (int k = 0; k < 3; ++k)
			memcpy (kept_at[k], mesh.surfaces[0].points[k].at, sizeof (kept_at[k]));
		assert (!Mesh_RemoveJoint (&mesh, 0) && Mesh_RemoveJoint (&mesh, 2) && mesh.joint_count == 3 && !strcmp (mesh.joints[2].name, "finger") && mesh.joints[2].parent == 1);
		assert (mesh.surfaces[0].points[0].holds == 1 && mesh.surfaces[0].points[0].joints[0] == 1); /* what the hand held, the arm holds */
		point = &mesh.surfaces[0].points[1];
		assert (point->holds == 2 && (point->joints[0] == 2 || point->joints[1] == 2) && near (point->shares[0] + point->shares[1], 1));
		text = Mesh_WriteMD5 (&mesh, NULL);
		assert (text && Mesh_ReadMD5 (&back, text, error, sizeof (error)) && back.joint_count == 3 && back.joints[2].parent == 1);
		for (int k = 0; k < 3; ++k)
			for (int a = 0; a < 3; ++a)
				assert (near (back.surfaces[0].points[k].at[a], kept_at[k][a]));
		free (text);
		Mesh_Free (&back);
		/* Taken down to one, the last cannot go. */
		assert (Mesh_RemoveJoint (&mesh, 2) && Mesh_RemoveJoint (&mesh, 1) && mesh.joint_count == 1 && !Mesh_RemoveJoint (&mesh, 0));
		assert (mesh.surfaces[0].points[0].joints[0] == 0 && mesh.surfaces[0].points[1].holds == 1);
	}
	Mesh_Free (&mesh);

	/* An .obj: a cube of quads with places on its picture, as a program writes one, up Y. Read, it is the same cube up Z,
	 * twelve triangles that face outward, eight points; two materials make two surfaces. Written and read back it is the
	 * same again. */
	{
		const char *cube = "# a cube\nmtllib cube.mtl\no Cube\n"
						   "v 1 1 -1\nv 1 -1 -1\nv 1 1 1\nv 1 -1 1\nv -1 1 -1\nv -1 -1 -1\nv -1 1 1\nv -1 -1 1\n"
						   "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\nvn 0 1 0\n"
						   "usemtl Wood\ns off\n"
						   "f 1/1/1 5/2/1 7/3/1 3/4/1\nf 4/1 3/2 7/3 8/4\nf 8/1 7/2 5/3 6/4\n"
						   "usemtl Metal\n"
						   "f 6/1 2/2 4/3 8/4\nf 2/1 1/2 3/3 4/4\nf -3/1 -4/2 -8/3 -7/4\n";
		assert (Mesh_ReadOBJ (&mesh, cube, "models/cube", error, sizeof (error)));
		assert (mesh.surface_count == 2 && !strcmp (mesh.surfaces[0].shader, "models/cube_Wood") && !strcmp (mesh.surfaces[1].shader, "models/cube_Metal"));
		assert (Mesh_TriangleCount (&mesh) == 12 && faces_out (&mesh) && mesh.joint_count == 1);
		assert (Mesh_Bounds (&mesh, low, high) && low[0] == -1 && high[2] == 1 && low[1] == -1);
		/* The top of the cube (Y 1 in the file) is up here: the first face, made of the four points at Y 1. */
		const mesh_surface_t *s0 = &mesh.surfaces[0];
		for (int c = 0; c < 3; ++c)
			assert (s0->points[s0->triangles[0].points[c]].at[2] == 1);
		/* The picture is upside down to an .obj's: its place 0 0 is 0 1 here. */
		assert (near (s0->triangles[0].uv[0][1], 1) && near (s0->triangles[0].uv[0][0], 0));
		size_t obj_length = 0;
		text = Mesh_WriteOBJ (&mesh, &obj_length);
		assert (text && strlen (text) == obj_length && strstr (text, "usemtl cube_Wood") && count_of (text, "\nf ") == 12);
		assert (Mesh_ReadOBJ (&back, text, "models/cube", error, sizeof (error)) && Mesh_TriangleCount (&back) == 12 && faces_out (&back));
		float l[3], h[3];
		assert (Mesh_Bounds (&back, l, h) && l[0] == -1 && h[2] == 1);
		free (text);
		Mesh_Free (&back);
		Mesh_Free (&mesh);
		static const char *const not_obj[] = {"v 1 2\n", "v 0 0 0\nv 1 0 0\nf 1 2\n", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 9\n", "# nothing\n", "v 0 0 0\nvt 0 0\nf 1/4 1 1\n"};
		for (size_t i = 0; i < sizeof (not_obj) / sizeof (not_obj[0]); ++i)
			assert (!Mesh_ReadOBJ (&mesh, not_obj[i], "x", error, sizeof (error)) && error[0] && !mesh.joint_count);
	}

	/* A real part: read, written and read again it is the same number of points and triangles, in the same place. */
	if (argc > 1)
	{
		char *part = file_text (argv[1]);
		assert (part);
		if (!Mesh_ReadMD5 (&mesh, part, error, sizeof (error))) puts (error);
		assert (mesh.joint_count > 1 && mesh.surface_count > 0 && Mesh_TriangleCount (&mesh) > 50);
		text = Mesh_WriteMD5 (&mesh, NULL);
		assert (text && Mesh_ReadMD5 (&back, text, error, sizeof (error)));
		assert (back.joint_count == mesh.joint_count && back.surface_count == mesh.surface_count && Mesh_PointCount (&back) == Mesh_PointCount (&mesh) &&
				Mesh_TriangleCount (&back) == Mesh_TriangleCount (&mesh));
		float l[3], h[3];
		assert (Mesh_Bounds (&mesh, low, high) && Mesh_Bounds (&back, l, h));
		for (int a = 0; a < 3; ++a)
			assert (near (low[a], l[a]) && near (high[a], h[a]));
		/* And the joints are as the file had them: the same text for each. */
		const char *joints = strstr (part, "joints {"), *written_joints = strstr (text, "joints {");
		assert (joints && written_joints && count_of (text, "\" ") >= mesh.joint_count);
		/* Numbers are written in as few figures as read back the same: a joint at 7.6 is written 7.6, as the file had it. */
		const size_t joints_length = (size_t)(strchr (joints, '}') - joints);
		char		 as_read[4096], as_written[4096];
		size_t		 r = 0, w = 0;
		for (size_t k = 0; k < joints_length && r < sizeof (as_read) - 1; ++k)
			if (joints[k] != ' ' && joints[k] != '\t') as_read[r++] = joints[k];
		for (const char *k = written_joints; *k != '}' && w < sizeof (as_written) - 1; ++k)
			if (*k != ' ' && *k != '\t') as_written[w++] = *k;
		as_read[r] = as_written[w] = 0;
		if (strcmp (as_read, as_written)) fprintf (stderr, "read:\n%s\nwritten:\n%s\n", as_read, as_written);
		assert (!strcmp (as_read, as_written));
		printf ("%s: %d joints, %d surfaces, %d points, %d triangles\n", argv[1], mesh.joint_count, mesh.surface_count, Mesh_PointCount (&mesh), Mesh_TriangleCount (&mesh));
		free (text);
		free (part);
		Mesh_Free (&back);
		Mesh_Free (&mesh);
	}
	puts ("a model's shape: begun, read and written, pushed out, cut, filled, mirrored, moved, turned, welded, detached, deleted, held by joints, and found by a line");
	return 0;
}
