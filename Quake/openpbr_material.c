#include "openpbr_material.h"
#include <ctype.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct
{
	const char *name;
	size_t		offset;
	int			count; /* floats; 0 for a path */
	float		minimum, maximum, defaults[3];
} openpbr_field_t;

#define FIELD(name, count, minimum, maximum, a, b, c) {#name, offsetof (openpbr_params_t, name), count, minimum, maximum, {a, b, c}}
static const openpbr_field_t fields[] = {
	FIELD (base_weight, 1, 0, 1, 1, 0, 0),
	FIELD (base_color, 3, 0, 1, 1, 1, 1),
	FIELD (base_diffuse_roughness, 1, 0, 1, 0, 0, 0),
	FIELD (base_metalness, 1, 0, 1, 0, 0, 0),
	FIELD (specular_weight, 1, 0, 1e6f, 1, 0, 0),
	FIELD (specular_color, 3, 0, 1, 1, 1, 1),
	FIELD (specular_roughness, 1, 0, 1, 0.3f, 0, 0),
	FIELD (specular_ior, 1, 1, 1e3f, 1.5f, 0, 0),
	FIELD (specular_roughness_anisotropy, 1, 0, 1, 0, 0, 0),
	FIELD (transmission_weight, 1, 0, 1, 0, 0, 0),
	FIELD (transmission_color, 3, 0, 1, 1, 1, 1),
	FIELD (transmission_depth, 1, 0, 1e9f, 0, 0, 0),
	FIELD (transmission_scatter, 3, 0, 1, 0, 0, 0),
	FIELD (transmission_scatter_anisotropy, 1, -1, 1, 0, 0, 0),
	FIELD (transmission_dispersion_scale, 1, 0, 1, 0, 0, 0),
	FIELD (transmission_dispersion_abbe_number, 1, 0, 1e9f, 20, 0, 0),
	FIELD (subsurface_weight, 1, 0, 1, 0, 0, 0),
	FIELD (subsurface_color, 3, 0, 1, 0.8f, 0.8f, 0.8f),
	FIELD (subsurface_radius, 1, 0, 1e9f, 1, 0, 0),
	FIELD (subsurface_radius_scale, 3, 0, 1, 1, 0.5f, 0.25f),
	FIELD (subsurface_scatter_anisotropy, 1, -1, 1, 0, 0, 0),
	FIELD (fuzz_weight, 1, 0, 1, 0, 0, 0),
	FIELD (fuzz_color, 3, 0, 1, 1, 1, 1),
	FIELD (fuzz_roughness, 1, 0, 1, 0.5f, 0, 0),
	FIELD (coat_weight, 1, 0, 1, 0, 0, 0),
	FIELD (coat_color, 3, 0, 1, 1, 1, 1),
	FIELD (coat_roughness, 1, 0, 1, 0, 0, 0),
	FIELD (coat_roughness_anisotropy, 1, 0, 1, 0, 0, 0),
	FIELD (coat_ior, 1, 1, 1e3f, 1.6f, 0, 0),
	FIELD (coat_darkening, 1, 0, 1, 1, 0, 0),
	FIELD (thin_film_weight, 1, 0, 1, 0, 0, 0),
	FIELD (thin_film_thickness, 1, 0, 1e3f, 0.5f, 0, 0),
	FIELD (thin_film_ior, 1, 1, 1e3f, 1.4f, 0, 0),
	FIELD (emission_luminance, 1, 0, 1e9f, 0, 0, 0),
	FIELD (emission_color, 3, 0, 1, 1, 1, 1),
	FIELD (geometry_opacity, 1, 0, 1, 1, 0, 0),
	FIELD (geometry_thin_walled, 1, 0, 1, 0, 0, 0),
	FIELD (normal_scale, 1, -16, 16, 1, 0, 0),
	FIELD (height_scale, 1, 0, 0.5f, 0.05f, 0, 0),
	FIELD (normal_directx, 1, 0, 1, 0, 0, 0),
	FIELD (occlusion_strength, 1, 0, 1, 1, 0, 0),
	FIELD (casts_shadow, 1, 0, 1, 1, 0, 0),
	FIELD (normal_map, 0, 0, 0, 0, 0, 0),
	FIELD (orm_map, 0, 0, 0, 0, 0, 0),
	FIELD (height_map, 0, 0, 0, 0, 0, 0),
	FIELD (acoustic, 0, 0, 0, 0, 0, 0),
};
#undef FIELD
#define FIELD_COUNT (sizeof (fields) / sizeof (fields[0]))

void OpenPBR_Defaults (openpbr_params_t *p)
{
	if (!p) return;
	memset (p, 0, sizeof (*p));
	for (size_t i = 0; i < FIELD_COUNT; ++i)
		if (fields[i].count) memcpy ((char *)p + fields[i].offset, fields[i].defaults, (size_t)fields[i].count * sizeof (float));
}

