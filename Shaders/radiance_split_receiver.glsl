/* Receiver images for Split Radiance Cascades: the receiver direct pass's own
 * set (radiance_receiver_descriptors.c layouts[1]) bound as RC_RECEIVER_SET.
 * Position and normal are world space at receiver resolution; status 1 marks
 * a valid receiver, and bit 4 records valid indirect light for the filter. */
#ifndef RC_SPLIT_RECEIVER_GLSL
#define RC_SPLIT_RECEIVER_GLSL
layout (set = RC_RECEIVER_SET, binding = 0) uniform sampler2D rcSplitReceiverPosition;
layout (set = RC_RECEIVER_SET, binding = 1) uniform sampler2D rcSplitReceiverNormal;
layout (r32ui, set = RC_RECEIVER_SET, binding = 2) uniform uimage2D rcSplitReceiverStatus;
layout (rgba16f, set = RC_RECEIVER_SET, binding = 3) uniform writeonly image2D rcSplitIndirectOutput;
/* Written by the receiver direct pass before the split passes run. */
layout (rgba16f, set = RC_RECEIVER_SET, binding = 4) uniform readonly image2D rcSplitReceiverDirect;
layout (rgba16f, set = RC_RECEIVER_SET, binding = 5) uniform readonly image2D rcSplitReceiverMinimum;

bool RC_SplitReceiver (ivec2 pixel, out vec3 position, out vec3 normal)
{
	position = vec3 (0.0); normal = vec3 (0.0, 0.0, 1.0);
	if ((imageLoad (rcSplitReceiverStatus, pixel).r & 3u) != 1u) return false;
	position = texelFetch (rcSplitReceiverPosition, pixel, 0).xyz;
	normal = texelFetch (rcSplitReceiverNormal, pixel, 0).xyz;
	float length2 = dot (normal, normal);
	if (!(length2 > 0.25) || any (isnan (position)) || any (isinf (position))) return false;
	normal *= inversesqrt (length2);
	return true;
}
/* One pixel of each ray-stride square traces, rotating every frame. */
uvec2 RC_SplitTracePhase ()
{
	uint stride = max (rcSplit.extent.z, 1u);
	uint phase = rcSplit.extent.w % (stride * stride);
	return uvec2 (phase % stride, phase / stride);
}
bool RC_SplitPixelTraces (ivec2 pixel)
{
	uint stride = max (rcSplit.extent.z, 1u);
	return all (equal (uvec2 (pixel) % stride, RC_SplitTracePhase ()));
}
#ifdef RC_SPLIT_RECEIVER_OUTPUT
void RC_SplitWriteIndirect (ivec2 pixel, vec3 irradiance, bool valid)
{
	imageStore (rcSplitIndirectOutput, pixel, vec4 (valid ? irradiance : vec3 (0.0), valid ? 1.0 : 0.0));
	uint status = imageLoad (rcSplitReceiverStatus, pixel).r;
	imageStore (rcSplitReceiverStatus, pixel, uvec4 (valid ? status | 4u : status & ~4u));
}
#endif
#endif
