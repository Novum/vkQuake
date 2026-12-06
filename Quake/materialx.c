/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "materialx.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct
{
	char *name, *type, *value, *nodename, *output, *nodegraph, *colorspace;
} mtlx_input_t;

typedef struct
{
	char		 *name, *type, *nodename, *output, *nodegraph;
	mtlx_input_t *inputs;
	size_t		  count, capacity;
} mtlx_node_t;

typedef struct
{
	mtlx_node_t *nodes;
	size_t		 count, capacity;
	char		 fileprefix[OPENPBR_PATH_LENGTH];
} mtlx_doc_t;

static char *copy_range (const char *s, size_t n)
{
	char *out = malloc (n + 1);
	if (!out) return NULL;
	memcpy (out, s, n); out[n] = 0;
	return out;
}

static void input_free (mtlx_input_t *input)
{
	free (input->name); free (input->type); free (input->value); free (input->nodename);
	free (input->output); free (input->nodegraph); free (input->colorspace);
	memset (input, 0, sizeof (*input));
}

static void node_free (mtlx_node_t *node)
{
	for (size_t i = 0; i < node->count; ++i) input_free (&node->inputs[i]);
	free (node->inputs); free (node->name); free (node->type);
	free (node->nodename); free (node->output); free (node->nodegraph);
	memset (node, 0, sizeof (*node));
}

static void doc_free (mtlx_doc_t *doc)
{
	for (size_t i = 0; i < doc->count; ++i) node_free (&doc->nodes[i]);
	free (doc->nodes); memset (doc, 0, sizeof (*doc));
}

static mtlx_node_t *doc_add_node (mtlx_doc_t *doc, const char *name, size_t name_length)
{
	if (doc->count == doc->capacity)
	{
		size_t capacity = doc->capacity ? doc->capacity * 2 : 32;
		mtlx_node_t *nodes = realloc (doc->nodes, capacity * sizeof (*nodes));
		if (!nodes) return NULL;
		doc->nodes = nodes; doc->capacity = capacity;
	}
	mtlx_node_t *node = &doc->nodes[doc->count++];
	memset (node, 0, sizeof (*node));
	node->name = copy_range (name, name_length);
	return node;
}

static bool node_add_input (mtlx_node_t *node, const mtlx_input_t *input)
{
	if (node->count == node->capacity)
	{
		size_t capacity = node->capacity ? node->capacity * 2 : 8;
		mtlx_input_t *inputs = realloc (node->inputs, capacity * sizeof (*inputs));
		if (!inputs) return false;
		node->inputs = inputs; node->capacity = capacity;
	}
	node->inputs[node->count++] = *input;
	return true;
}

/* The value of a quoted attribute in a start tag, from malloc. */
static char *attribute (const char *tag, size_t length, const char *wanted)
{
	const size_t wanted_length = strlen (wanted);
	for (size_t i = 0; i + wanted_length < length; ++i)
	{
		if (i && !isspace ((unsigned char)tag[i - 1])) continue;
		if (strncmp (tag + i, wanted, wanted_length)) continue;
		size_t at = i + wanted_length;
		while (at < length && isspace ((unsigned char)tag[at])) ++at;
		if (at >= length || tag[at] != '=') continue;
		++at;
		while (at < length && isspace ((unsigned char)tag[at])) ++at;
		if (at >= length || (tag[at] != '"' && tag[at] != '\'')) continue;
		const char quote = tag[at++];
		const size_t start = at;
		while (at < length && tag[at] != quote) ++at;
		if (at >= length) return NULL;
		return copy_range (tag + start, at - start);
	}
	return NULL;
}

/* The tag name, without its leading slash. */
static void tag_name (const char *tag, size_t length, size_t *start, size_t *end)
{
	size_t at = 0;
	while (at < length && isspace ((unsigned char)tag[at])) ++at;
	*start = at;
	while (at < length && !isspace ((unsigned char)tag[at]) && tag[at] != '/') ++at;
	*end = at;
}

/* Copy a path, dropping "./" and repeated slashes. */
static bool clean_path (const char *input, char *out, size_t size)
{
	size_t used = 0;
	for (size_t i = 0; input[i]; )
	{
		if (input[i] == '/' && used && out[used - 1] == '/') { ++i; continue; }
		if (input[i] == '.' && input[i + 1] == '/') { i += 2; continue; }
		if (used + 1 >= size) return false;
		out[used++] = input[i++] == '\\' ? '/' : input[i - 1];
	}
	if (used && out[used - 1] == '/') --used;
	out[used] = 0;
	return used > 0;
}