static const char *skip_space (const char *s)
{
	while (*s == ' ' || *s == '\t' || *s == '\r') ++s;
	return s;
}

bool OpenPBR_SetParam (openpbr_params_t *p, const char *name, const char *values)
{
	if (!p || !name || !values) return false;
	const openpbr_field_t *field = NULL;
	for (size_t i = 0; i < FIELD_COUNT && !field; ++i)
		if (!strcmp (fields[i].name, name)) field = &fields[i];
	if (!field) return false;
	values = skip_space (values);
	if (!field->count)
	{
		/* A path: one token, optionally quoted; "" clears the map. */
		char  path[OPENPBR_PATH_LENGTH] = {0}; /* all of it is copied: two materials with the same paths compare equal */
		char  quote = *values == '"' ? *values++ : 0;
		size_t length = 0;
		while (*values && *values != '\n' && (quote ? *values != quote : !isspace ((unsigned char)*values)))
		{
			if (length + 1 >= sizeof (path)) return false;
			path[length++] = *values == '\\' ? '/' : *values;
			++values;
		}
		if (quote && *values != quote) return false;
		path[length] = 0;
		/* Loaders append the image extension themselves. */
		char *dot = strrchr (path, '.');
		if (dot && !strchr (dot, '/') && strlen (dot) <= 5) memset (dot, 0, strlen (dot)); /* leaving nothing after the end */
		memcpy ((char *)p + field->offset, path, sizeof (path));
		return true;
	}
	float parsed[3];
	int	  count = 0;
	while (count < 3)
	{
		char *end;
		float value = strtof (values, &end);
		if (end == values) break;
		if (!isfinite (value)) return false;
		parsed[count++] = value; values = skip_space (end);
		if (*values == ',') values = skip_space (values + 1);
	}
	if (*values && *values != '\n') return false;
	/* A colour accepts one number as a grey. */
	if (count == 1 && field->count == 3) { parsed[1] = parsed[2] = parsed[0]; count = 3; }
	if (count != field->count) return false;
	for (int i = 0; i < count; ++i)
		parsed[i] = parsed[i] < field->minimum ? field->minimum : parsed[i] > field->maximum ? field->maximum : parsed[i];
	memcpy ((char *)p + field->offset, parsed, (size_t)count * sizeof (float));
	return true;
}

int OpenPBR_Parse (openpbr_params_t *p, const char *text, void (*warn) (int line, const char *text, void *user), void *user)
{
	if (!p || !text) return 0;
	int failures = 0, number = 0;
	while (*text)
	{
		const char *end = strchr (text, '\n');
		size_t length = end ? (size_t)(end - text) : strlen (text);
		char line[OPENPBR_PATH_LENGTH + 160]; /* a parameter's name and the longest path */
		++number;
		if (length < sizeof (line))
		{
			memcpy (line, text, length); line[length] = 0;
			/* Comments; a '#' inside a path (liquid textures) is not one. */
			char *comment = strstr (line, "//");
			if (comment) *comment = 0;
			const char *start = skip_space (line);
			if (*start == '#') start = "";
			size_t used = strlen (start);
			while (used && isspace ((unsigned char)start[used - 1])) --used;
			if (used)
			{
				char name[64];
				size_t n = 0;
				while (n < used && !isspace ((unsigned char)start[n]) && start[n] != '=' && n + 1 < sizeof (name)) { name[n] = start[n]; ++n; }
				name[n] = 0;
				char values[sizeof (line)];
				const char *rest = skip_space (start + n);
				if (*rest == '=') rest = skip_space (rest + 1);
				size_t restLength = used - (size_t)(rest - start);
				if (rest > start + used) restLength = 0;
				memcpy (values, rest, restLength); values[restLength] = 0;
				if (!OpenPBR_SetParam (p, name, values))
				{
					++failures;
					if (warn) warn (number, start, user);
				}
			}
		}
		else
		{
			++failures;
			if (warn) warn (number, "line too long", user);
		}
		if (!end) break;
		text = end + 1;
	}
	return failures;
}

int OpenPBR_Format (const openpbr_params_t *p, char *out, int size)
{
	if (!p || !out || size <= 0) return 0;
	openpbr_params_t defaults;
	OpenPBR_Defaults (&defaults);
	int used = 0;
	out[0] = 0;
	for (size_t i = 0; i < FIELD_COUNT; ++i)
	{
		const openpbr_field_t *f = &fields[i];
		const char *value = (const char *)p + f->offset, *base = (const char *)&defaults + f->offset;
		int written;
		if (!f->count)
		{
			if (!value[0]) continue;
			written = snprintf (out + used, (size_t)(size - used), "%s %s\n", f->name, value);
		}
		else
		{
			if (!memcmp (value, base, (size_t)f->count * sizeof (float))) continue;
			const float *v = (const float *)value;
			written = f->count == 3 ? snprintf (out + used, (size_t)(size - used), "%s %g %g %g\n", f->name, v[0], v[1], v[2]) :
				snprintf (out + used, (size_t)(size - used), "%s %g\n", f->name, v[0]);
		}
		if (written < 0 || written >= size - used) { out[used] = 0; break; }
		used += written;
	}
	return used;
}

