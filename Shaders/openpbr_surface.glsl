/* OpenPBR materials for the Radiance forward shaders (RC_OPENPBR variants).
 * Include after radiance_lighting.glsl. The host binds one material set per
 * texture; a material without the enable flag keeps the legacy Lambert path.
 *
 * set RC_OPENPBR_SET binding 0: OpenPBRMaterial (256 bytes, openpbr.c)
 *                    binding 1: tangent-space normal map
 *                    binding 2: glTF-style map: R occlusion, G roughness, B metalness
 *
 * Receiver lighting arrives as shadowed irradiance / PI, summed over lights.
 * The shader repeats the light loop without visibility: the ratio of the
 * shadowed sum to its own unshadowed Lambert sum is the visibility applied to
 * the specular lobes, and the diffuse lobe rescales the shadowed sum.
 *
 * A transmissive material is lit on both sides: its receiver sums the light
 * arriving on the front and on the back (RC_EvaluateDirectSided), and the same
 * loop here tells the two apart to give each its own response.
 */
#ifndef QUIVER_OPENPBR_SURFACE_GLSL
#define QUIVER_OPENPBR_SURFACE_GLSL
#include "openpbr.glsl"

const uint OPBR_FLAG_ENABLED = 1u;
const uint OPBR_FLAG_NORMAL_MAP = 2u;
const uint OPBR_FLAG_ORM_MAP = 4u;
const uint OPBR_FLAG_NORMAL_DIRECTX = 8u;
const uint OPBR_FLAG_HEIGHT_MAP = 16u;

layout (std140, set = RC_OPENPBR_SET, binding = 0) uniform OpenPBRMaterial
{
	vec4 base_color_weight;     /* rgb base_color, a base_weight */
	vec4 base_specular;         /* base_diffuse_roughness, base_metalness, specular_weight, specular_roughness */
	vec4 specular_color_ior;    /* rgb specular_color, a specular_ior */
	vec4 coat;                  /* coat_weight, coat_roughness, coat_ior, coat_darkening */
	vec4 coat_color_anisotropy; /* rgb coat_color, a coat_roughness_anisotropy */
	vec4 fuzz_color_weight;     /* rgb fuzz_color, a fuzz_weight */
	vec4 fuzz_film;             /* fuzz_roughness, thin_film_weight, thin_film_thickness, thin_film_ior */
	vec4 emission;              /* rgb emission_color, a emission_luminance */
	vec4 subsurface;            /* rgb subsurface_color, a subsurface_weight */
	vec4 shading;               /* specular_roughness_anisotropy, normal scale, occlusion strength, ambient specular scale */
	uvec4 flags;                /* x: OPBR_FLAG_* */
	vec4 transmission;          /* rgb transmission_color, a transmission_weight */
	vec4 transmission_scatter;  /* x transmission_scatter_anisotropy */
	vec4 reserved[3];
} openpbr;
layout (set = RC_OPENPBR_SET, binding = 1) uniform sampler2D openpbr_normal_map;
layout (set = RC_OPENPBR_SET, binding = 2) uniform sampler2D openpbr_orm_map;

bool OpenPBR_Enabled () { return (openpbr.flags.x & OPBR_FLAG_ENABLED) != 0u; }
bool OpenPBR_HasParallax ()
{
	return OpenPBR_Enabled () && (openpbr.flags.x & OPBR_FLAG_HEIGHT_MAP) != 0u &&
		(openpbr.flags.x & OPBR_FLAG_ORM_MAP) != 0u && openpbr.reserved[0].x > 0.0 && openpbr.reserved[0].y >= 1.0;
}
/* Offset a texture coordinate by the height field along the view ray, so a
 * bump appears to stand in front of the surface. The height is in the alpha
 * of the packed ORM map; the step count and strength come from the material
 * record. Screen-space derivatives give the tangent frame, as for the normal
 * map. */
vec2 OpenPBR_ParallaxUV (vec2 uv, vec3 position, vec3 normal)
{
	if (!OpenPBR_HasParallax ()) return uv;
	vec3 dpx = dFdx (position), dpy = dFdy (position);
	vec2 dux = dFdx (uv), duy = dFdy (uv);
	vec3 perpX = cross (normal, dpx), perpY = cross (dpy, normal);
	vec3 T = perpY * dux.x + perpX * duy.x, B = perpY * dux.y + perpX * duy.y;
	float scale = max (dot (T, T), dot (B, B));
	if (scale <= 1e-20) return uv;
	T *= (dot (normal, cross (dpx, dpy)) < 0.0 ? -1.0 : 1.0) * inversesqrt (scale);
	B *= (dot (normal, cross (dpx, dpy)) < 0.0 ? -1.0 : 1.0) * inversesqrt (scale);
	vec3 V = rcLighting.gi_camera_fade.xyz - position;
	float distance = length (V);
	if (distance <= 1e-5) return uv;
	V /= distance;
	float facing = dot (V, normal);
	if (facing <= 0.05) return uv;
	vec2 direction = vec2 (dot (V, T), dot (V, B)) / max (facing, 0.1);
	int steps = int (clamp (openpbr.reserved[0].y, 1.0, 64.0));
	/* When the height field is under-sampled its terraces turn into broad
	 * bands. Fade the offset out with the screen footprint, as a height map
	 * cannot show detail it does not have at this distance. */
	const float footprint = max (length (dux), length (duy));
	const float fade = 1.0 - smoothstep (0.0015, 0.012, footprint);
	const float height_scale = openpbr.reserved[0].x * fade;
	if (height_scale <= 0.0) return uv;
	vec2 stepUV = direction * height_scale / float (steps);
	/* The picture holds height, white the highest, as the height shadow and
	 * the height normal read it. The ray goes down into the surface from its
	 * top, so the march compares depth below the top: 1 - height. Marching
	 * the height itself sank every ridge, and smeared it across its trench. */
	float layer = 0.0;
	vec2 current = uv;
	float depth = 1.0 - textureGrad (openpbr_orm_map, current, dux, duy).a;
	for (int i = 0; i < steps && layer < depth; ++i)
	{
		const vec2 previous = current;
		const float previous_layer = layer;
		const float previous_depth = depth;
		current -= stepUV;
		layer += 1.0 / float (steps);
		depth = 1.0 - textureGrad (openpbr_orm_map, current, dux, duy).a;
		if (layer >= depth)
		{
			/* The crossing lies between the two samples. A whole-step snap
			 * would paint one terrace per step across the surface. */
			const float dh = depth - previous_depth;
			const float dl = 1.0 / float (steps);
			float t = (previous_depth - previous_layer) / max (dl - dh, 1e-6);
			current = mix (previous, current, clamp (t, 0.0, 1.0));
			break;
		}
	}
	return current;
}
/* March the height field toward a light: the displaced point is in shadow
 * when the light ray meets a taller part of the surface first. */