static const char *extension (const char *path)
{
	const char *dot = strrchr (path, '.');
	if (!dot || strchr (dot, '/')) return NULL;
	return dot;
}

static bool known_root (const char *path)
{
	static const char *const roots[] = {"textures/", "progs/", "gfx/", "sound/", "maps/", "env/", "sprites/"};
	for (size_t i = 0; i < sizeof (roots) / sizeof (roots[0]); ++i)
		if (!strncmp (path, roots[i], strlen (roots[i]))) return true;
	return false;
}

/* Resolve a MaterialX file value to a game path without an image extension. */
static bool resolve_file (const mtlx_doc_t *doc, const char *source_path, const char *value, char *out, size_t size)
{
	if (!value || !*value) return false;
	char joined[OPENPBR_PATH_LENGTH * 2];
	if (doc->fileprefix[0])
	{
		const int written = snprintf (joined, sizeof (joined), "%s%s", doc->fileprefix, value);
		if (written < 0 || written >= (int)sizeof (joined)) return false;
	}
	else
	{
		if (strlen (value) >= sizeof (joined)) return false;
		strcpy (joined, value);
	}
	char cleaned[OPENPBR_PATH_LENGTH * 2];
	if (!clean_path (joined, cleaned, sizeof (cleaned))) return false;
	if (cleaned[0] != '/' && !(isalpha ((unsigned char)cleaned[0]) && cleaned[1] == ':') && !known_root (cleaned))
	{
		const char *slash = strrchr (source_path, '/');
		const size_t folder = slash ? (size_t)(slash - source_path) : 0;
		if (folder)
		{
			char with_folder[OPENPBR_PATH_LENGTH * 2];
			const int written = snprintf (with_folder, sizeof (with_folder), "%.*s/%s", (int)folder, source_path, cleaned);
			if (written < 0 || written >= (int)sizeof (with_folder)) return false;
			strcpy (cleaned, with_folder);
		}
	}
	const char *dot = extension (cleaned);
	if (dot)
	{
		char suffix[8]; size_t n = 0;
		for (const char *p = dot + 1; *p && n + 1 < sizeof (suffix); ++p) suffix[n++] = (char)tolower ((unsigned char)*p);
		suffix[n] = 0;
		if (!strcmp (suffix, "png") || !strcmp (suffix, "tga") || !strcmp (suffix, "jpg") || !strcmp (suffix, "jpeg") ||
			!strcmp (suffix, "exr") || !strcmp (suffix, "hdr")) cleaned[dot - cleaned] = 0;
	}
	if (strlen (cleaned) >= size) return false;
	strcpy (out, cleaned);
	return true;
}

static mtlx_node_t *find_node (mtlx_doc_t *doc, const char *name)
{
	if (!name) return NULL;
	for (size_t i = doc->count; i-- > 0; )
		if (doc->nodes[i].name && !strcmp (doc->nodes[i].name, name)) return &doc->nodes[i];
	return NULL;
}

static mtlx_input_t *find_input (mtlx_node_t *node, const char *name)
{
	if (!node || !name) return NULL;
	for (size_t i = 0; i < node->count; ++i)
		if (node->inputs[i].name && !strcmp (node->inputs[i].name, name)) return &node->inputs[i];
	return NULL;
}

static bool resolve_reference (mtlx_doc_t *doc, const char *source_path, const char *nodename,
	const char *nodegraph, const char *output, char *out, size_t size, int depth)
{
	if (depth > 16) return false;
	if (nodename)
	{
		mtlx_node_t *node = find_node (doc, nodename);
		if (node)
		{
			if (node->type && (!strcmp (node->type, "tiledimage") || !strcmp (node->type, "image")))
			{
				mtlx_input_t *file = find_input (node, "file");
				if (file && file->value) return resolve_file (doc, source_path, file->value, out, size);
			}
			if (node->type && !strcmp (node->type, "normalmap"))
			{
				mtlx_input_t *in = find_input (node, "in");
				if (in) return resolve_reference (doc, source_path, in->nodename, in->nodegraph, in->output, out, size, depth + 1);
			}
			if (node->nodename)
				return resolve_reference (doc, source_path, node->nodename, node->nodegraph, node->output, out, size, depth + 1);
		}
	}
	if (nodegraph && output)
	{
		mtlx_node_t *node = find_node (doc, output);
		if (node && node->nodename)
			return resolve_reference (doc, source_path, node->nodename, node->nodegraph, node->output, out, size, depth + 1);
	}
	return false;
}

