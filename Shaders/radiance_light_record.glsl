#ifndef QUIVER_RADIANCE_LIGHT_RECORD_GLSL
#define QUIVER_RADIANCE_LIGHT_RECORD_GLSL
/* What a receiver found out about its lights' shadows, for OpenPBR's light
 * loop. OpenPBR repeats the light loop without shadows and weighs each light's
 * direction and highlight by its share of that unshadowed sum. A light the
 * receivers found blocked must not take a share: a strong one behind a wall
 * otherwise steers the whole response, and where it stops reaching (the plane
 * of an emitter) the surface changes in one line.
 *
 * The record names up to six lights at the receiver and how much of each one
 * gets through. Packed in a uvec4: x, y and z hold two light numbers each,
 * plus one, in 16 bits (0 is an empty slot); w holds a visibility of 0 to 15
 * (for 0 to 1) per slot in bits 0 to 23, bits 24 to 30 the one visibility
 * the receiver found for the lights it does not name (RC_LightRecordUnknown),
 * and bit 31 says the record is there at all. A light the record does not
 * name is unknown: OpenPBR gives all of those that one visibility. Where the
 * record has none it takes what the shadowed sum leaves once the named lights
 * have taken theirs; with no record every light is unknown, and that is what
 * OpenPBR did before records.
 *
 * The receiver's own figure is the one to trust. OpenPBR evaluates its lights
 * at the pixel, the receivers a little away, so a light near a hard edge of
 * its own (a spot's cone) can be in one and not the other: what the shadowed
 * sum leaves then belongs to that light, and given to the unknown ones it let
 * lights behind a wall steer a band along the edge.
 *
 * Which six: those that leave the unnamed lights all lit or all blocked, as
 * far as six can (RC_LightRecordPack), each kind brightest first. A light a
 * record leaves out then either hardly reaches the receiver or gets about the
 * share the record leaves its kind, so records of neighbouring receivers can
 * be blended light by light (RC_LIGHT_RECORD_MERGE), as their shadowed sums
 * are. */
const uint RC_LIGHT_RECORD_SLOTS = 6u;
const uint RC_LIGHT_RECORD_VALID = 0x80000000u;
/* Bits 24 to 30 when the receiver had no unnamed light worth a visibility. */
const uint RC_LIGHT_RECORD_UNKNOWN_NONE = 127u;

/* Visibility the record gives light `index`, or -1 where it names no such light. */
float RC_LightRecordVisibility (uvec4 record, uint index)
{
	const uint key = index + 1u;
	if ((record.w & RC_LIGHT_RECORD_VALID) == 0u || key > 0xffffu) return -1.0;
	const uvec3 low = record.xyz & 0xffffu, high = record.xyz >> 16u;
	const int slot = low.x == key ? 0 : high.x == key ? 1 : low.y == key ? 2 :
		high.y == key ? 3 : low.z == key ? 4 : high.z == key ? 5 : -1;
	return slot < 0 ? -1.0 : float ((record.w >> (uint (slot) * 4u)) & 15u) / 15.0;
}

/* Bits 24 to 30 hold the visibility's square root in 126 steps: fine near
 * none, where many blocked lights times a small error would steer the most. */
uint RC_LightRecordUnknownCode (float visibility) { return uint (round (sqrt (clamp (visibility, 0.0, 1.0)) * 126.0)); }

/* The visibility the receivers found for the lights the record does not name,
 * or -1 where it has none. */
float RC_LightRecordUnknown (uvec4 record)
{
	const uint code = (record.w >> 24u) & 127u;
	if ((record.w & RC_LIGHT_RECORD_VALID) == 0u || code == RC_LIGHT_RECORD_UNKNOWN_NONE) return -1.0;
	const float root = float (code) / 126.0;
	return root * root;
}

/* The one visibility the lights a record does not name share: the record's
 * own where it has one, or else what the shadowed sum `direct` leaves once the
 * named lights have taken `known` (their sum, each light times its own
 * visibility), over `unknown`, the unshadowed sum of the rest. In luminance,
 * so that lights of other colours do not tint the share. */
float RC_LightRecordUnknownVisibility (uvec4 record, vec3 direct, vec3 known, vec3 unknown)
{
	const float recorded = RC_LightRecordUnknown (record);
	if (recorded >= 0.0) return recorded;
	const vec3 weights = vec3 (0.2126, 0.7152, 0.0722);
	const float total = dot (unknown, weights);
	return total > 1e-6 ? clamp ((dot (direct, weights) - dot (known, weights)) / total, 0.0, 1.0) : 0.0;
}

