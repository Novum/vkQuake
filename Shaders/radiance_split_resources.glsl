/* Split Radiance Cascades resources (set RC_SPLIT_SET) and push constants.
 * Include after radiance_split_common.glsl. Capacities are fixed and must
 * match radiance_split.h. Per cascade n, probes start at rcSplitProbeBase[n]
 * and direction records at rcSplitRecordBase[n] + probe * directions(n). */
#ifndef RC_SPLIT_RESOURCES_GLSL
#define RC_SPLIT_RESOURCES_GLSL
#ifndef RC_SPLIT_SET
#define RC_SPLIT_SET 0
#endif

const uint RC_SPLIT_SLOTS = 131072u;  /* hash slots per cascade */
const uint rcSplitProbeLimit[4] = uint[4] (32768u, 8192u, 4096u, 1024u);
const uint rcSplitProbeBase[4] = uint[4] (0u, 32768u, 40960u, 45056u);
const uint rcSplitRecordBase[4] = uint[4] (0u, 1048576u, 2097152u, 4194304u);

/* flags: RC_SPLIT_FLAG_* (trace only). */
const uint RC_SPLIT_FLAG_SAMPLED_LIGHTS = 1u; /* one importance-sampled shadow ray per off-screen hit */
const uint RC_SPLIT_FLAG_BOUNCE = 2u;         /* hits add last frame's cascade 0 irradiance */
/* rayCap: most rays a cascade 0 probe traces per frame (0: no cap). */
layout (push_constant) uniform RCSplitPush { uint stage; uint cascade; uint flags; uint rayCap; RCSplitFrame frame; } rcPush;
#define rcSplit rcPush.frame

/* Hash keys (RC_SPLIT_EMPTY when free) and the compacted probe index + 1. */
layout (std430, set = RC_SPLIT_SET, binding = 0) coherent buffer RCSplitKeys { uint rcSplitKeys[]; };
layout (std430, set = RC_SPLIT_SET, binding = 1) buffer RCSplitSlots { uint rcSplitSlotProbe[]; };
/* Per probe: key, parent probe in cascade n + 1 (RC_SPLIT_NONE at the top or
 * when the parent table was full), ray count and first ray index. */
struct RCSplitProbe { uint key; uint parent; uint rays; uint offset; };
layout (std430, set = RC_SPLIT_SET, binding = 2) buffer RCSplitProbes { RCSplitProbe rcSplitProbes[]; };
/* Per probe: rays handed out so far (zeroed every frame). */
layout (std430, set = RC_SPLIT_SET, binding = 3) buffer RCSplitCursors { uint rcSplitCursor[]; };
/* [0..3] probes inserted per cascade, [4] rays handed to top-level probes,
 * [5] probes dropped (table or capacity full). Zeroed every frame. */
layout (std430, set = RC_SPLIT_SET, binding = 4) buffer RCSplitCounters { uint rcSplitCounters[]; };
/* Deposit sums: radiance * RC_SPLIT_FIXED per channel and
 * (transparent deposits << 16) | deposits. Zeroed every frame. */
layout (std430, set = RC_SPLIT_SET, binding = 5) buffer RCSplitDeposits { uvec4 rcSplitDeposit[]; };
/* Merged cone radiance I_n, RGB9_E5 (RC_SPLIT_INVALID_RADIANCE when unknown). */
layout (std430, set = RC_SPLIT_SET, binding = 6) buffer RCSplitMerged { uint rcSplitMerged[]; };
/* Cascade 0 irradiance / PI, RGB9_E5, 6x6 octahedral texels per probe. */
layout (std430, set = RC_SPLIT_SET, binding = 7) buffer RCSplitIrradiance { uint rcSplitIrradiance[]; };
/* Per receiver pixel: cascade 0 probe index + 1 (0: no probe). */
layout (std430, set = RC_SPLIT_SET, binding = 8) buffer RCSplitPixels { uint rcSplitPixelProbe[]; };
/* This frame's camera: world to clip, scene viewport and receiver divisor. */
layout (std430, set = RC_SPLIT_SET, binding = 9) readonly buffer RCSplitView
{
	mat4 rcSplitViewProjection;
	vec4 rcSplitViewport;  /* x, y, width, height in full-resolution pixels */
	vec4 rcSplitDivisor;   /* x: receiver divisor */
	/* The previous recorded frame's camera position and base spacing (w = 0:
	 * no previous frame) and its LOD reach in cells (x), for keys of the
	 * previous cascade 0 table below. */
	vec4 rcSplitPreviousCameraSpacing;
	vec4 rcSplitPreviousLengths; /* x: LOD reach in cells; y: history kept (RC_SplitHistory) */
};
/* Copies of the previous frame's cascade 0 hash table and irradiance, made
 * after its shading pass, for multiple bounces. */
