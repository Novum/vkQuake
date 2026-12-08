#if RADIANCE_LIGHTING
#include "radiance_highlight.glsl"
#endif
#include "cutout.glsl"
vec4 WorldFragmentColor ()
{
	vec4 diffuse = texture (diffuse_tex, in_texcoords.xy);
	if (use_alpha_test && !Cutout_Keep (diffuse_tex, in_texcoords.xy, diffuse.a))
		discard;

	vec3  light;
#if RC_OPENPBR
	/* Direct light and the receiver's normal, kept for an OpenPBR material. */
	vec3 pbr_direct = vec3 (0.0), pbr_normal = vec3 (0.0);
	vec2 pbr_uv = in_texcoords.xy;
	/* Which lights the receivers found shadowed (radiance_light_record.glsl). */
	uvec4 pbr_record = uvec4 (0u);
	bool pbr = false;
#endif

#if RADIANCE_LIGHTING
	/* Raster derivatives give the receiver's geometric normal in world space,
	 * including rotated/moved brush submodels and mesh/task shader paths. */
	/* Quake's lava warp texture is displayed unlit in the classic renderer.
	 * Preserve that appearance without consulting baked lighting while its
	 * fullbright pixels illuminate nearby Radiance receivers. */
	if ((push_constants.instance_base & 0x80000000u) != 0u)
		light = vec3 (1.0);
	else
	{
		vec3 normal = length (in_normal) > 1e-6 ? normalize (in_normal) : RC_WorldSurfaceNormal (in_world_position);
		vec3 indirect = vec3 (0.0);
		float bounce_gain = RC_BounceGain () * RC_IndirectDistanceWeight (in_world_position);
		vec3 direct, minimum;
#if RC_RECEIVER_FULL_LIGHT
		RC_ReceiverFullLight (ivec2(gl_FragCoord.xy), indirect, direct, minimum);
#if RC_OPENPBR
		pbr_record = RC_ReceiverFullRecord (ivec2(gl_FragCoord.xy));
#endif
#else
#if RC_RECEIVER_REUSE
		bool reused_indirect, reused_direct;
		RC_ReceiverLighting (ivec2(gl_FragCoord.xy), uvec2(push_constants.receiver_token, uint(gl_PrimitiveID) + 1u), in_world_position, normal,
			bounce_gain > 0.0, indirect, reused_indirect, direct, minimum, reused_direct);
#endif
		if (bounce_gain > 0.0) {
#if RC_RECEIVER_REUSE
			if (!reused_indirect && RC_NoteFallback (1u))
#endif
#if RC_RECEIVER_TEXTURE_FILTER && !RC_RECEIVER_GAUSSIAN_FALLBACK
				RC_SampleDiffuse (RC_GI_LOOKUP_POINT (in_world_position, normal), normal, indirect);
#else
				RC_SampleDiffuseMode (RC_GI_LOOKUP_POINT (in_world_position, normal), normal, rcLighting.receiver_filter.x, indirect);
#endif
		}
#if RC_RECEIVER_REUSE
		if (!reused_direct && RC_NoteFallback (2u))
#endif
			RC_EvaluateDirectComponents (in_world_position, normal, direct, minimum);
#endif
		light = RC_CombineDirectIndirect (direct, minimum, max (indirect * bounce_gain, RC_SkyAmbient (normal)));
#if RC_OPENPBR
		pbr = OpenPBR_Enabled (); pbr_direct = direct; pbr_normal = normal;
		/* A cutout's holes are cut where the surface is, not where the
		 * parallax would move the picture: its height field falls away into
		 * the holes, and marching it there paints hole colours on the edges. */
		if (pbr && !use_alpha_test && OpenPBR_HasParallax ())
		{
			pbr_uv = OpenPBR_ParallaxUV (pbr_uv, in_world_position, normal);
			diffuse = texture (diffuse_tex, pbr_uv);
		}
#endif
#if RC_RECEIVER_REUSE
		/* Debug view: green reused, red direct missed, blue indirect missed, magenta both. */
		if ((rcLighting.counts.w & 64u) != 0u)
			return vec4 ((rcFallbackMask & 2u) != 0u ? 1.0 : 0.0, rcFallbackMask == 0u ? 1.0 : 0.0, (rcFallbackMask & 1u) != 0u ? 1.0 : 0.0, 1.0);
#endif
	}
	/* Renderer sets this only for the single-player fullbright debug mode. */
	if ((rcLighting.counts.w & 2u) != 0u) light = vec3 (1.0);
#else
	float lm_multiplier = scaled_lm ? 8.0f : 2.0f;
	if (quantize_lm)
	{
		ivec2 lm_size = ivec2 (LMBLOCK_WIDTH, LMBLOCK_HEIGHT);
		vec2  uv_exp = (floor ((lm_size * 16) * in_texcoords.zw) + 0.5) / (lm_size * 16);
		light = texture (lightmap_tex, uv_exp).rgb * lm_multiplier;
	}
	else
		light = texture (lightmap_tex, in_texcoords.zw).rgb * lm_multiplier;
#endif

	vec4 frag_color;
#if RADIANCE_LIGHTING
	frag_color.a = 1.0;
#endif
#if RC_OPENPBR
	if (pbr && (rcLighting.counts.w & 2u) == 0u)
	{
		/* A brush face is lit on its front only: what its material lets through
		 * is ambient light. The model works in scene-linear radiance; the base
		 * colour texture and the scene target are sRGB-encoded, so convert at
		 * the boundaries. */
		vec3 linear = OpenPBR_ShadeAtRecord (OPBR_SRGBToLinear (diffuse.rgb), pbr_uv, in_world_position, in_world_position, pbr_normal, pbr_direct,
			light - pbr_direct, false, pbr_record);
		frag_color.rgb = OPBR_LinearToSRGB (linear);
	}
	else
#endif
	frag_color.rgb = diffuse.rgb * light.rgb;

#if RADIANCE_LIGHTING
	/* Keep fullbright debug and classic lighting exactly on their old path. */
	if ((push_constants.instance_base & 0x80000000u) == 0u &&
		(rcLighting.counts.w & 2u) == 0u && rcLighting.bounce_parameters.w > 0.0 && rcLighting.bounce_parameters.w < 1.5)
		frag_color.rgb = RC_CompressHighlights (frag_color.rgb, rcLighting.bounce_parameters.z);
#endif

	if (use_fullbright)
	{
		vec3 fullbright = texture (fullbright_tex, in_texcoords.xy).rgb;
		frag_color.rgb += fullbright;
	}

	float fog = exp (-push_constants.fog_density * push_constants.fog_density * in_fog_frag_coord * in_fog_frag_coord);
	fog = clamp (fog, 0.0, 1.0);
	frag_color.rgb = mix (push_constants.fog_color, frag_color.rgb, fog);

	if (use_alpha_blend)
		frag_color.a = push_constants.alpha;

	return frag_color;
}