#if RC_LIGHT_RECORD_EXPORT
/* Per invocation, while one receiver sums its lights. The one visibility the
 * unnamed lights share is right only when they are all lit or all blocked, so
 * the six brightest lights are the wrong ones to name once there are more: six
 * blocked lights that outshine a lit one leave it unnamed among more blocked
 * ones, and those steer the response again. The receiver keeps the six lit
 * lights (visibility half or more) that let the most through, in slots 0 to 5,
 * and the six blocked ones that hold back the most, in 6 to 11; the pack names
 * one kind first and then the other, whichever leaves the rest least mixed.
 *
 * A slot holds the light's number plus one in its low 16 bits (0 is empty) and
 * its visibility in the high 16; its share is what the light adds to its kind
 * (irradiance times visibility, or times one minus it), all in the luminance of
 * the light after the receivers' 1/PI. */
const uint RC_LIGHT_RECORD_CANDIDATES = 2u * RC_LIGHT_RECORD_SLOTS;
uint rcRecordSlot[RC_LIGHT_RECORD_CANDIDATES];
float rcRecordShare[RC_LIGHT_RECORD_CANDIDATES];
/* What all the receiver's lights let through and what their shadows hold back. */
float rcRecordLit, rcRecordBlocked;
/* Each kind's slot with the least share (-1 while one is empty): a light that
 * does not beat it costs one comparison, not a walk over the slots. */
float rcRecordLitLeast, rcRecordBlockedLeast;
uint rcRecordLitLeastSlot, rcRecordBlockedLeastSlot;
/* Set by the light evaluation that has no unshadowed output of its own. */
vec3 rcRecordUnshadowed;

float RC_LightRecordSlotVisibility (uint slot) { return float (slot >> 16u) / 65535.0; }
uint RC_LightRecordSlotOf (uint key, float visibility) { return key | (uint (round (clamp (visibility, 0.0, 1.0) * 65535.0)) << 16u); }
/* The part of a light's irradiance that its kind is about. */
float RC_LightRecordKindPart (float visibility) { return max (visibility, 1.0 - visibility); }

void RC_LightRecordReset ()
{
	[[unroll]] for (uint k = 0u; k < RC_LIGHT_RECORD_CANDIDATES; ++k)
	{
		rcRecordSlot[k] = 0u; rcRecordShare[k] = 0.0;
	}
	rcRecordLit = 0.0; rcRecordBlocked = 0.0;
	rcRecordLitLeast = -1.0; rcRecordBlockedLeast = -1.0;
	rcRecordLitLeastSlot = 0u; rcRecordBlockedLeastSlot = RC_LIGHT_RECORD_SLOTS;
	rcRecordUnshadowed = vec3 (0.0);
}

/* Finds each kind's least share again after a slot changed. */
void RC_LightRecordFindLeast ()
{
	rcRecordLitLeast = 3.0e38; rcRecordBlockedLeast = 3.0e38;
	[[unroll]] for (uint k = 0u; k < RC_LIGHT_RECORD_CANDIDATES; ++k)
	{
		const float kept = rcRecordSlot[k] == 0u ? -1.0 : rcRecordShare[k];
		if (k < RC_LIGHT_RECORD_SLOTS) { if (kept < rcRecordLitLeast) { rcRecordLitLeast = kept; rcRecordLitLeastSlot = k; } }
		else if (kept < rcRecordBlockedLeast) { rcRecordBlockedLeast = kept; rcRecordBlockedLeastSlot = k; }
	}
}

/* Keeps the light if it adds more to its kind than the least of that kind kept. */
void RC_LightRecordPut (uint key, float irradiance, float visibility)
{
	if (key == 0u || key > 0xffffu || !(irradiance > 0.0) || isinf (irradiance)) return;
	visibility = clamp (visibility, 0.0, 1.0);
	const bool lit = visibility >= 0.5;
	const float share = irradiance * RC_LightRecordKindPart (visibility);
	if (share <= (lit ? rcRecordLitLeast : rcRecordBlockedLeast)) return;
	const uint slot = lit ? rcRecordLitLeastSlot : rcRecordBlockedLeastSlot;
	[[unroll]] for (uint k = 0u; k < RC_LIGHT_RECORD_CANDIDATES; ++k)
		if (k == slot) { rcRecordSlot[k] = RC_LightRecordSlotOf (key, visibility); rcRecordShare[k] = share; }
	RC_LightRecordFindLeast ();
}