void OpenPBR_Pack (const openpbr_params_t *p, uint32_t flags, float ambient_specular, float parallax_steps,
	float parallax_shadow_radiance, openpbr_gpu_t *out)
{
	if (!p || !out) return;
	memset (out, 0, sizeof (*out));
#define RGBA(dst, rgb, a) do { memcpy (out->dst, p->rgb, 3 * sizeof (float)); out->dst[3] = (a); } while (0)
	RGBA (base_color_weight, base_color, p->base_weight);
	RGBA (specular_color_ior, specular_color, p->specular_ior);
	RGBA (coat_color_anisotropy, coat_color, p->coat_roughness_anisotropy);
	RGBA (fuzz_color_weight, fuzz_color, p->fuzz_weight);
	RGBA (emission, emission_color, p->emission_luminance);
	RGBA (subsurface, subsurface_color, p->subsurface_weight);
	RGBA (transmission, transmission_color, p->transmission_weight);
#undef RGBA
	out->base_specular[0] = p->base_diffuse_roughness; out->base_specular[1] = p->base_metalness;
	out->base_specular[2] = p->specular_weight; out->base_specular[3] = p->specular_roughness;
	out->coat[0] = p->coat_weight; out->coat[1] = p->coat_roughness; out->coat[2] = p->coat_ior; out->coat[3] = p->coat_darkening;
	out->fuzz_film[0] = p->fuzz_roughness; out->fuzz_film[1] = p->thin_film_weight;
	out->fuzz_film[2] = p->thin_film_thickness; out->fuzz_film[3] = p->thin_film_ior;
	out->shading[0] = p->specular_roughness_anisotropy; out->shading[1] = p->normal_scale;
	out->shading[2] = p->occlusion_strength;
	out->shading[3] = isfinite (ambient_specular) && ambient_specular > 0 ? ambient_specular : 0;
	out->transmission_scatter[0] = p->transmission_scatter_anisotropy;
	/* The subsurface radius, its per-colour scale and the scatter's anisotropy. */
	out->reserved[1][0] = p->subsurface_radius;
	out->reserved[1][1] = p->subsurface_radius_scale[0];
	out->reserved[1][2] = p->subsurface_radius_scale[1];
	out->reserved[1][3] = p->subsurface_radius_scale[2];
	out->reserved[2][0] = p->subsurface_scatter_anisotropy;
	/* A solid shell of a surface lit on both sides would be lit twice. */
	out->reserved[2][1] = p->geometry_thin_walled;
	out->reserved[0][0] = p->height_scale;
	out->reserved[0][1] = isfinite (parallax_steps) && parallax_steps > 0 ? (parallax_steps > 64 ? 64 : parallax_steps) : 0;
	out->reserved[0][3] = isfinite (parallax_shadow_radiance) ? (parallax_shadow_radiance < 0 ? 0 : parallax_shadow_radiance > 2 ? 2 : parallax_shadow_radiance) : 0;
	if (p->normal_directx > 0.5f) flags |= OPENPBR_FLAG_NORMAL_DIRECTX;
	out->flags[0] = flags;
}