layout (std430, set = RC_SPLIT_SET, binding = 10) readonly buffer RCSplitPreviousKeys { uint rcSplitPreviousKeys[]; };
layout (std430, set = RC_SPLIT_SET, binding = 11) readonly buffer RCSplitPreviousSlots { uint rcSplitPreviousSlotProbe[]; };
layout (std430, set = RC_SPLIT_SET, binding = 12) readonly buffer RCSplitPreviousIrradiance { uint rcSplitPreviousIrradiance[]; };
/* Per cascade 0 probe: index + 1 (0: none) of the 27 probes at cell offsets
 * -1..1, entry (x + 1) + 3 (y + 1) + 9 (z + 1). Shading looks up only its own
 * probe's key and takes its trilinear neighbours from here. */
const uint RC_SPLIT_NEIGHBOURHOOD = 27u;
layout (std430, set = RC_SPLIT_SET, binding = 13) buffer RCSplitNeighbourTable { uint rcSplitNeighbourTable[]; };
/* A copy of the previous frame's cascade 0 merged radiance, made with the
 * table above, which RC_SplitHistory carries into this frame's. */
layout (std430, set = RC_SPLIT_SET, binding = 14) readonly buffer RCSplitPreviousMerged { uint rcSplitPreviousMerged[]; };

const float RC_SPLIT_FIXED = 4096.0;
const float RC_SPLIT_DEPOSIT_MAX = 4096.0;

/* Probe index + 1 for a key already compacted this frame, or 0. */
uint RC_SplitFind (uint cascade, uint key)
{
	if (key == RC_SPLIT_EMPTY) return 0u;
	uint slot = RC_SplitHash (key) & (RC_SPLIT_SLOTS - 1u);
	for (uint i = 0u; i < 32u; ++i, slot = (slot + 1u) & (RC_SPLIT_SLOTS - 1u))
	{
		uint stored = rcSplitKeys[cascade * RC_SPLIT_SLOTS + slot];
		if (stored == key) return rcSplitSlotProbe[cascade * RC_SPLIT_SLOTS + slot];
		if (stored == RC_SPLIT_EMPTY) return 0u;
	}
	return 0u;
}
/* Insert a key; false only when its probe window is full. */
bool RC_SplitInsert (uint cascade, uint key)
{
	if (key == RC_SPLIT_EMPTY) return false;
	uint slot = RC_SplitHash (key) & (RC_SPLIT_SLOTS - 1u);
	for (uint i = 0u; i < 32u; ++i, slot = (slot + 1u) & (RC_SPLIT_SLOTS - 1u))
	{
		uint previous = atomicCompSwap (rcSplitKeys[cascade * RC_SPLIT_SLOTS + slot], RC_SPLIT_EMPTY, key);
		if (previous == RC_SPLIT_EMPTY || previous == key) return true;
	}
	return false;
}
uint RC_SplitRecord (uint cascade, uint probe, uint direction)
{
	return rcSplitRecordBase[cascade] + probe * RC_SplitDirections (cascade) + direction;
}
/* Linear invocation index of a 64-lane 1D stage dispatched as (min (groups,
 * 1024), rows). Group indices, not gl_WorkGroupSize: this file is included
 * before the shaders declare their local size, and gl_WorkGroupSize read
 * before that declaration is 1. */
uint RC_SplitInvocation () { return (gl_WorkGroupID.y * gl_NumWorkGroups.x + gl_WorkGroupID.x) * 64u + gl_LocalInvocationIndex; }
uint RC_SplitProbeCount (uint cascade) { return min (rcSplitCounters[cascade], rcSplitProbeLimit[cascade]); }

/* The previous recorded frame, for keys of its cascade 0 table. */
RCSplitFrame RC_SplitPreviousFrame ()
{
	RCSplitFrame previous = rcSplit;
	previous.camera_spacing = rcSplitPreviousCameraSpacing;
	previous.lengths.z = rcSplitPreviousLengths.x;
	return previous;
}

/* Last frame's cascade 0 probe index + 1 for a key of its table, or 0. */
uint RC_SplitFindPrevious (uint key)
{
	if (key == RC_SPLIT_EMPTY) return 0u;
	uint slot = RC_SplitHash (key) & (RC_SPLIT_SLOTS - 1u);
	for (uint i = 0u; i < 32u; ++i, slot = (slot + 1u) & (RC_SPLIT_SLOTS - 1u))
	{
		uint stored = rcSplitPreviousKeys[slot];
		if (stored == key) return rcSplitPreviousSlotProbe[slot];
		if (stored == RC_SPLIT_EMPTY) return 0u;
	}
	return 0u;
}

/* Last frame's probe (index + 1) of the cell and LOD a cascade 0 key names
 * this frame, or 0. Keys count cells from the camera's, so the cell is found
 * again from where it is. A change of spacing leaves no such probe. */
uint RC_SplitPreviousProbe (uint key)
{
	if (!(rcSplitPreviousCameraSpacing.w > 0.0) || rcSplitPreviousCameraSpacing.w != rcSplit.camera_spacing.w) return 0u;
	uint lod = RC_SplitKeyLod (key);
	float spacing = RC_SplitSpacing (rcSplit, 0u, lod);
	vec3 center = RC_SplitCellCenter (rcSplit, RC_SplitKeyCell (key), spacing);
	return RC_SplitFindPrevious (RC_SplitKey (RC_SplitNearestCell (RC_SplitPreviousFrame (), center, spacing), lod));
}
#endif
