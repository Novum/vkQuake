/* The including compute shader selects software or hardware traversal. */
#define RC_TRACE_WRITEONLY 1
#define RC_INDIRECT_BOUNCE 1
#include "radiance_cascades.glsl"
#include "radiance_scene_trace.glsl"
#include "radiance_lookup.glsl"
#include "radiance_lighting.glsl"

layout (local_size_x = 64) in;
layout (push_constant) uniform RCWork { uint level; uint first; uint count; uint flags; } rcWork;

void main ()
{
	uint invocation = gl_GlobalInvocationID.x;
	if (invocation >= rcWork.count || rcWork.level >= RC_LEVELS) return;
	RCCascade c = rcLevels[rcWork.level];
	uint localIndex = rcWork.first + invocation;
	if (localIndex < rcWork.first) return;
	uvec3 cell; uvec2 bin;
	uint index;
	if (!RC_DecodeWork (c, localIndex, rcWork.flags, cell, bin, index)) return;
	vec3 origin = RC_ProbePosition (c, cell);
	/* Every probe also keeps what lookups and merges need to hold its light
	 * out of the rooms behind the walls around it (RC_ReachSlot). Its first
	 * direction's work traces how far it sees along each axis; a miss reaches
	 * past any point a lookup blends it into. A probe inside a wall, or out in
	 * the void, meets the backs of faces more than their fronts: what it
	 * gathers there is no room's light, and it is kept as solid. Its second
	 * direction's work traces to the eight coarser probes it merges from, and
	 * keeps which it can see. Each lane writes only its own components. */
	uint reachSlot = RC_ReachSlot (c, index - (bin.y * c.meta.y + bin.x));
	if (reachSlot != RC_ABSENT && bin == uvec2 (0u, 0u))
	{
		float far = 3.0 * c.origin_spacing.w;
		float reach[6];
		uint backs = 0u, fronts = 0u;
		for (uint axis = 0u; axis < 6u; ++axis)
		{
			vec3 along = vec3 (0.0);
			along[axis >> 1u] = (axis & 1u) != 0u ? -1.0 : 1.0;
			RCSceneHit wall;
			reach[axis] = far;
			if (!RC_SceneTrace (origin, along, 0.0, far, wall)) continue;
			reach[axis] = wall.distance;
			/* Sky and liquid faces come in coincident pairs facing both ways. */
			if ((wall.flags & (RC_SCENE_ORIENTED | RC_SCENE_SKY | RC_SCENE_LIQUID)) != RC_SCENE_ORIENTED) continue;
			if (dot (wall.normal, along) > 0.0) ++backs;
			else ++fronts;
		}
		rcRaw[reachSlot].x = reach[0]; rcRaw[reachSlot].y = reach[1];
		rcRaw[reachSlot].z = reach[2]; rcRaw[reachSlot].w = reach[3];
		rcRaw[reachSlot + 1u].x = reach[4]; rcRaw[reachSlot + 1u].y = reach[5];
		rcRaw[reachSlot + 1u].z = backs > fronts ? 1.0 : 0.0;
	}
	else if (reachSlot != RC_ABSENT && bin == uvec2 (1u, 0u))
	{
		/* The same corners, in the same order, as radiance_merge.comp blends. */
		uint seen = 0u;
		if (rcWork.level + 1u < RC_LEVELS)
		{
			RCCascade coarser = rcLevels[rcWork.level + 1u];
			ivec3 lower = ivec3 (floor ((origin - coarser.origin_spacing.xyz) / coarser.origin_spacing.w - vec3 (0.5)));
			for (uint corner = 0u; corner < 8u; ++corner)
			{
				ivec3 delta = ivec3 (corner & 1u, (corner >> 1u) & 1u, (corner >> 2u) & 1u);
				uvec3 farCell = uvec3 (clamp (lower + delta, ivec3 (0), ivec3 (coarser.meta.x) - ivec3 (1)));
				vec3 toward = RC_ProbePosition (coarser, farCell) - origin;
				float span = length (toward);
				RCSceneHit wall;
				if (span <= 0.001 || !RC_SceneTrace (origin, toward / span, 0.0, span, wall)) seen |= 1u << corner;
			}
		}
		rcRaw[reachSlot + 1u].w = float (seen);
	}
	vec3 direction = RC_Direction (bin, c.meta.y);
	RCSceneHit hit;
	/* The ray is traced from the probe itself, though only its interval is
	 * kept. A coarser interval starts hundreds of units out: past a wall it
	 * starts in the next room, or in the void where the sky is all it meets,
	 * and finer probes on this side would take that light (radiance_merge.comp).
	 * Something before the interval means what lies within it is not what
	 * this side sees there; RC_INTERVAL_BLOCKED marks it unknown. The sky
	 * lies past everything, so sky before the interval is sky within it. */
	bool traced = RC_SceneTrace (origin, direction, 0.0, c.interval.y, hit);
	if (traced && hit.distance < c.interval.x && (hit.flags & RC_SCENE_SKY) == 0u)
	{
		rcRaw[index] = vec4 (0.0, 0.0, 0.0, RC_INTERVAL_BLOCKED);
		rcRawDistance[index] = hit.distance;
	}
	else if (traced)
	{
		rcRaw[index] = vec4 (max (RC_ShadeHit (hit, direction), vec3 (0.0)), 0.0);
		rcRawDistance[index] = hit.distance;
	}
	else if (rcWork.level + 1u == RC_LEVELS)
	{
		/* The outermost interval terminates on the sky/environment. */
		rcRaw[index] = vec4 ((rcLighting.counts.w & 16u) != 0u ? vec3 (0.0) :
			max (RC_SkyRadiance (direction), vec3 (0.0)), 0.0);
		rcRawDistance[index] = RC_NO_HIT;
	}
	else
	{
		rcRaw[index] = vec4 (0.0, 0.0, 0.0, 1.0);
		rcRawDistance[index] = RC_NO_HIT;
	}
	rcRawValid[index] = 1u;
}
