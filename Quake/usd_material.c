/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "usd_material.h"
#include "usd.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool has_prefix (const char *s, const char *prefix)
{
	return !strncmp (s, prefix, strlen (prefix));
}

static bool same_ignoring_case (const char *a, const char *b, size_t length)
{
	for (size_t i = 0; i < length; ++i)
		if (tolower ((unsigned char)a[i]) != tolower ((unsigned char)b[i])) return false;
	return true;
}

bool UsdMaterial_IsFile (const char *path)
{
	static const char *const extensions[] = {".usda", ".usdc", ".usd"};
	const size_t length = path ? strlen (path) : 0;
	for (size_t i = 0; i < sizeof (extensions) / sizeof (extensions[0]); ++i)
	{
		const size_t n = strlen (extensions[i]);
		if (length > n && same_ignoring_case (path + length - n, extensions[i], n)) return true;
	}
	return false;
}

/* ------------------------------------------------------------------------ */

/* Where a connection's value comes from: a shader's output, or a constant
 * held by a node graph's or material's port on the way. */
typedef struct
{
	const usd_prim_t	 *shader;
	const char			 *output;
	const usd_property_t *constant;
} source_t;

/* Follow a connection target, "/Material/Graph.outputs:out", through node
 * graph and material ports to the shader output or constant behind it. */
static bool follow (const usd_stage_t *stage, const char *target, source_t *source, int depth)
{
	if (!target || depth > 32) return false;
	const char *slash = strrchr (target, '/');
	const char *dot = strchr (slash ? slash : target, '.');
	if (!dot) return false;
	char *path = malloc ((size_t)(dot - target) + 1);
	if (!path) return false;
	memcpy (path, target, (size_t)(dot - target));
	path[dot - target] = 0;
	const char *name = dot + 1;
	const usd_prim_t *prim = USD_FindPrim (stage, path);
	bool found = false;
	if (prim && !strcmp (prim->type, "Shader"))
	{
		source->shader = prim;
		source->output = has_prefix (name, "outputs:") ? name + 8 : name;
		found = true;
	}
	else if (prim)
	{
		const usd_property_t *port = USD_FindProperty (stage, path, name);
		if (port && port->target) found = follow (stage, port->target, source, depth + 1);
		else if (port && port->value)
		{
			source->constant = port;
			found = true;
		}
	}
	free (path);
	return found;
}

/* The MaterialX node type a shader's info:id stands for; "" for one this
 * reader does not know, which stops a map passing through it. */
static const char *node_type (const char *id)
{
	static const char *const types[] = {"open_pbr_surface", "standard_surface", "tiledimage", "image", "normalmap",
		"convert", "extract", "separate2", "separate3", "separate4", "dot", "displacement"};
	if (!id) return "";
	if (!strcmp (id, "UsdPreviewSurface")) return "open_pbr_surface";
	if (!strcmp (id, "UsdUVTexture")) return "image";
	if (!has_prefix (id, "ND_")) return "";
	for (size_t i = 0; i < sizeof (types) / sizeof (types[0]); ++i)
	{
		const size_t n = strlen (types[i]);
		if (!strncmp (id + 3, types[i], n) && (id[3 + n] == '_' || !id[3 + n])) return types[i];
	}
	return "";
}

static const char *shader_id (const usd_stage_t *stage, const usd_prim_t *prim)
{
	const usd_property_t *id = USD_FindProperty (stage, prim->path, "info:id");
	return id && id->value ? id->value : NULL;
}

/* UsdPreviewSurface's inputs under OpenPBR's names; NULL for one not used. */
static const char *preview_name (const char *name, bool specular_workflow)
{
	static const char *const names[][2] = {
		{"diffuseColor", "base_color"},
		{"emissiveColor", "emission_color"},
		{"roughness", "specular_roughness"},
		{"clearcoat", "coat_weight"},
		{"clearcoatRoughness", "coat_roughness"},
		{"opacity", "geometry_opacity"},
		{"ior", "specular_ior"},
		{"normal", "geometry_normal"},
		{"displacement", "displacement"},
		{"occlusion", "occlusion"},
	};
	if (!strcmp (name, "metallic")) return specular_workflow ? NULL : "base_metalness";
	if (!strcmp (name, "specularColor")) return specular_workflow ? "specular_color" : NULL;
	for (size_t i = 0; i < sizeof (names) / sizeof (names[0]); ++i)
		if (!strcmp (name, names[i][0])) return names[i][1];
	return NULL;
}