/* unshadowed and value: one light's irradiance before and after its shadow,
 * both before the receivers' 1/PI. Lights the host proved hidden are not
 * noted: OpenPBR leaves those out on its own. */
void RC_LightRecordNote (uint index, vec3 unshadowed, vec3 value)
{
	const vec3 weights = vec3 (0.2126, 0.7152, 0.0722);
	const float total = dot (unshadowed, weights);
	if (!(total > 0.0) || isinf (total)) return;
	const float irradiance = total * 0.3183098861837907, visibility = clamp (dot (value, weights) / total, 0.0, 1.0);
	rcRecordLit += irradiance * visibility; rcRecordBlocked += irradiance * (1.0 - visibility);
	RC_LightRecordPut (index + 1u, irradiance, visibility);
}

/* The soft shadow pass changed one light's share of the direct light by
 * `change` (luminance, after 1/PI). irradiance is that light's unshadowed
 * luminance after 1/PI, for when the record does not hold it; it is then
 * taken to have been fully lit. */
void RC_LightRecordSoften (uint index, float irradiance, float change)
{
	const uint key = index + 1u;
	bool found = false;
	[[unroll]] for (uint k = 0u; k < RC_LIGHT_RECORD_CANDIDATES; ++k)
		if ((rcRecordSlot[k] & 0xffffu) == key && rcRecordShare[k] > 0.0)
		{
			const float before = RC_LightRecordSlotVisibility (rcRecordSlot[k]), kept = rcRecordShare[k] / RC_LightRecordKindPart (before);
			const float after = clamp (before + change / kept, 0.0, 1.0);
			rcRecordSlot[k] = RC_LightRecordSlotOf (key, after); rcRecordShare[k] = kept * RC_LightRecordKindPart (after);
			found = true;
		}
	if (found) RC_LightRecordFindLeast ();
	else if (irradiance > 0.0) RC_LightRecordPut (key, irradiance, 1.0 + change / irradiance);
	rcRecordLit = max (rcRecordLit + change, 0.0); rcRecordBlocked = max (rcRecordBlocked - change, 0.0);
}

/* How much light the unnamed lights leave mixed: sharing one visibility, their
 * lit and blocked irradiance each take some of the other's place. */
float RC_LightRecordMixed (float lit, float blocked)
{
	lit = max (lit, 0.0); blocked = max (blocked, 0.0);
	return lit + blocked > 0.0 ? lit * blocked / (lit + blocked) : 0.0;
}

/* One kind first, brightest first, then the other in the slots left, in the
 * order that leaves the unnamed lights least mixed. A light under 1/256 of the
 * brightest of its kind is left out: it steers nothing, and in a blend it would
 * only take a brighter one's slot. */