static bool input_image (mtlx_doc_t *doc, const char *source_path, mtlx_input_t *input, char *out, size_t size)
{
	if (!input) return false;
	return resolve_reference (doc, source_path, input->nodename, input->nodegraph, input->output, out, size, 0);
}

static bool set_constant (openpbr_params_t *params, const char *name, const char *value)
{
	return value && *value && OpenPBR_SetParam (params, name, value);
}

static const char *standard_name (const char *input)
{
	if (!strcmp (input, "base")) return "base_weight";
	if (!strcmp (input, "base_color")) return "base_color";
	if (!strcmp (input, "normal") || !strcmp (input, "geometry_normal")) return "geometry_normal";
	if (!strcmp (input, "diffuse_roughness")) return "base_diffuse_roughness";
	if (!strcmp (input, "metalness")) return "base_metalness";
	if (!strcmp (input, "specular")) return "specular_weight";
	if (!strcmp (input, "specular_color")) return "specular_color";
	if (!strcmp (input, "specular_roughness")) return "specular_roughness";
	if (!strcmp (input, "specular_IOR")) return "specular_ior";
	if (!strcmp (input, "specular_anisotropy")) return "specular_roughness_anisotropy";
	if (!strcmp (input, "transmission")) return "transmission_weight";
	if (!strcmp (input, "transmission_color")) return "transmission_color";
	if (!strcmp (input, "transmission_depth")) return "transmission_depth";
	if (!strcmp (input, "transmission_scatter")) return "transmission_scatter";
	if (!strcmp (input, "transmission_scatter_anisotropy")) return "transmission_scatter_anisotropy";
	if (!strcmp (input, "transmission_dispersion_abbe_number")) return "transmission_dispersion_abbe_number";
	if (!strcmp (input, "subsurface")) return "subsurface_weight";
	if (!strcmp (input, "subsurface_color")) return "subsurface_color";
	if (!strcmp (input, "subsurface_radius")) return "subsurface_radius";
	if (!strcmp (input, "subsurface_scale")) return "subsurface_radius_scale";
	if (!strcmp (input, "subsurface_anisotropy")) return "subsurface_scatter_anisotropy";
	if (!strcmp (input, "sheen")) return "fuzz_weight";
	if (!strcmp (input, "sheen_color")) return "fuzz_color";
	if (!strcmp (input, "sheen_roughness")) return "fuzz_roughness";
	if (!strcmp (input, "coat")) return "coat_weight";
	if (!strcmp (input, "coat_color")) return "coat_color";
	if (!strcmp (input, "coat_roughness")) return "coat_roughness";
	if (!strcmp (input, "coat_anisotropy")) return "coat_roughness_anisotropy";
	if (!strcmp (input, "coat_IOR")) return "coat_ior";
	if (!strcmp (input, "coat_affect_color")) return "coat_darkening";
	if (!strcmp (input, "thin_film_thickness")) return "thin_film_thickness";
	if (!strcmp (input, "thin_film_IOR")) return "thin_film_ior";
	if (!strcmp (input, "emission")) return "emission_luminance";
	if (!strcmp (input, "emission_color")) return "emission_color";
	if (!strcmp (input, "opacity")) return "geometry_opacity";
	return NULL;
}