typedef struct
{
	const usd_stage_t *stage;
	materialx_graph_t *graph;
	bool			   failed;
} build_t;

static void add_input (build_t *b, const char *node, const char *name, const char *value, const char *nodename, const char *output)
{
	if (!b->failed && !MaterialX_GraphInput (b->graph, node, name, value, nodename, output)) b->failed = true;
}

/* UsdPreviewSurface's emissiveColor is the light itself; OpenPBR splits it
 * into a colour and a luminance, as Blender writes colour and strength. */
static void add_preview_emission (build_t *b, const char *node, const char *value)
{
	float c[3] = {0, 0, 0};
	const int read = sscanf (value, "%f , %f , %f", &c[0], &c[1], &c[2]);
	if (read == 1) c[1] = c[2] = c[0];
	else if (read != 3) return;
	float largest = c[0] > c[1] ? c[0] : c[1];
	if (c[2] > largest) largest = c[2];
	if (!(largest > 0)) return;
	char colour[96], luminance[32];
	snprintf (colour, sizeof (colour), "%g, %g, %g", c[0] / largest, c[1] / largest, c[2] / largest);
	snprintf (luminance, sizeof (luminance), "%g", largest);
	add_input (b, node, "emission_color", colour, NULL, NULL);
	add_input (b, node, "emission_luminance", luminance, NULL, NULL);
}

/* UsdPreviewSurface's own defaults where they differ from OpenPBR's, for
 * inputs a file leaves out. */
static void add_preview_defaults (build_t *b, const usd_prim_t *prim)
{
	static const char *const defaults[][3] = {
		{"diffuseColor", "base_color", "0.18, 0.18, 0.18"},
		{"roughness", "specular_roughness", "0.5"},
		{"ior", "specular_ior", "1.5"},
		{"clearcoatRoughness", "coat_roughness", "0.01"},
	};
	for (size_t i = 0; i < sizeof (defaults) / sizeof (defaults[0]); ++i)
	{
		char name[64];
		snprintf (name, sizeof (name), "inputs:%s", defaults[i][0]);
		if (!USD_FindProperty (b->stage, prim->path, name)) add_input (b, prim->path, defaults[i][1], defaults[i][2], NULL, NULL);
	}
}

/* Add a shader and every shader its inputs come from. */
static void add_shader (build_t *b, const usd_prim_t *prim, int depth)
{
	if (b->failed || depth > 64 || MaterialX_GraphHas (b->graph, prim->path)) return;
	const char *id = shader_id (b->stage, prim);
	const bool preview = id && !strcmp (id, "UsdPreviewSurface");
	if (!MaterialX_GraphNode (b->graph, prim->path, node_type (id))) { b->failed = true; return; }
	bool specular_workflow = false;
	if (preview)
	{
		const usd_property_t *workflow = USD_FindProperty (b->stage, prim->path, "inputs:useSpecularWorkflow");
		specular_workflow = workflow && workflow->value && atoi (workflow->value) != 0;
		add_preview_defaults (b, prim);
	}
	for (int pass = 0; pass < 2 && !b->failed; ++pass)
		for (size_t i = 0; i < b->stage->property_count && !b->failed; ++i)
		{
			const usd_property_t *p = &b->stage->properties[i];
			if (strcmp (p->prim, prim->path) || !has_prefix (p->name, "inputs:")) continue;
			const char *name = p->name + 7;
			if (preview && !(name = preview_name (name, specular_workflow))) continue;
			source_t source = {0};
			if (p->target && !follow (b->stage, p->target, &source, 0)) continue;
			if (pass == 1)
			{
				/* Once the node is whole: the shaders it reads from. */
				if (source.shader) add_shader (b, source.shader, depth + 1);
				continue;
			}
			const char *value = source.constant ? source.constant->value : p->target ? NULL : p->value;
			if (source.shader) add_input (b, prim->path, name, NULL, source.shader->path, source.output);
			else if (value && preview && !strcmp (name, "emission_color")) add_preview_emission (b, prim->path, value);
			else if (value) add_input (b, prim->path, name, value, NULL, NULL);
		}
}