uvec4 RC_LightRecordPack ()
{
	bool lit[RC_LIGHT_RECORD_CANDIDATES], keep[RC_LIGHT_RECORD_CANDIDATES];
	float visibility[RC_LIGHT_RECORD_CANDIDATES];
	uint order[RC_LIGHT_RECORD_CANDIDATES];
	float litMost = 0.0, blockedMost = 0.0;
	[[unroll]] for (uint k = 0u; k < RC_LIGHT_RECORD_CANDIDATES; ++k)
	{
		visibility[k] = RC_LightRecordSlotVisibility (rcRecordSlot[k]);
		lit[k] = visibility[k] >= 0.5;
		const float share = rcRecordSlot[k] == 0u ? 0.0 : rcRecordShare[k];
		if (lit[k]) litMost = max (litMost, share); else blockedMost = max (blockedMost, share);
	}
	uint litCount = 0u, blockedCount = 0u;
	[[unroll]] for (uint k = 0u; k < RC_LIGHT_RECORD_CANDIDATES; ++k)
	{
		keep[k] = rcRecordSlot[k] != 0u && rcRecordShare[k] >= (lit[k] ? litMost : blockedMost) * (1.0 / 256.0);
		if (keep[k]) { if (lit[k]) ++litCount; else ++blockedCount; }
	}
	/* Each kept light's place among its kind, and what naming the lit or the
	 * blocked lights first would take out of the unnamed sums. */
	const uint litFirstCount = min (litCount, RC_LIGHT_RECORD_SLOTS), blockedFirstCount = min (blockedCount, RC_LIGHT_RECORD_SLOTS);
	float litFirstLit = 0.0, litFirstBlocked = 0.0, blockedFirstLit = 0.0, blockedFirstBlocked = 0.0;
	[[unroll]] for (uint k = 0u; k < RC_LIGHT_RECORD_CANDIDATES; ++k)
	{
		order[k] = 0u;
		[[unroll]] for (uint j = 0u; j < RC_LIGHT_RECORD_CANDIDATES; ++j)
			if (j != k && keep[j] && lit[j] == lit[k] && (rcRecordShare[j] > rcRecordShare[k] ||
				(rcRecordShare[j] == rcRecordShare[k] && j < k))) ++order[k];
		if (!keep[k]) continue;
		const float irradiance = rcRecordShare[k] / RC_LightRecordKindPart (visibility[k]);
		const float through = irradiance * visibility[k], held = irradiance - through;
		if ((lit[k] ? order[k] : order[k] + litFirstCount) < RC_LIGHT_RECORD_SLOTS) { litFirstLit += through; litFirstBlocked += held; }
		if ((lit[k] ? order[k] + blockedFirstCount : order[k]) < RC_LIGHT_RECORD_SLOTS) { blockedFirstLit += through; blockedFirstBlocked += held; }
	}
	const bool litFirst = RC_LightRecordMixed (rcRecordLit - litFirstLit, rcRecordBlocked - litFirstBlocked) <=
		RC_LightRecordMixed (rcRecordLit - blockedFirstLit, rcRecordBlocked - blockedFirstBlocked);
	uvec4 record = uvec4 (0u, 0u, 0u, RC_LIGHT_RECORD_VALID);
	/* What the unnamed lights let through of their own light. A share under
	 * 1/4096 of all the light is no visibility to go by. */
	const float namedLit = litFirst ? litFirstLit : blockedFirstLit, namedBlocked = litFirst ? litFirstBlocked : blockedFirstBlocked;
	const float unnamedLit = max (rcRecordLit - namedLit, 0.0), unnamedTotal = unnamedLit + max (rcRecordBlocked - namedBlocked, 0.0);
	record.w |= (unnamedTotal > (rcRecordLit + rcRecordBlocked) * (1.0 / 4096.0) ?
		RC_LightRecordUnknownCode (unnamedLit / unnamedTotal) : RC_LIGHT_RECORD_UNKNOWN_NONE) << 24u;
	[[unroll]] for (uint k = 0u; k < RC_LIGHT_RECORD_CANDIDATES; ++k)
	{
		const uint rank = lit[k] == litFirst ? order[k] : order[k] + (litFirst ? litFirstCount : blockedFirstCount);
		if (!keep[k] || rank >= RC_LIGHT_RECORD_SLOTS) continue;
		const uint key = (rcRecordSlot[k] & 0xffffu) << ((rank & 1u) * 16u);
		if (rank < 2u) record.x |= key; else if (rank < 4u) record.y |= key; else record.z |= key;
		record.w |= uint (round (visibility[k] * 15.0)) << (rank * 4u);
	}
	return record;
}
#endif

#if RC_LIGHT_RECORD_MERGE
/* A pixel blends the records of the receivers its shadowed light is blended
 * from, with the same weights, so that its record agrees with that light. Each
 * light's visibility is averaged over the receivers that name it; one that
 * does not name it hardly reaches it, or leaves it to its unnamed share. When
 * more than six lights come up, those ranked highest in the heaviest records
 * stay. */
uint rcMergeKey[RC_LIGHT_RECORD_SLOTS];
float rcMergePriority[RC_LIGHT_RECORD_SLOTS], rcMergeWeight[RC_LIGHT_RECORD_SLOTS], rcMergeSum[RC_LIGHT_RECORD_SLOTS];
/* The unnamed lights' visibility, over the taps that have one. */
float rcMergeUnknownWeight, rcMergeUnknownSum;
/* Neighbouring receivers mostly name the same lights in the same order: taps
 * like the last are summed per slot and merged as one when one differs. */
uvec3 rcMergePendingKeys;
float rcMergePendingWeight, rcMergePendingSum[RC_LIGHT_RECORD_SLOTS];
bool rcMergeValid;