static void apply_surface (mtlx_doc_t *doc, const char *source_path, mtlx_node_t *surface, openpbr_params_t *params, materialx_maps_t *maps)
{
	const bool standard = surface->type && !strcmp (surface->type, "standard_surface");
	for (size_t i = 0; i < surface->count; ++i)
	{
		mtlx_input_t *input = &surface->inputs[i];
		if (!input->name) continue;
		const char *name = standard ? standard_name (input->name) : input->name;
		if (!name) continue;
		const bool mapped = input->nodename || input->nodegraph || input->output;
		char image[OPENPBR_PATH_LENGTH];
		if (mapped)
		{
			bool resolved = input_image (doc, source_path, input, image, sizeof (image));
			if (resolved)
			{
				if (!strcmp (input->name, "base_color") || (!standard && !strcmp (name, "base_color")))
				{ strcpy (maps->base_color, image); continue; }
				if (!strcmp (input->name, "normal") || !strcmp (input->name, "geometry_normal"))
				{ strcpy (maps->normal, image); continue; }
				if (!strcmp (input->name, "specular_roughness"))
				{ strcpy (maps->roughness, image); set_constant (params, "specular_roughness", "1"); continue; }
				if (!strcmp (input->name, "metalness") || !strcmp (input->name, "base_metalness"))
				{ strcpy (maps->metalness, image); set_constant (params, "base_metalness", "1"); continue; }
				if (!strcmp (input->name, "emission_color"))
				{ strcpy (maps->emission, image); set_constant (params, "emission_luminance", "0"); continue; }
				if (!strcmp (input->name, "opacity"))
				{ strcpy (maps->opacity, image); continue; }
				if (!strcmp (input->name, "displacement"))
				{ strcpy (maps->displacement, image); continue; }
				if (!strcmp (input->name, "coat_roughness"))
				{ set_constant (params, "coat_roughness", "0.3"); continue; }
			}
			/* A map this renderer cannot sample: keep its constant fallback. */
			continue;
		}
		if (!set_constant (params, name, input->value)) continue;
		/* Standard Surface's emission map covers the colour; without a map the
		 * constant is a plain emission. */
		if (!strcmp (input->name, "emission")) { /* already set */ }
		if (!strcmp (input->name, "thin_film_thickness"))
		{
			float thickness = 0; if (input->value) sscanf (input->value, "%f", &thickness);
			if (thickness > 0) set_constant (params, "thin_film_weight", "1");
		}
	}
}