/* The shader behind one of a material's outputs. */
static const usd_prim_t *material_output (const usd_stage_t *stage, const usd_prim_t *material, const char *name, const char **output)
{
	const usd_property_t *port = USD_FindProperty (stage, material->path, name);
	source_t source = {0};
	if (!port || !port->target || !follow (stage, port->target, &source, 0) || !source.shader) return NULL;
	if (output) *output = source.output;
	return source.shader;
}

static bool readable_surface (const usd_stage_t *stage, const usd_prim_t *shader)
{
	const char *type = shader ? node_type (shader_id (stage, shader)) : "";
	return !strcmp (type, "open_pbr_surface") || !strcmp (type, "standard_surface");
}

/* The MaterialX surface when it can be read, else the preview one. */
static const usd_prim_t *material_surface (const usd_stage_t *stage, const usd_prim_t *material)
{
	const usd_prim_t *surface = material_output (stage, material, "outputs:mtlx:surface", NULL);
	if (readable_surface (stage, surface)) return surface;
	surface = material_output (stage, material, "outputs:surface", NULL);
	return readable_surface (stage, surface) ? surface : NULL;
}

static const char *leaf (const char *path)
{
	const char *slash = strrchr (path, '/');
	return slash ? slash + 1 : path;
}

static const usd_prim_t *pick_material (const usd_stage_t *stage, const char *source_path)
{
	char root[512];
	snprintf (root, sizeof (root), "/%s", stage->default_prim);
	const usd_prim_t *named = NULL, *under_root = NULL, *first = NULL;
	/* The file's name without its folder or a USD extension. */
	const char *stem = leaf (source_path ? source_path : "");
	size_t stem_length = strlen (stem);
	const char *dot = strrchr (stem, '.');
	if (dot && UsdMaterial_IsFile (stem)) stem_length = (size_t)(dot - stem);
	for (size_t i = 0; i < stage->prim_count; ++i)
	{
		const usd_prim_t *prim = &stage->prims[i];
		if (strcmp (prim->type, "Material") || !material_surface (stage, prim)) continue;
		if (stage->default_prim[0] && !strcmp (prim->path, root)) return prim;
		const char *name = leaf (prim->path);
		if (!named && strlen (name) == stem_length && same_ignoring_case (name, stem, stem_length)) named = prim;
		const size_t root_length = strlen (root);
		if (!under_root && stage->default_prim[0] && !strncmp (prim->path, root, root_length) && prim->path[root_length] == '/') under_root = prim;
		if (!first) first = prim;
	}
	return named ? named : under_root ? under_root : first;
}

static void set_error (char *error, size_t error_size, const char *text)
{
	if (error && error_size) snprintf (error, error_size, "%s", text);
}

bool UsdMaterial_Parse (const void *data, size_t length, const char *source_path,
	openpbr_params_t *params, materialx_maps_t *maps, char *error, size_t error_size)
{
	if (!params || !maps) return false;
	usd_stage_t stage;
	if (!USD_Read (data, length, &stage, error, error_size)) return false;
	bool ok = false;
	const usd_prim_t *material = pick_material (&stage, source_path);
	build_t b = {&stage, MaterialX_GraphCreate (true), false};
	if (!material) set_error (error, error_size, "no material with a UsdPreviewSurface, OpenPBR or Standard Surface shader");
	else if (!b.graph) set_error (error, error_size, "out of memory");
	else
	{
		const usd_prim_t *surface = material_surface (&stage, material);
		add_shader (&b, surface, 0);
		/* MaterialX displacement hangs off the material, not the surface. */
		const usd_prim_t *displacement = material_output (&stage, material, "outputs:mtlx:displacement", NULL);
		if (!displacement) displacement = material_output (&stage, material, "outputs:displacement", NULL);
		if (displacement) add_shader (&b, displacement, 0);
		if (b.failed) set_error (error, error_size, "out of memory");
		else if (!(ok = MaterialX_GraphApply (b.graph, surface->path, source_path, params, maps)))
			set_error (error, error_size, "the surface shader could not be read");
	}
	MaterialX_GraphFree (b.graph);
	USD_Free (&stage);
	return ok;
}
