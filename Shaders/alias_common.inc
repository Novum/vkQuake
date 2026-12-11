#ifndef ALIAS_ALPHA_TEST
#define ALIAS_ALPHA_TEST 0
#endif
#if RADIANCE_LIGHTING
#include "radiance_highlight.glsl"
#include "radiance_model_normal.glsl"
#endif
#if ALIAS_ALPHA_TEST
#include "cutout.glsl"
#endif

vec4 AliasFragmentColor ()
{
	vec4 result = texture (diffuse_tex, in_texcoord.xy);

	/* Host sets this only for native blended draws without depth writes.
	 * Zero output contributes neither color nor depth and avoids adding a
	 * discard instruction to the ordinary opaque shader variant. */
	if ((ubo.flags & 0x20u) != 0u && result.a == 0.0)
		return vec4(0.0);

#if ALIAS_ALPHA_TEST
	if (!Cutout_Keep (diffuse_tex, in_texcoord.xy, result.a))
		discard;
#endif

#if RC_RECEIVER_MODEL_CULL
	/* The shared prepass can prove a nearer opaque surface hides this model
	 * fragment. The check fails open for the model's own draw, so a shared
	 * triangle edge cannot discard a visible fragment. */
	if (RC_ReceiverOccluded (ivec2(gl_FragCoord.xy), uvec2(push_constants.receiver_token, uint(gl_PrimitiveID) + 1u), gl_FragCoord.z))
		discard;
#endif

	float original_diffuse_tex_a = result.a;
	result.a = 1.0;

#if RADIANCE_LIGHTING
	if ((ubo.flags & 0x2u) != 0u)
		result *= in_color * 2.0f; /* fullbright debug behavior */
	else
	{
		vec3 normal = RC_ModelReceiverNormal (in_world_normal, gl_FrontFacing);
		vec3 indirect = vec3 (0.0);
#if RC_OPENPBR
		/* A transmissive material's receivers are lit on both sides, here as
		 * in the shared prepass. */
		bool two_sided = OpenPBR_Transmissive ();
#else
		bool two_sided = false;
#endif
		/* The weapon in the player's hands is drawn a little in front of the
		 * eye, so near a wall it reaches into it or past it; its light, and
		 * the material's reflections and shadows, are gathered at the eye,
		 * which is always in the open. Only the normal varies across it. */
#if RC_RECEIVER_REUSE
		/* The receiver capture excludes the viewmodel. */
		const vec3 lit_at = in_world_position;
#else
		const bool at_eye = (ubo.flags & 0x40u) != 0u;
		const vec3 lit_at = at_eye ? rcLighting.gi_camera_fade.xyz : in_world_position;
#endif
		float bounce_gain = RC_BounceGain () * RC_IndirectDistanceWeight (lit_at);
		vec3 direct, minimum;
		/* Which lights the receivers found shadowed (radiance_light_record.glsl). */
		uvec4 pbr_record = uvec4 (0u);
#if !RC_RECEIVER_REUSE
		if (at_eye)
		{
			if (bounce_gain > 0.0)
				RC_SampleDiffuseMode (lit_at, normal, rcLighting.receiver_filter.x, indirect);
			RC_EvaluateDirectSided (lit_at, normal, two_sided, direct, minimum);
		}
		else
#endif
		{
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
		if (bounce_gain > 0.0)
		{
#if RC_RECEIVER_REUSE
			if (!reused_indirect && RC_NoteFallback (1u))
#endif
				RC_SampleDiffuseMode (RC_GI_LOOKUP_POINT (in_world_position, normal), normal, rcLighting.receiver_filter.x, indirect);
		}
#if RC_RECEIVER_REUSE
		if (!reused_direct && RC_NoteFallback (2u))
			RC_EvaluateDirectSided (in_world_position, normal, two_sided, direct, minimum);
#else
		/* RC_EvaluateLighting, keeping the direct term for the material. */
		RC_EvaluateDirectSided (in_world_position, normal, two_sided, direct, minimum);
#endif
#endif
		}
		vec3 light = RC_CombineDirectIndirect (direct, minimum, max (indirect * bounce_gain, RC_SkyAmbient (normal)));
#if RC_RECEIVER_REUSE
		/* Debug view: green reused, red direct missed, blue indirect missed, magenta both. */
		if ((rcLighting.counts.w & 64u) != 0u)
			return vec4 ((rcFallbackMask & 2u) != 0u ? 1.0 : 0.0, rcFallbackMask == 0u ? 1.0 : 0.0, (rcFallbackMask & 1u) != 0u ? 1.0 : 0.0, 1.0);
#endif
		/* Quake's viewmodel/player minimums keep them visible in dark areas. */
		float minimum_sum = ((ubo.flags & 0x8u) != 0u) ? 0.72 : (((ubo.flags & 0x10u) != 0u) ? 0.24 : 0.0);
		float deficit = max (0.0, minimum_sum - (light.r + light.g + light.b));
		light += vec3 (deficit / 3.0);
#if RC_OPENPBR
		if (OpenPBR_Enabled ())
		{
			/* The model works in scene-linear radiance; the texture and the
			 * scene target are sRGB-encoded, so convert at the boundaries. */
			vec2 pbr_uv = in_texcoord.xy;
			/* No parallax on a cutout: see world_common.inc. */
			if (ALIAS_ALPHA_TEST == 0 && OpenPBR_HasParallax ())
			{
				pbr_uv = OpenPBR_ParallaxUV (pbr_uv, in_world_position, normal);
				result.rgb = texture (diffuse_tex, pbr_uv).rgb;
			}
			vec3 linear = OpenPBR_ShadeAtRecord (OPBR_SRGBToLinear (result.rgb), pbr_uv, in_world_position, lit_at, normal, direct, light - direct,
				two_sided, pbr_record);
			result.rgb = OPBR_LinearToSRGB (linear);
		}
		else
#endif
		result.rgb *= light;
		if (rcLighting.bounce_parameters.w > 0.0 && rcLighting.bounce_parameters.w < 1.5)
			result.rgb = RC_CompressHighlights (result.rgb, rcLighting.bounce_parameters.z);
	}
#else
	result *= in_color * 2.0f;
#endif

	if ((ubo.flags & 0x1) != 0)
		result += texture (fullbright_tex, in_texcoord.xy);

	result.a = original_diffuse_tex_a * ubo.entalpha;

	float fog = exp (-push_constants.fog_density * push_constants.fog_density * in_fog_frag_coord * in_fog_frag_coord);
	fog = clamp (fog, 0.0, 1.0);
	result.rgb = mix (push_constants.fog_color, result.rgb, fog);

	return result;
}