float OpenPBR_HeightShadow (vec2 uv, vec3 T, vec3 B, vec3 normal, vec3 L)
{
	if (!OpenPBR_HasParallax ()) return 1.0;
	float tt = dot (T, T), bb = dot (B, B);
	if (tt <= 1e-12 || bb <= 1e-12) return 1.0;
	T *= inversesqrt (tt); B *= inversesqrt (bb);
	const float facing = dot (L, normal);
	if (facing <= 0.02) return 0.0;
	int steps = int (clamp (openpbr.reserved[0].y, 1.0, 64.0));
	steps = min (steps, 24);
	vec2 direction = vec2 (dot (L, T), dot (L, B)) / max (facing, 0.1);
	vec2 dx = dFdx (uv), dy = dFdy (uv);
	const float footprint = max (length (dx), length (dy));
	const float fade = 1.0 - smoothstep (0.0015, 0.012, footprint);
	const float height_scale = openpbr.reserved[0].x * fade;
	if (height_scale <= 0.0) return 1.0;
	vec2 stepUV = direction * height_scale / float (steps);
	float ray = textureGrad (openpbr_orm_map, uv, dx, dy).a;
	float visibility = 1.0;
	for (int i = 0; i < steps; ++i)
	{
		ray += 1.0 / float (steps);
		if (ray >= 1.0) break;
		uv += stepUV;
		/* A hard inside/beside test leaves stacked bands at the edge of
		 * each ridge. Smooth the penetration over a short distance. */
		const float above = textureGrad (openpbr_orm_map, uv, dx, dy).a - ray;
		if (above > 0.0)
		{
			visibility = min (visibility, 1.0 - smoothstep (0.0, 0.08, above));
			if (visibility <= 0.0) break;
		}
	}
	return visibility;
}
/* When a material has no normal map, its height field tilts the shading
 * normal so corrugations still round out. A normal map, when present, already
 * describes the same ridges at a finer scale. */
vec3 OpenPBR_HeightNormal (vec2 uv)
{
	const float scale = openpbr.reserved[0].x;
	if (scale <= 0.0) return vec3 (0.0, 0.0, 1.0);
	vec2 dx = dFdx (uv), dy = dFdy (uv);
	const float stepUV = max (1.0 / 2048.0, max (length (dx), length (dy)));
	const float h = textureGrad (openpbr_orm_map, uv, dx, dy).a;
	const float du = (textureGrad (openpbr_orm_map, uv + vec2 (stepUV, 0.0), dx, dy).a - h) / stepUV;
	const float dv = (textureGrad (openpbr_orm_map, uv + vec2 (0.0, stepUV), dx, dy).a - h) / stepUV;
	return normalize (vec3 (-du * scale * openpbr.shading.y, -dv * scale * openpbr.shading.y, 1.0));
}
/* The material's receivers are lit on both sides: a sheet lets light through,
 * and so does a surface that scatters it below itself if it is thin walled. A
 * solid shell lit on both sides would simply be lit twice. */
bool OpenPBR_Transmissive ()
{
	return OpenPBR_Enabled () && (openpbr.transmission.a > 0.0 || (openpbr.subsurface.a > 0.0 && openpbr.reserved[2].y > 0.5));
}

/* Mirrors RC_EvaluateOneLight without its visibility rays; keep them in step.
 * radiance: colour * intensity * attenuation * gain, without any cosine.
 * cosine: the factor the receiver passes apply for a Lambert surface.
 * specularL, specularDistance: toward the point the highlight comes from, and
 * how far it is; for an emitter that is not the point L leads to.
 * Local minimum lights return false: they arrive through the minimum field. */