uint32_t OpenPBR_TransmissionWord (const openpbr_params_t *p, bool metal_map)
{
	if (!p || !(p->transmission_weight > 0 || p->subsurface_weight > 0)) return 0;
	const float metal = metal_map ? 0 : (p->base_metalness < 1 ? p->base_metalness : 1);
	float through[3] = {0, 0, 0}, given_up = 0;
	if (p->transmission_weight > 0)
	{
		const float weight = p->transmission_weight < 1 ? p->transmission_weight : 1;
		/* The specular lobe's share at normal incidence never enters the surface. */
		const float root = (p->specular_ior - 1) / (p->specular_ior + 1);
		float reflected = root * root * p->specular_weight;
		if (!(reflected >= 0)) reflected = 0;
		if (reflected > 1) reflected = 1;
		/* Of what the sheet scatters, this share crosses and the rest comes back out of the side it went in at. */
		float crossing = 0.5f + 0.5f * p->transmission_scatter_anisotropy;
		if (!(crossing >= 0)) crossing = 0;
		if (crossing > 1) crossing = 1;
		const float share = (1 - metal) * (1 - reflected) * weight * crossing;
		/* What comes back is in the sheet's colour; here a material has one share for all colours. */
		float mean = (p->transmission_color[0] + p->transmission_color[1] + p->transmission_color[2]) / 3;
		if (!(mean >= 0)) mean = 0;
		if (mean > 1) mean = 1;
		for (int c = 0; c < 3; ++c) through[c] = share * p->transmission_color[c];
		given_up = weight * (1 - (1 - crossing) * mean);
	}
	if (p->subsurface_weight > 0)
	{
		/* Half of what a subsurface surface scatters leaves its far side, in
		 * subsurface_color and its radius's scale. Light crosses it as a
		 * sheet's does, so a backlit hand lays warm light on the floor. */
		float sss = p->subsurface_weight < 1 ? p->subsurface_weight : 1;
		if (p->transmission_weight > 0) sss *= 1 - (p->transmission_weight < 1 ? p->transmission_weight : 1);
		sss *= 1 - metal;
		float mean = 0;
		for (int c = 0; c < 3; ++c)
		{
			const float scale = (p->subsurface_radius_scale[c] > 0 ? p->subsurface_radius_scale[c] : 0) * (p->subsurface_radius > 0 ? p->subsurface_radius : 0);
			const float tint = (p->subsurface_color[c] > 0 ? p->subsurface_color[c] : 0) * (scale < 1 ? scale : 1);
			through[c] += 0.5f * sss * tint;
			mean += tint;
		}
		given_up += 0.5f * sss * mean / 3;
	}
	uint32_t word = (uint32_t)((given_up > 1 ? 1 : given_up) * 255.0f + 0.5f) << 24;
	for (int c = 0; c < 3; ++c)
	{
		float value = through[c] > 1 ? 1 : through[c];
		if (!(value > 0)) value = 0;
		word |= (uint32_t)(value * 255.0f + 0.5f) << (8 * c);
	}
	return word;
}

static bool ends_with (const char *text, const char *suffix)
{
	size_t a = strlen (text), b = strlen (suffix);
	return a >= b && !strcmp (text + a - b, suffix);
}

bool OpenPBR_IsAuxiliaryTexture (const char *name)
{
	static const char *const suffixes[] = {"_glow", "_luma", "_norm", "_normal", "_orm", "_warp", "_fb"};
	if (!name) return true;
	for (size_t i = 0; i < sizeof (suffixes) / sizeof (suffixes[0]); ++i)
		if (ends_with (name, suffixes[i])) return true;
	return false;
}

static void copy_name (char *out, size_t size, const char *text)
{
	snprintf (out, size, "%s", text);
	for (char *c = out; *c; ++c)
		if (*c == '*') *c = '#';
}

int OpenPBR_TextureCandidates (const char *name, char out[2][2 * OPENPBR_PATH_LENGTH])
{
	if (!name || !*name || !out) return 0;
	const size_t size = 2 * OPENPBR_PATH_LENGTH;
	const char *colon = strrchr (name, ':');
	if (colon)
	{
		const char *texture = colon + 1;
		if (!*texture) return 0;
		char owner[OPENPBR_PATH_LENGTH];
		snprintf (owner, sizeof (owner), "%.*s", (int)(colon - name), name);
		if (!strncmp (texture, "frame", 5) && isdigit ((unsigned char)texture[5]))
		{
			/* Embedded alias skin: the name an external skin would have. */
			char scratch[2 * OPENPBR_PATH_LENGTH];
			snprintf (scratch, sizeof (scratch), "%s_%d", owner, atoi (texture + 5));
			copy_name (out[0], size, scratch);
			return 1;
		}
		/* Embedded BSP texture: "maps/<map>.bsp" owns it. */
		const char *base = strrchr (owner, '/');
		base = base ? base + 1 : owner;
		char map[OPENPBR_PATH_LENGTH];
		snprintf (map, sizeof (map), "%s", base);
		char *dot = strrchr (map, '.');
		if (dot) *dot = 0;
		char scratch[2 * OPENPBR_PATH_LENGTH];
		snprintf (scratch, sizeof (scratch), "textures/%s/%s", map, texture);
		copy_name (out[0], size, scratch);
		snprintf (scratch, sizeof (scratch), "textures/%s", texture);
		copy_name (out[1], size, scratch);
		return 2;
	}
	copy_name (out[0], size, name);
	if (!strncmp (name, "textures/", 9))
	{
		const char *last = strrchr (name, '/');
		if (last > name + 8 && last[1])
		{
			char scratch[2 * OPENPBR_PATH_LENGTH];
			snprintf (scratch, sizeof (scratch), "textures/%s", last + 1);
			copy_name (out[1], size, scratch);
			return 2;
		}
	}
	return 1;
}