void RC_LightRecordMergeReset ()
{
	[[unroll]] for (uint k = 0u; k < RC_LIGHT_RECORD_SLOTS; ++k)
	{
		rcMergeKey[k] = 0u; rcMergePriority[k] = 0.0; rcMergeWeight[k] = 0.0; rcMergeSum[k] = 0.0;
	}
	rcMergeUnknownWeight = 0.0; rcMergeUnknownSum = 0.0;
	rcMergePendingKeys = uvec3 (0u); rcMergePendingWeight = 0.0;
	[[unroll]] for (uint rank = 0u; rank < RC_LIGHT_RECORD_SLOTS; ++rank) rcMergePendingSum[rank] = 0.0;
	rcMergeValid = false;
}

/* Merges the taps summed so far, as one tap of their total weight. */
void RC_LightRecordMergeFlush ()
{
	if (!(rcMergePendingWeight > 0.0)) return;
	const float weight = rcMergePendingWeight;
	[[unroll]] for (uint rank = 0u; rank < RC_LIGHT_RECORD_SLOTS; ++rank)
	{
		const uint word = rank < 2u ? rcMergePendingKeys.x : rank < 4u ? rcMergePendingKeys.y : rcMergePendingKeys.z;
		const uint key = (word >> ((rank & 1u) * 16u)) & 0xffffu;
		if (key == 0u) continue;
		const float sum = rcMergePendingSum[rank];
		const float priority = weight * float (RC_LIGHT_RECORD_SLOTS - rank);
		bool found = false;
		uint slot = 0u;
		float least = 3.0e38;
		[[unroll]] for (uint k = 0u; k < RC_LIGHT_RECORD_SLOTS; ++k)
		{
			if (rcMergeKey[k] == key)
			{
				rcMergePriority[k] += priority; rcMergeWeight[k] += weight; rcMergeSum[k] += sum;
				found = true;
			}
			const float held = rcMergeKey[k] == 0u ? -1.0 : rcMergePriority[k];
			if (held < least) { least = held; slot = k; }
		}
		if (found || priority <= least) continue;
		[[unroll]] for (uint k = 0u; k < RC_LIGHT_RECORD_SLOTS; ++k)
			if (k == slot)
			{
				rcMergeKey[k] = key; rcMergePriority[k] = priority; rcMergeWeight[k] = weight; rcMergeSum[k] = sum;
			}
	}
	rcMergePendingWeight = 0.0;
	[[unroll]] for (uint rank = 0u; rank < RC_LIGHT_RECORD_SLOTS; ++rank) rcMergePendingSum[rank] = 0.0;
}

void RC_LightRecordMergeTap (uvec4 record, float weight)
{
	if ((record.w & RC_LIGHT_RECORD_VALID) == 0u || !(weight > 0.0) || isinf (weight)) return;
	rcMergeValid = true;
	const float unknown = RC_LightRecordUnknown (record);
	if (unknown >= 0.0) { rcMergeUnknownWeight += weight; rcMergeUnknownSum += weight * unknown; }
	if (any (notEqual (record.xyz, rcMergePendingKeys))) RC_LightRecordMergeFlush ();
	rcMergePendingKeys = record.xyz; rcMergePendingWeight += weight;
	[[unroll]] for (uint rank = 0u; rank < RC_LIGHT_RECORD_SLOTS; ++rank)
		rcMergePendingSum[rank] += weight * (float ((record.w >> (rank * 4u)) & 15u) / 15.0);
}

/* No record at all when no tap had one. */
uvec4 RC_LightRecordMergePack ()
{
	RC_LightRecordMergeFlush ();
	if (!rcMergeValid) return uvec4 (0u);
	uvec4 record = uvec4 (0u, 0u, 0u, RC_LIGHT_RECORD_VALID | ((rcMergeUnknownWeight > 0.0 ?
		RC_LightRecordUnknownCode (rcMergeUnknownSum / rcMergeUnknownWeight) : RC_LIGHT_RECORD_UNKNOWN_NONE) << 24u));
	[[unroll]] for (uint k = 0u; k < RC_LIGHT_RECORD_SLOTS; ++k)
	{
		if (rcMergeKey[k] == 0u || !(rcMergeWeight[k] > 0.0)) continue;
		const uint key = rcMergeKey[k] << ((k & 1u) * 16u);
		if (k < 2u) record.x |= key; else if (k < 4u) record.y |= key; else record.z |= key;
		record.w |= uint (round (clamp (rcMergeSum[k] / rcMergeWeight[k], 0.0, 1.0) * 15.0)) << (k * 4u);
	}
	return record;
}
#endif
#endif