bool OpenPBR_Light (RCLight light, vec3 position, vec3 normal, vec3 reflection,
	out vec3 L, out vec3 specularL, out float specularDistance, out vec3 radiance, out float cosine)
{
	L = vec3 (0.0); specularL = vec3 (0.0); specularDistance = 1e9; radiance = vec3 (0.0); cosine = 0.0;
	if (!RC_EmitterSideLit (light, position)) return false;
	const bool emissive = light.metadata.x == RC_LIGHT_EMISSIVE;
	bool compilerLight = (light.metadata.z & 17u) == 1u && light.metadata.x != RC_LIGHT_EMISSIVE && light.area_axis.z == 1.0;
	float gain = 1.0;
	if ((rcLighting.counts.w & 4u) != 0u)
	{
		if (light.metadata.x == RC_LIGHT_EMISSIVE) gain = max (rcLighting.grid_inv_cell_size.w, 0.0);
		else if (light.metadata.x != RC_LIGHT_DIRECTIONAL) gain = max (rcLighting.grid_origin.w, 0.0);
	}
	vec3 color = max (light.color_intensity.rgb, vec3 (0.0));
	if (gain <= 0.0 || light.color_intensity.w == 0.0 ||
		(light.color_intensity.w < 0.0 && (light.metadata.z & 17u) != 1u) ||
		max (max (color.r, color.g), color.b) <= 0.0 || RC_IsLocalMinLight (light)) return false;
	float attenuation = 1.0, emissiveCosine = 0.0;
	if (light.metadata.x == RC_LIGHT_DIRECTIONAL)
	{
		L = -light.direction_cone.xyz;
		float len = length (L);
		if (len < 1e-6) return false;
		L /= len; specularL = L;
	}
	else
	{
		vec3 source = emissive ? RC_ClosestEmissionPoint (light, position) : light.position_radius.xyz;
		vec3 delta = source - position;
		float facing = dot (normal, delta);
		/* An emitter is in front when some of it is; its closest point can
		 * sit on the surface's plane while its highlight plainly shows. */
		if (emissive ? !RC_EmitterInFront (light, position, normal) : (!compilerLight && facing <= 0.0)) return false;
		float distance = length (delta);
		if (distance < 1e-5 || (compilerLight && facing < -RC_COMPILER_GRAZING_COSINE * distance)) return false;
		L = delta / distance; specularL = L; specularDistance = distance;
		attenuation = RC_LightFalloff (light, distance);
		/* An emitter's cosine is over its whole rectangle, and its diffuse
		 * light comes from where that rectangle is on average. Not for a
		 * light out of reach: it is dropped below. */
		if (emissive && attenuation > 0.0)
		{
			vec3 seenFrom;
			emissiveCosine = RC_EmissiveCosine (light, position, normal, L, distance, seenFrom);
			L = seenFrom;
		}
		if (light.metadata.x == RC_LIGHT_SPOT)
		{
			float cone = dot (-L, light.direction_cone.xyz);
			float edge = clamp (light.direction_cone.w, -1.0, compilerLight ? 1.0 : 0.9999);
			if (compilerLight)
			{
				float inner = clamp (light.area_axis.y, edge, 1.0);
				attenuation *= cone < edge ? 0.0 : (inner > edge && cone < inner ? (cone - edge) / (inner - edge) : 1.0);
			}
			else if ((light.metadata.z & 16u) != 0u) attenuation *= clamp ((cone - edge) / (1.0 - edge), 0.0, 1.0);
			else attenuation *= smoothstep (edge, mix (edge, 1.0, 0.25), cone);
		}
		vec3 axis, tangent, bitangent;
		if (light.metadata.x == RC_LIGHT_EMISSIVE && RC_EmissiveBasis (light, axis, tangent, bitangent))
		{
			/* Representative point: where the mirror ray meets the emitter's
			 * plane, held inside its rectangle. */
			float denominator = dot (reflection, axis);
			float t = abs (denominator) > 1e-5 ? dot (light.position_radius.xyz - position, axis) / denominator : -1.0;
			vec3 hit = t > 0.0 ? position + reflection * t : source;
			vec3 offset = hit - light.position_radius.xyz;
			vec3 point = light.position_radius.xyz +
				tangent * clamp (dot (offset, tangent), -light.area_axis.w, light.area_axis.w) +
				bitangent * clamp (dot (offset, bitangent), -light.direction_cone.w, light.direction_cone.w);
			vec3 toPoint = point - position;
			float len = length (toPoint);
			if (len > 1e-5) { specularL = toPoint / len; specularDistance = len; }
		}
	}
	float rawCosine = emissive ? emissiveCosine : dot (normal, L);
	if (rawCosine < (compilerLight ? -RC_COMPILER_GRAZING_COSINE : 0.0) ||
		(rawCosine == 0.0 && !compilerLight) || attenuation <= 0.0) return false;
	cosine = max (rawCosine, 0.0);
	if (compilerLight) cosine = mix (1.0, cosine, clamp (light.area_axis.x, 0.0, 1.0));
	radiance = color * (light.color_intensity.w * attenuation * gain);
	return true;
}

/* texel: the base colour texture. normal: the receiver's geometric normal, the
 * one its lighting was evaluated with. direct: shadowed direct irradiance / PI.
 * ambient: everything else the legacy path would add (indirect, minimum lift).
 * twoSided: direct also holds the light arriving on the back, as it does for
 * the receivers of a transmissive material. Without it such a material still
 * gives up its share of diffuse reflection, and only ambient light crosses it.
 * Returns the lit colour; the caller adds fullbright, fog and highlights.
 * position is where the surface is drawn, for its view direction and the
 * slope of its texture; lit_at is where its light is gathered: lights and
 * their shadows, traced reflections and the probe reflection. They differ
 * for the weapon in the player's hands, which is lit at the eye.
 * record: the receivers' light record (radiance_light_record.glsl), which says
 * which of these lights they found shadowed; uvec4 (0) when there is none. */