bool MaterialX_Parse (const char *text, size_t length, const char *source_path,
	openpbr_params_t *params, materialx_maps_t *maps,
	void (*warn) (int line, const char *text, void *user), void *user)
{
	(void)warn; (void)user;
	if (!text || !params || !maps) return false;
	mtlx_doc_t doc = {0};
	size_t *stack = NULL, stack_count = 0, stack_capacity = 0;
	size_t surface_index = SIZE_MAX;
	int line = 1;
	size_t at = 0;
	while (at < length)
	{
		if (text[at] != '<') { if (text[at] == '\n') ++line; ++at; continue; }
		if (!strncmp (text + at, "<!--", 4))
		{
			const char *end = strstr (text + at + 4, "-->");
			if (!end) break;
			while (text + at < end) { if (text[at] == '\n') ++line; ++at; }
			at += 3; continue;
		}
		if (!strncmp (text + at, "<?", 2) || !strncmp (text + at, "<!", 2))
		{
			const char *end = strchr (text + at + 2, '>');
			if (!end) break;
			while (text + at <= end) { if (text[at] == '\n') ++line; ++at; }
			continue;
		}
		const size_t tag_start = ++at;
		bool quoted = false; char quote = 0;
		while (at < length)
		{
			if (quoted) { if (text[at] == quote) quoted = false; }
			else if (text[at] == '"' || text[at] == '\'') { quoted = true; quote = text[at]; }
			else if (text[at] == '>') break;
			if (text[at] == '\n') ++line;
			++at;
		}
		if (at >= length) break;
		const size_t tag_end = at++;
		const bool closing = tag_start < tag_end && text[tag_start] == '/';
		size_t self_at = tag_end;
		while (self_at > tag_start && isspace ((unsigned char)text[self_at - 1])) --self_at;
		const bool self = self_at > tag_start && text[self_at - 1] == '/';
		size_t name_start, name_end;
		tag_name (text + tag_start, tag_end - tag_start, &name_start, &name_end);
		if (closing)
		{
			if (stack_count) --stack_count;
			continue;
		}
		const char *tag = text + tag_start;
		const size_t tag_length = tag_end - tag_start;
		char *name = copy_range (tag + name_start, name_end - name_start);
		if (!name) break;
		if (!strcmp (name, "input"))
		{
			if (stack_count)
			{
				mtlx_node_t *node = &doc.nodes[stack[stack_count - 1]];
				mtlx_input_t input = {0};
				input.name = attribute (tag, tag_length, "name");
				input.type = attribute (tag, tag_length, "type");
				input.value = attribute (tag, tag_length, "value");
				input.nodename = attribute (tag, tag_length, "nodename");
				input.output = attribute (tag, tag_length, "output");
				input.nodegraph = attribute (tag, tag_length, "nodegraph");
				input.colorspace = attribute (tag, tag_length, "colorspace");
				if (!node_add_input (node, &input)) { input_free (&input); free (name); break; }
			}
			free (name);
			if (!self) { /* an input with children is not used */ }
			continue;
		}
		char *node_name = attribute (tag, tag_length, "name");
		mtlx_node_t *node = doc_add_node (&doc, node_name ? node_name : name, strlen (node_name ? node_name : name));
		if (!node) { free (node_name); free (name); break; }
		node->type = copy_range (name, strlen (name));
		node->nodename = attribute (tag, tag_length, "nodename");
		node->output = attribute (tag, tag_length, "output");
		node->nodegraph = attribute (tag, tag_length, "nodegraph");
		if (!strcmp (name, "materialx"))
		{
			char *prefix = attribute (tag, tag_length, "fileprefix");
			if (prefix) { strncpy (doc.fileprefix, prefix, sizeof (doc.fileprefix) - 1); free (prefix); }
		}
		if (!strcmp (name, "standard_surface") || !strcmp (name, "open_pbr_surface")) surface_index = doc.count - 1;
		free (node_name);
		free (name);
		if (!self)
		{
			if (stack_count == stack_capacity)
			{
				size_t capacity = stack_capacity ? stack_capacity * 2 : 16;
				size_t *grown = realloc (stack, capacity * sizeof (*stack));
				if (!grown) break;
				stack = grown; stack_capacity = capacity;
			}
			stack[stack_count++] = doc.count - 1;
		}
	}
	free (stack);
	/* Prefer the shader the material actually names, when the document
	 * contains more than one surface shader. */
	for (size_t i = 0; i < doc.count; ++i)
	{
		mtlx_node_t *material = &doc.nodes[i];
		if (!material->type || strcmp (material->type, "surfacematerial")) continue;
		mtlx_input_t *shader = find_input (material, "surfaceshader");
		mtlx_node_t *named = shader && shader->nodename ? find_node (&doc, shader->nodename) : NULL;
		if (named && named->type && (!strcmp (named->type, "standard_surface") || !strcmp (named->type, "open_pbr_surface")))
			surface_index = (size_t)(named - doc.nodes);
	}
	bool ok = false;
	if (surface_index != SIZE_MAX)
	{
		OpenPBR_Defaults (params);
		memset (maps, 0, sizeof (*maps));
		apply_surface (&doc, source_path ? source_path : "", &doc.nodes[surface_index], params, maps);
		if (maps->normal[0]) strcpy (params->normal_map, maps->normal);
		/* A displacement shader connects the height picture to the material,
		 * not to the surface shader. Its scale is in world units; keep the
		 * useful UV-sized values and otherwise use a small default. */
		for (size_t i = 0; i < doc.count; ++i)
		{
			mtlx_node_t *node = &doc.nodes[i];
			if (!node->type || strcmp (node->type, "displacement")) continue;
			mtlx_input_t *input = find_input (node, "displacement");
			char image[OPENPBR_PATH_LENGTH];
			if (input && input_image (&doc, source_path ? source_path : "", input, image, sizeof (image)))
				strcpy (maps->displacement, image);
			mtlx_input_t *scale = find_input (node, "scale");
			if (scale && scale->value)
			{
				char *end = NULL;
				const float value = strtof (scale->value, &end);
				if (end && end != scale->value && isfinite (value))
				{
					float height = value <= 0 ? 0 : value <= 0.2f ? value : 0.05f;
					params->height_scale = height;
				}
			}
		}
		if (maps->displacement[0]) strcpy (params->height_map, maps->displacement);
		/* No emission map is sampled, so an emission colour map must not
		 * become a uniform glow from the constant next to it. */
		if (maps->emission[0]) set_constant (params, "emission_luminance", "0");
		ok = true;
	}
	doc_free (&doc);
	return ok;
}