vec3 OpenPBR_ShadeAtRecord (vec3 texel, vec2 uv, vec3 position, vec3 lit_at, vec3 normal, vec3 direct, vec3 ambient, bool twoSided, uvec4 record)
{
	OpenPBRParams p;
	p.base_color = texel * openpbr.base_color_weight.rgb; p.base_weight = openpbr.base_color_weight.a;
	p.base_diffuse_roughness = openpbr.base_specular.x; p.base_metalness = openpbr.base_specular.y;
	p.specular_weight = openpbr.base_specular.z; p.specular_roughness = openpbr.base_specular.w;
	p.specular_color = openpbr.specular_color_ior.rgb; p.specular_ior = openpbr.specular_color_ior.a;
	p.specular_roughness_anisotropy = openpbr.shading.x;
	/* As the sheet's does, the texture colours what scatters below the
	 * surface: a flat colour would lay the glow over the picture and wash it
	 * out, brightest where the surface should be its own colour. */
	p.subsurface_color = texel * openpbr.subsurface.rgb; p.subsurface_weight = openpbr.subsurface.a;
	p.subsurface_radius = openpbr.reserved[1].x; p.subsurface_radius_scale = openpbr.reserved[1].yzw;
	p.subsurface_scatter_anisotropy = openpbr.reserved[2].x; p.geometry_thin_walled = openpbr.reserved[2].y;
	/* The texture colours what crosses the surface as it colours what it reflects. */
	p.transmission_color = texel * openpbr.transmission.rgb; p.transmission_weight = openpbr.transmission.a;
	p.transmission_scatter_anisotropy = openpbr.transmission_scatter.x;
	p.coat_weight = openpbr.coat.x; p.coat_roughness = openpbr.coat.y; p.coat_ior = openpbr.coat.z; p.coat_darkening = openpbr.coat.w;
	p.coat_color = openpbr.coat_color_anisotropy.rgb; p.coat_roughness_anisotropy = openpbr.coat_color_anisotropy.a;
	p.fuzz_color = openpbr.fuzz_color_weight.rgb; p.fuzz_weight = openpbr.fuzz_color_weight.a;
	p.fuzz_roughness = openpbr.fuzz_film.x; p.thin_film_weight = openpbr.fuzz_film.y;
	p.thin_film_thickness = openpbr.fuzz_film.z; p.thin_film_ior = openpbr.fuzz_film.w;
	p.emission_color = openpbr.emission.rgb; p.emission_luminance = openpbr.emission.a;

	float occlusion = 1.0;
	if ((openpbr.flags.x & OPBR_FLAG_ORM_MAP) != 0u)
	{
		vec3 orm = texture (openpbr_orm_map, uv).rgb;
		occlusion = mix (1.0, orm.r, clamp (openpbr.shading.z, 0.0, 1.0));
		p.specular_roughness *= orm.g; p.base_metalness *= orm.b;
	}

	/* Tangent frame from screen derivatives: no vertex tangents exist here. */
	vec3 dpx = dFdx (position), dpy = dFdy (position);
	vec2 dux = dFdx (uv), duy = dFdy (uv);
	vec3 perpX = cross (normal, dpx), perpY = cross (dpy, normal);
	vec3 T = perpY * dux.x + perpX * duy.x, B = perpY * dux.y + perpX * duy.y;
	float scale = max (dot (T, T), dot (B, B));
	vec3 shadingNormal = normal;
	if (scale > 1e-20)
	{
		/* Framebuffer Y points down here, which mirrors the derivative frame. */
		float handed = (dot (normal, cross (dpx, dpy)) < 0.0 ? -1.0 : 1.0) * inversesqrt (scale);
		T *= handed; B *= handed;
		const bool has_normal_map = (openpbr.flags.x & OPBR_FLAG_NORMAL_MAP) != 0u;
		vec3 n = vec3 (0.0, 0.0, 1.0);
		if (has_normal_map)
		{
			/* A normal map stored in blocks has its x and y only (BC5); z is what is left of a unit vector, and is
			 * taken so for one that stores three channels too. */
			n = vec3 (texture (openpbr_normal_map, uv).xy * 2.0 - 1.0, 0.0);
			n.z = sqrt (max (1.0 - dot (n.xy, n.xy), 0.0));
			/* B follows increasing v, down the image; OpenGL-style maps store up. */
			n.y *= (openpbr.flags.x & OPBR_FLAG_NORMAL_DIRECTX) != 0u ? 1.0 : -1.0;
			n.xy *= openpbr.shading.y;
		}
		/* A normal map describes the same ridges as the height field, so the
		 * height slope is only a stand-in when the material has no normal map. */
		if (OpenPBR_HasParallax () && !has_normal_map)
			n = OpenPBR_HeightNormal (uv);
		if (has_normal_map || (OpenPBR_HasParallax () && !has_normal_map))
		{
			vec3 mapped = T * n.x + B * n.y + normal * n.z;
			float len = length (mapped);
			if (len > 1e-6) shadingNormal = mapped / len;
		}
	}
	else T = vec3 (0.0);

	/* Specular antialiasing (Kaplanyan et al.): where the shading normal varies
	 * within a pixel, a narrow lobe turns into sparkle under point lights, so
	 * widen it by the normal's screen-space variance. */
	vec3 normalDx = dFdx (shadingNormal), normalDy = dFdy (shadingNormal);
	float variance = min (0.5 * (dot (normalDx, normalDx) + dot (normalDy, normalDy)), 0.18);
	float alpha = p.specular_roughness * p.specular_roughness;
	p.specular_roughness = sqrt (sqrt (min (alpha * alpha + variance, 1.0)));

	vec3 toCamera = rcLighting.gi_camera_fade.xyz - position;
	float cameraDistance = length (toCamera);
	vec3 V = cameraDistance > 1e-5 ? toCamera / cameraDistance : normal;
	OpenPBRSurface s = OpenPBR_Prepare (p, shadingNormal, normal, T, V);
	vec3 reflection = reflect (-V, s.N);
	/* What the specular lobe can actually return at normal incidence. A matte
	 * surface can carry the smallest legal specular weight; tracing its
	 * reflection or one shadow per light for it is work with no visible
	 * result. Coarse and monotone, so it never gates a bright lobe. */
	const float dielectric_f0 = OPBR_IorToF0 (s.eta);
	const float specular_reflectance = max (
		s.metalness * max (s.metal_f0.r, max (s.metal_f0.g, s.metal_f0.b)),
		(1.0 - s.metalness) * max (s.specular_tint.r, max (s.specular_tint.g, s.specular_tint.b)) * dielectric_f0) +
		s.coat_weight * s.coat_f0;
	const bool trace_specular = specular_reflectance > 4e-3;
	/* An emissive source's reflection grows exponentially with its own
	 * brightness: a lamp's image on a wall reads as light, not just more
	 * diffuse. Applied to the source, so it is only emitters that lift. */
	const float emissive_gain = max (rcLighting.ambient_parameters.w, 0.0);
	const float specular_gain = rcLighting.ambient_parameters.z > 0.0 ? rcLighting.ambient_parameters.z : 1.0;
	/* Below this roughness a probe cannot resolve an emitter's image; trace
	 * the reflection ray and add the emission of what it meets. */
	const float raytrace_gain = max (rcLighting.reflection_parameters.z, 0.0);
	const float raytrace_roughness = rcLighting.reflection_parameters.w > 0.0 ? rcLighting.reflection_parameters.w : 0.45;
	vec3 ray_reflection = vec3 (0.0);
	/* A wide cone of two rays is visible speckle, not an emitter image. Trace
	 * only where the image can still be read, and cap the cone even if the
	 * threshold is set higher; the probe reflection covers the rest. */
	const float trace_limit = min (raytrace_roughness, 0.6);
	if (trace_specular && raytrace_gain > 0.0 && clamp (p.specular_roughness, 0.0, 1.0) < trace_limit)
	{
		/* A rough reflection is a cone of directions, not one mirror ray.
		 * Spread the samples by the roughness and average what they meet, so
		 * an emitter's image softens as the surface gets rougher. The cone
		 * also needs fewer rays once it is wide: a rough lobe's emitter image
		 * is dim and blurred, so extra samples buy nothing. */
		const float roughness = clamp (p.specular_roughness, 0.0, 1.0);
		const float spread = roughness * roughness * 1.5;
		const vec3  up = abs (reflection.z) < 0.9 ? vec3 (0.0, 0.0, 1.0) : vec3 (1.0, 0.0, 0.0);
		const vec3  tangent = normalize (cross (up, reflection));
		const vec3  bitangent = cross (reflection, tangent);
		const float seed = fract (52.9829189 * fract (dot (gl_FragCoord.xy, vec2 (0.06711056, 0.00583715))));
		const int   samples = int (mix (8.0, 4.0, smoothstep (0.1, max (trace_limit, 0.11), roughness)));
		vec3 sum = vec3 (0.0);
		int  hits = 0;
		for (int i = 0; i < samples; ++i)
		{
			const float radius = spread * sqrt ((float (i) + 0.5) / float (samples));
			const float angle = 6.2831853 * fract (seed + float (i) * 0.61803398875);
			const vec3  dir = normalize (reflection + (cos (angle) * tangent + sin (angle) * bitangent) * radius);
			RCSceneHit ray_hit;
			if (!RC_SceneTrace (lit_at + normal * 0.05, dir, 0.01, 8192.0, ray_hit) || ray_hit.material >= rcLighting.counts.y) continue;
			/* An emitter is seen from its front: what faces away is its back,
			 * and its image does not belong on this surface. */
			if (dot (ray_hit.normal, dir) >= 0.0) continue;
			const vec3 emission = min (RC_MaterialEmission (ray_hit), vec3 (8.0));
			if (max (emission.r, max (emission.g, emission.b)) <= 0.0) continue;
			sum += emission;
			++hits;
		}
		if (hits > 0)
		{
			/* Fade the whole cone near the threshold, so a surface does not
			 * switch between a traced and a probe reflection with a hard edge. */
			const float fade = 1.0 - smoothstep (trace_limit * 0.7, trace_limit, roughness);
			ray_reflection = (sum / float (samples)) * raytrace_gain * fade;
		}
	}

	/* Sums over the same lights the receiver passes used, for the lights the
	 * light record does not name: unshadowed, until they are given one shared
	 * visibility below. */
	vec3 lambert = vec3 (0.0), heightLambert = vec3 (0.0), diffuse = vec3 (0.0), specular = vec3 (0.0), behind = vec3 (0.0);
	/* Lobes that trace no shadow of their own: the receiver's shadow covers them. */
	vec3 receiverSpecular = vec3 (0.0);
	/* The same sums for the lights the record names, each already times the
	 * visibility the receivers found for it. */
	vec3 lambertKnown = vec3 (0.0), heightKnown = vec3 (0.0), diffuseKnown = vec3 (0.0), behindKnown = vec3 (0.0);
	vec3 receiverSpecularKnown = vec3 (0.0);
	twoSided = twoSided && (p.transmission_weight > 0.0 || (p.subsurface_weight > 0.0 && openpbr.reserved[2].y > 0.5));
	vec3 cellFloat = floor ((lit_at - rcLighting.grid_origin.xyz) * rcLighting.grid_inv_cell_size.xyz);
	bool useGrid = (rcLighting.counts.w & 1u) != 0u && all (greaterThanEqual (cellFloat, vec3 (0.0))) &&
		all (lessThan (cellFloat, vec3 (rcLighting.grid_dimensions.xyz)));
	uint first = 0u, end = rcLighting.counts.x;
	if (useGrid)
	{
		uvec3 cell = uvec3 (cellFloat);
		uint index = (cell.z * rcLighting.grid_dimensions.y + cell.y) * rcLighting.grid_dimensions.x + cell.x;
		uint gridFirst = rcLightGridOffsets[index], gridEnd = rcLightGridOffsets[index + 1u];
		if (gridFirst <= gridEnd && gridEnd <= rcLighting.grid_dimensions.w) { first = gridFirst; end = gridEnd; }
		else useGrid = false;
	}
	for (uint j = first; j < end; ++j)
	{
		uint entry = useGrid ? rcLightGridIndices[j] : j;
		/* The host proved these lights hidden from this cell's front faces. */
		if (useGrid && (entry & 0x80000000u) != 0u) continue;
		uint lightIndex = entry & 0x7fffffffu;
		if (lightIndex >= rcLighting.counts.x) continue;
		vec3 L, specularL, radiance; float cosine, specularDistance;
		/* The receiver lit this light from the side it is on. */
		vec3 side = twoSided ? RC_LightSideNormal (rcLights[lightIndex], lit_at, normal) : normal;
		if (!OpenPBR_Light (rcLights[lightIndex], lit_at, side, reflection, L, specularL, specularDistance, radiance, cosine)) continue;
		radiance *= 0.3183098861837907;
		/* A light the receivers found blocked must not steer the response:
		 * named lights count with their own visibility, the rest wait for theirs. */
		const float recorded = RC_LightRecordVisibility (record, lightIndex);
		const float unknownWeight = recorded < 0.0 ? 1.0 : 0.0, knownWeight = max (recorded, 0.0);
		if (dot (side, normal) < 0.0)
		{
			behind += radiance * cosine * unknownWeight; behindKnown += radiance * cosine * knownWeight;
			continue;
		}
		lambert += radiance * cosine * unknownWeight; lambertKnown += radiance * cosine * knownWeight;
		const float heightShade = OpenPBR_HasParallax () ? OpenPBR_HeightShadow (uv, T, B, normal, L) : 1.0;
		heightLambert += radiance * cosine * heightShade * unknownWeight; heightKnown += radiance * cosine * heightShade * knownWeight;
		/* A light this weak changes no displayed value through any lobe. */
		if (max (max (abs (radiance.r), abs (radiance.g)), abs (radiance.b)) < 2e-4)
		{
			diffuse += radiance * cosine * s.ambient_diffuse * unknownWeight;
			diffuseKnown += radiance * cosine * s.ambient_diffuse * knownWeight;
			continue;
		}
		/* An emitter's highlight comes from its representative point. */
		vec3 lobeDiffuse, lobeSpecular;
		OpenPBR_EvaluateLight (s, dot (s.N, specularL) > 0.0 ? specularL : L, false, lobeDiffuse, lobeSpecular);
		/* A normal map changes the cosine relative to the receiver's flat one. */
		float geometric = dot (normal, L), shaded = dot (s.N, L);
		float tilt = geometric > 1e-3 ? clamp (max (shaded, 0.0) / geometric, 0.0, 4.0) : (shaded > 0.0 ? 1.0 : 0.0);
		diffuse += radiance * lobeDiffuse * (cosine * tilt * unknownWeight);
		diffuseKnown += radiance * lobeDiffuse * (cosine * tilt * knownWeight);
		/* Subtractive lights darken the diffuse sum but cast no highlight. */
		if (radiance.r + radiance.g + radiance.b > 0.0)
		{
			float emissive_lift = 1.0;
			if (emissive_gain > 0.0 && rcLights[lightIndex].metadata.x == RC_LIGHT_EMISSIVE)
			{
				const float lum = dot (radiance, vec3 (0.2126, 0.7152, 0.0722));
				emissive_lift = 1.0 + emissive_gain * (exp2 (min (lum, 6.0)) - 1.0);
			}
			/* The receiver's shadowed direct is a sum over every light; a
			 * specular lobe must instead ask about its own light. A single ray
			 * would put a hard edge on a glossy surface, so sample the light's
			 * soft-shadow area and average. Only lobes narrow enough to show
			 * that edge are worth the rays. Any other lobe is still shadowed:
			 * by the receiver's visibility, below, as the diffuse light is. A
			 * rough lobe left unshadowed lit floors through walls. */
			float specular_visibility = 1.0;
			const float specular_shadow = clamp (rcLighting.reflection_parameters.y, 0.0, 1.0);
			const float shadow_roughness = max (rcLighting.specular_parameters.y, 0.0);
			const float lobe_energy = max (lobeSpecular.r, max (lobeSpecular.g, lobeSpecular.b));
			const bool traced = specular_shadow > 0.0 && trace_specular && lobe_energy > 1e-6 &&
				p.specular_roughness < shadow_roughness;
			if (traced)
			{
				const bool directional = rcLights[lightIndex].metadata.x == RC_LIGHT_DIRECTIONAL;
				vec3 source = lit_at;
				float distance = 1e9;
				if (!directional)
				{
					/* Where this lobe's light comes from: for an emitter, the
					 * point its highlight shows, not the point nearest the
					 * surface. A search toward the one that only goes as far
					 * as the other stops short of walls in between: a floor
					 * beside a lit room showed its lamp's highlight. */
					distance = specularDistance;
					source = lit_at + specularL * distance;
				}
				const int   samples = int (clamp (rcLighting.specular_parameters.x, 1.0, 8.0));
				const float source_radius = max (rcLighting.shadow_parameters.y, 0.0);
				/* PCSS: how far along the light ray the first blocker is decides
				 * the penumbra. A blocker near the receiver casts a narrow one,
				 * so the samples stay close together and the edge stays clean;
				 * no blocker at all means the light reaches the surface. */
				float kernel = source_radius;
				bool  blocked = true;
				const bool emitter = rcLights[lightIndex].metadata.x == RC_LIGHT_EMISSIVE;
				/* An emitter that is not flat is not its own blocker (RC_EmissiveRayReach). */
				const float search = directional ? distance : max (min (distance - source_radius,
					emitter ? RC_EmissiveRayReach (rcLights[lightIndex], lit_at, specularL, distance) : distance), 0.01);
				RCSceneHit blocker;
				if (!RC_SceneTrace (lit_at + normal * 0.05, specularL, 0.01, search, blocker))
					blocked = false;
				else if (!directional)
				{
					const float blocker_distance = max (blocker.distance, 1e-3);
					kernel = source_radius * blocker_distance / max (distance - blocker_distance, blocker_distance * 0.1);
					kernel = clamp (kernel, 0.0, source_radius);
				}
				if (!blocked) specular_visibility = 1.0;
				else if (kernel <= 1e-4) specular_visibility = mix (1.0, 0.0, specular_shadow);
				else
				{
					const vec3 up = abs (specularL.z) < 0.9 ? vec3 (0.0, 0.0, 1.0) : vec3 (1.0, 0.0, 0.0);
					const vec3 tangent = normalize (cross (up, specularL));
					const vec3 bitangent = cross (specularL, tangent);
					const float seed = fract (52.9829189 * fract (dot (gl_FragCoord.xy + vec2 (float (lightIndex) * 17.0),
						vec2 (0.06711056, 0.00583715))));
					int lit = 0;
					for (int i = 0; i < 8; ++i)
					{
						if (i >= samples) break;
						const float u = (float (i) + 0.5) / float (samples);
						const float angle = 6.2831853 * fract (seed + float (i) * 0.61803398875);
						const vec3  across = cos (angle) * tangent + sin (angle) * bitangent;
						vec3  dir = specularL;
						float reach = distance;
						if (directional)
						{
							const float cone = max (rcLighting.shadow_parameters.z, 0.0);
							dir = normalize (specularL + across * (cone * sqrt (u)));
						}
						else
						{
							const vec3 target = source + across * (kernel * sqrt (u));
							dir = normalize (target - lit_at);
							reach = length (target - lit_at);
							if (emitter) reach = RC_EmissiveRayReach (rcLights[lightIndex], lit_at, dir, reach);
						}
						if (reach > 1e-4 && RC_LightVisible (lit_at, side, dir, reach, directional)) ++lit;
					}
					specular_visibility = mix (1.0, float (lit) / float (samples), specular_shadow);
				}
			}
			if (traced) specular += radiance * lobeSpecular * emissive_lift * specular_visibility;
			else
			{
				receiverSpecular += radiance * lobeSpecular * (emissive_lift * unknownWeight);
				receiverSpecularKnown += radiance * lobeSpecular * (emissive_lift * knownWeight);
			}
		}
	}

	/* The lights the record does not name share one visibility: the one the
	 * receivers found, or what the shadowed sum leaves once the named ones
	 * have taken theirs. Without a record that is the shadowed sum over the
	 * unshadowed one, and every sum below scales alike. */
	{
		const float unknownVisibility = RC_LightRecordUnknownVisibility (record, direct, lambertKnown + behindKnown, lambert + behind);
		lambert = lambertKnown + lambert * unknownVisibility;
		behind = behindKnown + behind * unknownVisibility;
		heightLambert = heightKnown + heightLambert * unknownVisibility;
		diffuse = diffuseKnown + diffuse * unknownVisibility;
		receiverSpecular = receiverSpecularKnown + receiverSpecular * unknownVisibility;
	}

	/* The shadowed sum covers both sides of a two-sided receiver: each side
	 * takes the share its unshadowed sum has of the two, which is exact where
	 * one light dominates, as the sun does on a curtain. */
	vec3 response = s.ambient_diffuse, front = direct, back = vec3 (0.0);
	for (int c = 0; c < 3; ++c)
	{
		float both = lambert[c] + behind[c];
		if (abs (both) > 1e-6)
		{
			front[c] = direct[c] * (lambert[c] / both);
			back[c] = direct[c] - front[c];
		}
		if (abs (lambert[c]) > 1e-6) response[c] = clamp (diffuse[c] / lambert[c], 0.0, 4.0);
	}
	/* The visibility the specular lobes take from the receivers: one value
	 * for all three channels. Taken per channel, lights of different colours
	 * gave each channel its own share, and a shaded side turned red or
	 * yellow under a highlight raised by the emissive reflection gain. The
	 * sums are shadowed by now, so this only trims what they overshoot. */
	const vec3 visibilityWeights = vec3 (0.2126, 0.7152, 0.0722);
	const float bothLuminance = dot (lambert + behind, visibilityWeights);
	const float visibility = bothLuminance > 1e-6 ? clamp (dot (direct, visibilityWeights) / bothLuminance, 0.0, 1.0) : 0.0;
	/* The direct sum is split by the unshadowed light sums; the material's
	 * own height then darkens the near side by the share of that light it
	 * occludes. A scalar keeps one light's shadow from colouring another's
	 * and leaves room for Radiance to fill the crevice. */
	const vec3 luminosity = vec3 (0.2126, 0.7152, 0.0722);
	const float lambertLuminance = dot (lambert, luminosity);
	float heightVisibility = 1.0;
	if (abs (lambertLuminance) > 1e-6)
		heightVisibility = clamp (dot (heightLambert, luminosity) / lambertLuminance, 0.0, 1.0);
	const float heightShadow = 1.0 - heightVisibility;
	front *= heightVisibility;
	specular *= heightVisibility;
	receiverSpecular *= heightVisibility;
	vec3 color = front * response + (specular + receiverSpecular * visibility) * specular_gain +
		max (back, vec3 (0.0)) * (s.transmission + s.subsurface);
	/* The far side's ambient light is taken to equal this side's. */
	/* Ambient specular looks along the reflection direction into the
	 * radiance probes rather than at the diffuse irradiance: a lamp's light
	 * then shows on the wall as a soft, blurred reflection. A rough surface
	 * blends that toward the diffuse ambient, as its lobe is wide. */
	vec3 reflected = max (ambient, vec3 (0.0));
	const float reflection_gain = max (rcLighting.ambient_parameters.y, 0.0);
	const float reflection_opacity = clamp (rcLighting.reflection_parameters.x, 0.0, 1.0);
	/* A matte surface has no ambient specular to reflect; its probe gather
	 * would be multiplied away. */
	const float ambient_specular = max (s.ambient_specular.r, max (s.ambient_specular.g, s.ambient_specular.b));
	if (reflection_gain > 0.0 && ambient_specular > 1e-3)
	{
		vec3 probe = vec3 (0.0);
		float probe_coverage = 0.0;
		/* Probe cells are coarse; keep the sample well off the surface so a
		 * wall does not reflect itself and its edges do not halate. */
		const float bias = max (0.5, max (rcLevels[0].origin_spacing.w, 1.0) * 0.1);
		if (RC_SampleRadiance (lit_at + normal * bias, reflection, probe, probe_coverage))
		{
			/* A very bright emitter can make one probe far brighter than the
			 * rest of the room; without a bound its reflection blows out. */
			probe = min (probe, vec3 (8.0));
			const vec3 blurred = mix (probe, reflected, clamp (p.specular_roughness, 0.0, 1.0));
			/* Opacity blends the unresolved probe reflection toward the smooth
			 * ambient, so blocky details fade instead of just dimming. The
			 * coverage does the same where the camera-centered probe grid is
			 * partial, which keeps its cell edges from showing as a seam. */
			reflected = mix (reflected, blurred, reflection_opacity * clamp (probe_coverage, 0.0, 1.0));
		}
	}
	/* A height crease still sees the room's Radiance. The fill is strongest
	 * where the direct light is most occluded, and scales with the material's
	 * ambient response so it does not add light to a black surface. */
	const float radianceFill = 1.0 + heightShadow * max (openpbr.reserved[0][3], 0.0);
	color += occlusion * radianceFill * (max (ambient, vec3 (0.0)) * (s.ambient_diffuse + s.transmission + s.subsurface) +
		(reflected + ray_reflection) * s.ambient_specular * max (openpbr.shading.w, 0.0) * (reflection_gain > 0.0 ? reflection_gain : 1.0) * specular_gain);
	return max (color, vec3 (0.0)) + s.emission;
}

vec3 OpenPBR_ShadeAt (vec3 texel, vec2 uv, vec3 position, vec3 lit_at, vec3 normal, vec3 direct, vec3 ambient, bool twoSided)
{
	return OpenPBR_ShadeAtRecord (texel, uv, position, lit_at, normal, direct, ambient, twoSided, uvec4 (0u));
}

/* Lit where the surface is drawn. */
vec3 OpenPBR_Shade (vec3 texel, vec2 uv, vec3 position, vec3 normal, vec3 direct, vec3 ambient, bool twoSided)
{
	return OpenPBR_ShadeAt (texel, uv, position, position, normal, direct, ambient, twoSided);
}
#endif
