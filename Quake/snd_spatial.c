/* Sound as two ears hear it, by Valve's Steam Audio. See snd_spatial.h. */
#include "snd_spatial.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

int SndSpatial_MaterialNamed (const char *name)
{
	static const char *const names[SND_SPATIAL_MATERIALS] = {"generic", "brick", "concrete", "ceramic", "gravel", "carpet", "glass", "plaster", "wood", "metal", "rock", "cloth"};
	for (int i = 0; name && i < SND_SPATIAL_MATERIALS; ++i)
	{
		const char *a = name, *b = names[i];
		while (*a && *b && (*a | 32) == *b)
			++a, ++b;
		if (!*a && !*b) return i;
	}
	return -1;
}

#ifndef USE_STEAM_AUDIO

bool SndSpatial_Available (void)
{
	return false;
}
bool SndSpatial_Start (int rate)
{
	(void)rate;
	return false;
}
void SndSpatial_Stop (void) {}
bool SndSpatial_Running (void)
{
	return false;
}
void SndSpatial_Settings (const snd_spatial_settings_t *settings)
{
	(void)settings;
}
bool SndSpatial_World (const float (*corners)[3], int corner_count, const int (*faces)[3], const unsigned char *materials, int face_count)
{
	(void)corners;
	(void)corner_count;
	(void)faces;
	(void)materials;
	(void)face_count;
	return false;
}
bool SndSpatial_Shape (int shape, const float (*corners)[3], int corner_count, const int (*faces)[3], const unsigned char *materials, int face_count)
{
	(void)shape;
	(void)corners;
	(void)corner_count;
	(void)faces;
	(void)materials;
	(void)face_count;
	return false;
}
bool SndSpatial_MoverPlace (int key, int shape, const float origin[3], const float forward[3], const float left[3], const float up[3])
{
	(void)key;
	(void)shape;
	(void)origin;
	(void)forward;
	(void)left;
	(void)up;
	return false;
}
int SndSpatial_MoversPlaced (void)
{
	return -1;
}
void SndSpatial_Listener (const float origin[3], const float forward[3], const float right[3], const float up[3])
{
	(void)origin;
	(void)forward;
	(void)right;
	(void)up;
}
void SndSpatial_SourceBegan (int slot)
{
	(void)slot;
}
void SndSpatial_Simulate (void) {}
bool SndSpatial_Mix (int slot, const float *mono, const float origin[3], float *left, float *right, float *bus)
{
	(void)slot;
	(void)mono;
	(void)origin;
	(void)left;
	(void)right;
	(void)bus;
	return false;
}
void SndSpatial_Reverb (const float *bus, float *left, float *right)
{
	(void)bus;
	(void)left;
	(void)right;
}
bool SndSpatial_ReverbBegin (void)
{
	return false;
}
void SndSpatial_ReverbWork (void) {}
bool SndSpatial_ReverbWorking (void)
{
	return false;
}
void SndSpatial_Stats (int *voices, float *clear, float ringing[3])
{
	if (voices) *voices = 0;
	if (clear) *clear = 1;
	if (ringing) ringing[0] = ringing[1] = ringing[2] = 0;
}

#else

#include <phonon.h>
#include <stdatomic.h>
#include <stdlib.h>

#define SLOTS 1024
/* A source is as wide as a head, near enough, for what is in its way: a wall's edge hides it by degrees. */
#define SOURCE_RADIUS 0.4f
#define OCCLUSION_SAMPLES 8
/* The room is asked how it rings with this many rays, each off this many walls: with few walls to a ray the ringing is cut
 * off before it has died away, and every room is found to ring half a second whatever it is made of. It is taken to ring no
 * longer than so many seconds, which a bare room of brick would, and for many more. */
#define REVERB_RAYS	   1024
#define REVERB_BOUNCES 64
#define REVERB_SECONDS 2.0f
/* What comes out of the ears' filters is a couple of decibels quieter than what went in, for a sound straight ahead: made up
 * for, so that a sound is about as loud as it always was. */
#define EARS_MAKEUP 1.25f

typedef struct
{
	IPLBinauralEffect ears;
	IPLDirectEffect	  way;
	IPLSource		  source;
	int				  slot;	 /* whose it is, or -1 */
	unsigned		  used;	 /* the frame it was last mixed in */
	bool			  heard; /* mixed since what is in its way was last found */
	bool			  known; /* what is in its way has been found at least once */
	float			  at[3];
	float			  clear, through[3]; /* how much of it is in the clear, and how much each band gets through what is not */
} voice_t;

typedef struct
{
	IPLScene	  scene;
	IPLStaticMesh mesh;
} shape_t;

typedef struct
{
	IPLInstancedMesh mesh;
	int				 key, shape;
	bool			 there, placed; /* it is in the world; it has been placed this round */
	float			 put[12];		/* where, and how turned */
} mover_t;

static struct
{
	bool				   running;
	IPLContext			   context;
	IPLAudioSettings	   audio;
	IPLHRTF				   hrtf;
	IPLScene			   scene;
	IPLStaticMesh		   mesh;
	IPLSimulator		   direct, room;
	IPLSource			   room_source;
	IPLReflectionEffect	   ringing;
	bool				   world;
	shape_t				   shapes[SND_SPATIAL_SHAPES];
	mover_t				   movers[SND_SPATIAL_MOVERS];
	int					   mover_count; /* how many of the first movers have ever been used since the world was given */
	bool				   movers_changed;
	voice_t				   voices[SND_SPATIAL_VOICES];
	short				   voice_of[SLOTS];
	unsigned			   frame;
	snd_spatial_settings_t settings;
	IPLCoordinateSpace3	   listener;
	float				   listener_at[3], forward[3], right[3], up[3];
	/* The room's ringing: found on another thread and left for this one, which takes it up when it next asks for work. */
	atomic_bool				  room_working, room_found;
	bool					  room_known;
	IPLReflectionEffectParams room_rings, room_next;
	float					  rings_for[3];
	float					  last_clear;
	float					  scratch[2][SND_SPATIAL_FRAME], dry[SND_SPATIAL_FRAME], wet[SND_SPATIAL_FRAME];
} sp;

/* The caller's x forward, y left, z up, as Steam Audio's x right, y up, z back; and its units as metres. */
static IPLVector3 Turned (const float v[3])
{
	return (IPLVector3){-v[1], v[2], -v[0]};
}

static IPLVector3 Placed (const float v[3])
{
	return (IPLVector3){-v[1] * sp.settings.unit, v[2] * sp.settings.unit, -v[0] * sp.settings.unit};
}

bool SndSpatial_Available (void)
{
	return true;
}

bool SndSpatial_Running (void)
{
	return sp.running;
}

void SndSpatial_Settings (const snd_spatial_settings_t *settings)
{
	if (!settings) return;
	sp.settings = *settings;
	if (!(sp.settings.unit > 0)) sp.settings.unit = 0.0254f;
	if (!(sp.settings.occlusion >= 0)) sp.settings.occlusion = 0;
	if (sp.settings.occlusion > 1) sp.settings.occlusion = 1;
	if (!(sp.settings.reverb >= 0)) sp.settings.reverb = 0;
	if (sp.settings.reverb > 4) sp.settings.reverb = 4;
}

static void ReleaseVoice (voice_t *voice)
{
	if (voice->source && sp.direct)
	{
		iplSourceRemove (voice->source, sp.direct);
		iplSourceRelease (&voice->source);
	}
	if (voice->ears) iplBinauralEffectRelease (&voice->ears);
	if (voice->way) iplDirectEffectRelease (&voice->way);
	memset (voice, 0, sizeof (*voice));
	voice->slot = -1;
}

static void ReleaseMovers (void);

void SndSpatial_Stop (void)
{
	for (int i = 0; i < SND_SPATIAL_VOICES; ++i)
		ReleaseVoice (&sp.voices[i]);
	if (sp.scene) ReleaseMovers ();
	if (sp.ringing) iplReflectionEffectRelease (&sp.ringing);
	if (sp.room_source)
	{
		if (sp.room) iplSourceRemove (sp.room_source, sp.room);
		iplSourceRelease (&sp.room_source);
	}
	if (sp.room) iplSimulatorRelease (&sp.room);
	if (sp.direct) iplSimulatorRelease (&sp.direct);
	if (sp.mesh) iplStaticMeshRelease (&sp.mesh);
	if (sp.scene) iplSceneRelease (&sp.scene);
	if (sp.hrtf) iplHRTFRelease (&sp.hrtf);
	if (sp.context) iplContextRelease (&sp.context);
	const snd_spatial_settings_t kept = sp.settings;
	memset (&sp, 0, sizeof (sp));
	sp.settings = kept;
}

bool SndSpatial_Start (int rate)
{
	SndSpatial_Stop ();
	if (rate < 8000 || rate > 192000) return false;
	if (!(sp.settings.unit > 0)) SndSpatial_Settings (&(snd_spatial_settings_t){1.0f, 0.3f, 0.0254f});
	for (int i = 0; i < SLOTS; ++i)
		sp.voice_of[i] = -1;
	for (int i = 0; i < SND_SPATIAL_VOICES; ++i)
		sp.voices[i].slot = -1;
	sp.audio = (IPLAudioSettings){rate, SND_SPATIAL_FRAME};
	IPLContextSettings context = {.version = STEAMAUDIO_VERSION};
	if (iplContextCreate (&context, &sp.context) != IPL_STATUS_SUCCESS) goto failed;
	IPLHRTFSettings hrtf = {.type = IPL_HRTFTYPE_DEFAULT, .volume = 1.0f};
	if (iplHRTFCreate (sp.context, &sp.audio, &hrtf, &sp.hrtf) != IPL_STATUS_SUCCESS) goto failed;
	IPLSceneSettings scene = {.type = IPL_SCENETYPE_DEFAULT};
	if (iplSceneCreate (sp.context, &scene, &sp.scene) != IPL_STATUS_SUCCESS) goto failed;
	iplSceneCommit (sp.scene);
	/* Two simulators on the one scene: sources come and go in the first, on this thread, while the second, which has only the
	 * room about the listener in it, may be at its long work on another. */
	IPLSimulationSettings direct = {.flags = IPL_SIMULATIONFLAGS_DIRECT, .sceneType = IPL_SCENETYPE_DEFAULT, .maxNumOcclusionSamples = OCCLUSION_SAMPLES * 2,
		.maxNumSources = SND_SPATIAL_VOICES, .numThreads = 1, .samplingRate = rate, .frameSize = SND_SPATIAL_FRAME};
	if (iplSimulatorCreate (sp.context, &direct, &sp.direct) != IPL_STATUS_SUCCESS) goto failed;
	iplSimulatorSetScene (sp.direct, sp.scene);
	iplSimulatorCommit (sp.direct);
	IPLSimulationSettings room = {.flags = IPL_SIMULATIONFLAGS_REFLECTIONS, .sceneType = IPL_SCENETYPE_DEFAULT, .reflectionType = IPL_REFLECTIONEFFECTTYPE_PARAMETRIC,
		.maxNumRays = REVERB_RAYS, .numDiffuseSamples = 32, .maxDuration = REVERB_SECONDS, .maxOrder = 0, .maxNumSources = 1, .numThreads = 1, .samplingRate = rate,
		.frameSize = SND_SPATIAL_FRAME};
	if (iplSimulatorCreate (sp.context, &room, &sp.room) != IPL_STATUS_SUCCESS) goto failed;
	iplSimulatorSetScene (sp.room, sp.scene);
	IPLSourceSettings room_source = {.flags = IPL_SIMULATIONFLAGS_REFLECTIONS};
	if (iplSourceCreate (sp.room, &room_source, &sp.room_source) != IPL_STATUS_SUCCESS) goto failed;
	iplSourceAdd (sp.room_source, sp.room);
	iplSimulatorCommit (sp.room);
	IPLReflectionEffectSettings ringing = {.type = IPL_REFLECTIONEFFECTTYPE_PARAMETRIC, .irSize = (int)(REVERB_SECONDS * (float)rate), .numChannels = 1};
	if (iplReflectionEffectCreate (sp.context, &sp.audio, &ringing, &sp.ringing) != IPL_STATUS_SUCCESS) goto failed;
	sp.listener = (IPLCoordinateSpace3){{1, 0, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 0}};
	sp.forward[0] = sp.up[2] = 1;
	sp.right[1] = -1;
	sp.last_clear = 1;
	sp.running = true;
	return true;
failed:
	SndSpatial_Stop ();
	return false;
}

/* How much of the low, middle and high notes a face keeps of what falls on it, how much it scatters, and how much it lets
 * through: Steam Audio's own figures for these. */
static const IPLMaterial known_materials[SND_SPATIAL_MATERIALS] = {
	[SND_SPATIAL_GENERIC] = {{0.10f, 0.20f, 0.30f}, 0.05f, {0.100f, 0.050f, 0.030f}},
	[SND_SPATIAL_BRICK] = {{0.03f, 0.04f, 0.07f}, 0.05f, {0.015f, 0.015f, 0.015f}},
	[SND_SPATIAL_CONCRETE] = {{0.05f, 0.07f, 0.08f}, 0.05f, {0.015f, 0.002f, 0.001f}},
	[SND_SPATIAL_CERAMIC] = {{0.01f, 0.02f, 0.02f}, 0.05f, {0.060f, 0.044f, 0.011f}},
	[SND_SPATIAL_GRAVEL] = {{0.60f, 0.70f, 0.80f}, 0.05f, {0.031f, 0.012f, 0.008f}},
	[SND_SPATIAL_CARPET] = {{0.24f, 0.69f, 0.73f}, 0.05f, {0.020f, 0.005f, 0.003f}},
	[SND_SPATIAL_GLASS] = {{0.06f, 0.03f, 0.02f}, 0.05f, {0.060f, 0.044f, 0.011f}},
	[SND_SPATIAL_PLASTER] = {{0.12f, 0.06f, 0.04f}, 0.05f, {0.056f, 0.056f, 0.004f}},
	[SND_SPATIAL_WOOD] = {{0.11f, 0.07f, 0.06f}, 0.05f, {0.070f, 0.014f, 0.005f}},
	[SND_SPATIAL_METAL] = {{0.20f, 0.07f, 0.06f}, 0.05f, {0.200f, 0.025f, 0.010f}},
	[SND_SPATIAL_ROCK] = {{0.13f, 0.20f, 0.24f}, 0.05f, {0.015f, 0.002f, 0.001f}},
	/* Not one of Steam Audio's: a hanging of heavy cloth, by the figures such curtains are given in tables of
	 * absorption, and letting through far more than anything a wall is made of. */
	[SND_SPATIAL_CLOTH] = {{0.15f, 0.45f, 0.65f}, 0.10f, {0.500f, 0.300f, 0.150f}},
};

/* A mesh of the caller's corners and faces in a scene, or none. */
static IPLStaticMesh MeshOf (IPLScene scene, const float (*corners)[3], int corner_count, const int (*faces)[3], const unsigned char *materials, int face_count)
{
	IPLStaticMesh made_mesh = NULL;
	if (!corners || !faces || corner_count < 3 || face_count < 1) return NULL;
	IPLVector3	*placed = malloc ((size_t)corner_count * sizeof (*placed));
	IPLTriangle *made = malloc ((size_t)face_count * sizeof (*made));
	IPLint32	*of = malloc ((size_t)face_count * sizeof (*of));
	if (placed && made && of)
	{
		for (int i = 0; i < corner_count; ++i)
			placed[i] = Placed (corners[i]);
		int count = 0;
		for (int i = 0; i < face_count; ++i)
		{
			const int *f = faces[i];
			if (f[0] < 0 || f[1] < 0 || f[2] < 0 || f[0] >= corner_count || f[1] >= corner_count || f[2] >= corner_count) continue;
			/* Turning the axes about has not turned a face inside out: this is a turn and not a mirror. */
			made[count] = (IPLTriangle){{f[0], f[1], f[2]}};
			of[count++] = materials && materials[i] < SND_SPATIAL_MATERIALS ? materials[i] : SND_SPATIAL_GENERIC;
		}
		IPLStaticMeshSettings mesh = {.numVertices = corner_count, .numTriangles = count, .numMaterials = SND_SPATIAL_MATERIALS, .vertices = placed, .triangles = made,
			.materialIndices = of, .materials = (IPLMaterial *)known_materials};
		if (!count || iplStaticMeshCreate (scene, &mesh, &made_mesh) != IPL_STATUS_SUCCESS) made_mesh = NULL;
	}
	free (placed);
	free (made);
	free (of);
	return made_mesh;
}

/* Every mover and every shape is taken out of the world and let go. */
static void ReleaseMovers (void)
{
	for (int i = 0; i < SND_SPATIAL_MOVERS; ++i)
	{
		mover_t *mover = &sp.movers[i];
		if (mover->mesh)
		{
			if (mover->there) iplInstancedMeshRemove (mover->mesh, sp.scene);
			iplInstancedMeshRelease (&mover->mesh);
		}
	}
	memset (sp.movers, 0, sizeof (sp.movers));
	sp.mover_count = 0;
	for (int i = 0; i < SND_SPATIAL_SHAPES; ++i)
	{
		if (sp.shapes[i].mesh) iplStaticMeshRelease (&sp.shapes[i].mesh);
		if (sp.shapes[i].scene) iplSceneRelease (&sp.shapes[i].scene);
	}
	sp.movers_changed = false;
}

bool SndSpatial_Shape (int shape, const float (*corners)[3], int corner_count, const int (*faces)[3], const unsigned char *materials, int face_count)
{
	if (!sp.running || shape < 0 || shape >= SND_SPATIAL_SHAPES || sp.shapes[shape].scene || atomic_load (&sp.room_working)) return false;
	shape_t			*made = &sp.shapes[shape];
	IPLSceneSettings scene = {.type = IPL_SCENETYPE_DEFAULT};
	if (iplSceneCreate (sp.context, &scene, &made->scene) != IPL_STATUS_SUCCESS) return false;
	made->mesh = MeshOf (made->scene, corners, corner_count, faces, materials, face_count);
	if (!made->mesh)
	{
		iplSceneRelease (&made->scene);
		return false;
	}
	iplStaticMeshAdd (made->mesh, made->scene);
	iplSceneCommit (made->scene);
	return true;
}

bool SndSpatial_MoverPlace (int key, int shape, const float origin[3], const float forward[3], const float left[3], const float up[3])
{
	if (!sp.running || shape < 0 || shape >= SND_SPATIAL_SHAPES || !sp.shapes[shape].scene || !origin || !forward || !left || !up || atomic_load (&sp.room_working)) return false;
	mover_t *mover = NULL, *spare = NULL;
	for (int i = 0; i < sp.mover_count && !mover; ++i)
	{
		if (sp.movers[i].mesh && sp.movers[i].key == key) mover = &sp.movers[i];
		else if (!sp.movers[i].mesh && !spare)
			spare = &sp.movers[i];
	}
	const float put[12] = {origin[0], origin[1], origin[2], forward[0], forward[1], forward[2], left[0], left[1], left[2], up[0], up[1], up[2]};
	if (mover && mover->shape == shape && mover->there && !memcmp (mover->put, put, sizeof (put)))
	{
		mover->placed = true;
		return true;
	}
	/* Where a point of the shape is, in the shape's own space as Steam Audio has it, when the shape is put here and turned so:
	 * its right, its up and its back as they lie in the world, and its origin. */
	const float		   rightward[3] = {-left[0], -left[1], -left[2]}, backward[3] = {-forward[0], -forward[1], -forward[2]};
	const IPLVector3   x = Turned (rightward), y = Turned (up), z = Turned (backward), at = Placed (origin);
	const IPLMatrix4x4 transform = {{{x.x, y.x, z.x, at.x}, {x.y, y.y, z.y, at.y}, {x.z, y.z, z.z, at.z}, {0, 0, 0, 1}}};
	if (mover && mover->shape != shape)
	{
		/* The same number, another shape: it is another thing. */
		if (mover->there) iplInstancedMeshRemove (mover->mesh, sp.scene);
		iplInstancedMeshRelease (&mover->mesh);
		mover->there = false;
	}
	if (!mover)
	{
		mover = spare ? spare : sp.mover_count < SND_SPATIAL_MOVERS ? &sp.movers[sp.mover_count++] : NULL;
		if (!mover) return false;
		memset (mover, 0, sizeof (*mover));
	}
	if (!mover->mesh)
	{
		IPLInstancedMeshSettings settings = {.subScene = sp.shapes[shape].scene, .transform = transform};
		if (iplInstancedMeshCreate (sp.scene, &settings, &mover->mesh) != IPL_STATUS_SUCCESS)
		{
			mover->mesh = NULL;
			return false;
		}
		mover->key = key;
		mover->shape = shape;
	}
	if (!mover->there)
	{
		iplInstancedMeshAdd (mover->mesh, sp.scene);
		mover->there = true;
	}
	iplInstancedMeshUpdateTransform (mover->mesh, sp.scene, transform);
	memcpy (mover->put, put, sizeof (put));
	mover->placed = true;
	sp.movers_changed = true;
	return true;
}

int SndSpatial_MoversPlaced (void)
{
	if (!sp.running || atomic_load (&sp.room_working)) return -1;
	int count = 0;
	for (int i = 0; i < sp.mover_count; ++i)
	{
		mover_t *mover = &sp.movers[i];
		if (!mover->mesh) continue;
		if (!mover->placed)
		{
			/* It was not placed this round: it is gone. */
			if (mover->there) iplInstancedMeshRemove (mover->mesh, sp.scene);
			iplInstancedMeshRelease (&mover->mesh);
			mover->there = false;
			sp.movers_changed = true;
			continue;
		}
		mover->placed = false;
		++count;
	}
	if (sp.movers_changed)
	{
		iplSceneCommit (sp.scene);
		sp.movers_changed = false;
	}
	return count;
}

bool SndSpatial_World (const float (*corners)[3], int corner_count, const int (*faces)[3], const unsigned char *materials, int face_count)
{
	if (!sp.running) return false;
	ReleaseMovers ();
	if (sp.mesh)
	{
		iplStaticMeshRemove (sp.mesh, sp.scene);
		iplStaticMeshRelease (&sp.mesh);
	}
	sp.world = false;
	sp.room_known = false;
	atomic_store (&sp.room_found, false);
	for (int i = 0; i < SND_SPATIAL_VOICES; ++i)
		sp.voices[i].known = false;
	sp.mesh = MeshOf (sp.scene, corners, corner_count, faces, materials, face_count);
	if (sp.mesh)
	{
		iplStaticMeshAdd (sp.mesh, sp.scene);
		sp.world = true;
	}
	iplSceneCommit (sp.scene);
	iplSimulatorSetScene (sp.direct, sp.scene);
	iplSimulatorCommit (sp.direct);
	iplSimulatorSetScene (sp.room, sp.scene);
	iplSimulatorCommit (sp.room);
	if (sp.ringing) iplReflectionEffectReset (sp.ringing);
	return sp.world;
}

void SndSpatial_Listener (const float origin[3], const float forward[3], const float right[3], const float up[3])
{
	if (!sp.running || !origin || !forward || !right || !up) return;
	memcpy (sp.listener_at, origin, sizeof (sp.listener_at));
	memcpy (sp.forward, forward, sizeof (sp.forward));
	memcpy (sp.right, right, sizeof (sp.right));
	memcpy (sp.up, up, sizeof (sp.up));
	sp.listener = (IPLCoordinateSpace3){Turned (right), Turned (up), Turned (forward), Placed (origin)};
}

void SndSpatial_SourceBegan (int slot)
{
	if (!sp.running || slot < 0 || slot >= SLOTS) return;
	const int v = sp.voice_of[slot];
	if (v < 0) return;
	voice_t *voice = &sp.voices[v];
	if (voice->ears) iplBinauralEffectReset (voice->ears);
	if (voice->way) iplDirectEffectReset (voice->way);
	voice->known = false;
	voice->clear = 1;
	voice->through[0] = voice->through[1] = voice->through[2] = 1;
}

/* The voice a slot has, or one for it: a free one, or failing that the one that has gone longest unheard, if it has not been heard this frame. */
static voice_t *VoiceFor (int slot)
{
	if (sp.voice_of[slot] >= 0) return &sp.voices[sp.voice_of[slot]];
	int best = -1;
	for (int i = 0; i < SND_SPATIAL_VOICES; ++i)
	{
		const voice_t *voice = &sp.voices[i];
		if (voice->slot < 0)
		{
			best = i;
			break;
		}
		if (voice->used + 8 < sp.frame && (best < 0 || voice->used < sp.voices[best].used)) best = i;
	}
	if (best < 0) return NULL;
	voice_t *voice = &sp.voices[best];
	if (voice->slot >= 0) sp.voice_of[voice->slot] = -1;
	if (!voice->ears)
	{
		IPLBinauralEffectSettings ears = {.hrtf = sp.hrtf};
		IPLDirectEffectSettings	  way = {.numChannels = 1};
		IPLSourceSettings		  source = {.flags = IPL_SIMULATIONFLAGS_DIRECT};
		if (iplBinauralEffectCreate (sp.context, &sp.audio, &ears, &voice->ears) != IPL_STATUS_SUCCESS ||
			iplDirectEffectCreate (sp.context, &sp.audio, &way, &voice->way) != IPL_STATUS_SUCCESS ||
			iplSourceCreate (sp.direct, &source, &voice->source) != IPL_STATUS_SUCCESS)
		{
			ReleaseVoice (voice);
			return NULL;
		}
		iplSourceAdd (voice->source, sp.direct);
		iplSimulatorCommit (sp.direct);
	}
	else
	{
		iplBinauralEffectReset (voice->ears);
		iplDirectEffectReset (voice->way);
	}
	voice->slot = slot;
	voice->known = voice->heard = false;
	voice->clear = 1;
	voice->through[0] = voice->through[1] = voice->through[2] = 1;
	sp.voice_of[slot] = (short)best;
	return voice;
}

void SndSpatial_Simulate (void)
{
	if (!sp.running) return;
	++sp.frame;
	if (!sp.world || !(sp.settings.occlusion > 0))
	{
		for (int i = 0; i < SND_SPATIAL_VOICES; ++i)
			sp.voices[i].heard = false;
		return;
	}
	IPLSimulationSharedInputs shared = {.listener = sp.listener};
	iplSimulatorSetSharedInputs (sp.direct, IPL_SIMULATIONFLAGS_DIRECT, &shared);
	for (int i = 0; i < SND_SPATIAL_VOICES; ++i)
	{
		voice_t *voice = &sp.voices[i];
		if (!voice->source) continue;
		/* One that is not heard is asked nothing of, and costs nothing. */
		IPLSimulationInputs inputs = {.flags = IPL_SIMULATIONFLAGS_DIRECT};
		if (voice->heard)
		{
			inputs.directFlags = IPL_DIRECTSIMULATIONFLAGS_OCCLUSION | IPL_DIRECTSIMULATIONFLAGS_TRANSMISSION;
			inputs.source = (IPLCoordinateSpace3){{1, 0, 0}, {0, 1, 0}, {0, 0, -1}, Placed (voice->at)};
			inputs.occlusionType = IPL_OCCLUSIONTYPE_VOLUMETRIC;
			inputs.occlusionRadius = SOURCE_RADIUS;
			inputs.numOcclusionSamples = OCCLUSION_SAMPLES;
			inputs.numTransmissionRays = 2;
		}
		iplSourceSetInputs (voice->source, IPL_SIMULATIONFLAGS_DIRECT, &inputs);
	}
	iplSimulatorRunDirect (sp.direct);
	for (int i = 0; i < SND_SPATIAL_VOICES; ++i)
	{
		voice_t *voice = &sp.voices[i];
		if (!voice->source || !voice->heard) continue;
		IPLSimulationOutputs outputs;
		memset (&outputs, 0, sizeof (outputs));
		iplSourceGetOutputs (voice->source, IPL_SIMULATIONFLAGS_DIRECT, &outputs);
		/* It comes into the clear and goes out of it by degrees, but for the first time, when it is where it is found. */
		const float take = voice->known ? 0.35f : 1.0f;
		voice->clear += (outputs.direct.occlusion - voice->clear) * take;
		for (int band = 0; band < 3; ++band)
			voice->through[band] += (outputs.direct.transmission[band] - voice->through[band]) * take;
		voice->known = true;
		voice->heard = false;
		sp.last_clear = voice->clear;
	}
}

bool SndSpatial_Mix (int slot, const float *mono, const float origin[3], float *left, float *right, float *bus)
{
	if (!sp.running || slot < 0 || slot >= SLOTS || !mono || !origin || !left || !right) return false;
	voice_t *voice = VoiceFor (slot);
	if (!voice) return false;
	voice->used = sp.frame;
	voice->heard = true;
	memcpy (voice->at, origin, sizeof (voice->at));

	/* What is in its way: all of it heard where it is in the clear, and of the rest what gets through, the low notes most. */
	const float *in = mono;
	float	   *one[1] = {sp.dry}, *two[2] = {sp.scratch[0], sp.scratch[1]};
	if (sp.world && sp.settings.occlusion > 0 && voice->known)
	{
		IPLDirectEffectParams way = {.flags = IPL_DIRECTEFFECTFLAGS_APPLYOCCLUSION | IPL_DIRECTEFFECTFLAGS_APPLYTRANSMISSION, .transmissionType = IPL_TRANSMISSIONTYPE_FREQDEPENDENT};
		const float			  counts = sp.settings.occlusion;
		way.occlusion = 1.0f - counts * (1.0f - voice->clear);
		for (int band = 0; band < 3; ++band)
			way.transmission[band] = voice->through[band];
		float		  *given[1] = {(float *)mono};
		IPLAudioBuffer from = {1, SND_SPATIAL_FRAME, given}, to = {1, SND_SPATIAL_FRAME, one};
		iplDirectEffectApply (voice->way, &way, &from, &to);
		in = sp.dry;
	}
	if (bus)
		for (int i = 0; i < SND_SPATIAL_FRAME; ++i)
			bus[i] += in[i];

	/* Which way it lies from the head, and so what each ear hears of it. Right at the head it has no way to lie. */
	const float to[3] = {origin[0] - sp.listener_at[0], origin[1] - sp.listener_at[1], origin[2] - sp.listener_at[2]};
	const float far = sqrtf (to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
	IPLBinauralEffectParams ears = {.interpolation = IPL_HRTFINTERPOLATION_BILINEAR, .hrtf = sp.hrtf};
	if (far > 1e-3f)
	{
		ears.direction = (IPLVector3){(to[0] * sp.right[0] + to[1] * sp.right[1] + to[2] * sp.right[2]) / far, (to[0] * sp.up[0] + to[1] * sp.up[1] + to[2] * sp.up[2]) / far,
			-(to[0] * sp.forward[0] + to[1] * sp.forward[1] + to[2] * sp.forward[2]) / far};
		const float near = far * sp.settings.unit / 0.5f;
		ears.spatialBlend = near < 1 ? 0.25f + 0.75f * near : 1.0f;
	}
	else
	{
		ears.direction = (IPLVector3){0, 0, -1};
		ears.spatialBlend = 0;
	}
	float		  *given[1] = {(float *)in};
	IPLAudioBuffer from = {1, SND_SPATIAL_FRAME, given}, out = {2, SND_SPATIAL_FRAME, two};
	iplBinauralEffectApply (voice->ears, &ears, &from, &out);
	for (int i = 0; i < SND_SPATIAL_FRAME; ++i)
	{
		left[i] += sp.scratch[0][i] * EARS_MAKEUP;
		right[i] += sp.scratch[1][i] * EARS_MAKEUP;
	}
	return true;
}

void SndSpatial_Reverb (const float *bus, float *left, float *right)
{
	if (!sp.running || !bus || !left || !right || !sp.ringing || !sp.world || !sp.room_known || !(sp.settings.reverb > 0)) return;
	IPLReflectionEffectParams rings = sp.room_rings;
	rings.type = IPL_REFLECTIONEFFECTTYPE_PARAMETRIC;
	for (int band = 0; band < 3; ++band)
		if (!(rings.reverbTimes[band] < REVERB_SECONDS)) rings.reverbTimes[band] = REVERB_SECONDS;
	rings.numChannels = 1;
	rings.irSize = (int)(REVERB_SECONDS * (float)sp.audio.samplingRate);
	float		  *given[1] = {(float *)bus}, *made[1] = {sp.wet};
	IPLAudioBuffer from = {1, SND_SPATIAL_FRAME, given}, to = {1, SND_SPATIAL_FRAME, made};
	iplReflectionEffectApply (sp.ringing, &rings, &from, &to, NULL);
	for (int i = 0; i < SND_SPATIAL_FRAME; ++i)
	{
		left[i] += sp.wet[i] * sp.settings.reverb;
		right[i] += sp.wet[i] * sp.settings.reverb;
	}
}

bool SndSpatial_ReverbBegin (void)
{
	if (!sp.running || atomic_load (&sp.room_working)) return false;
	if (atomic_exchange (&sp.room_found, false))
	{
		sp.room_rings = sp.room_next;
		for (int band = 0; band < 3; ++band)
			sp.rings_for[band] = sp.room_next.reverbTimes[band];
		sp.room_known = sp.world;
	}
	if (!sp.world || !(sp.settings.reverb > 0)) return false;
	/* The room is that about the listener: a source where the listener is. */
	IPLSimulationInputs inputs = {.flags = IPL_SIMULATIONFLAGS_REFLECTIONS, .source = sp.listener, .reverbScale = {1, 1, 1}};
	iplSourceSetInputs (sp.room_source, IPL_SIMULATIONFLAGS_REFLECTIONS, &inputs);
	IPLSimulationSharedInputs shared = {.listener = sp.listener, .numRays = REVERB_RAYS, .numBounces = REVERB_BOUNCES, .duration = REVERB_SECONDS, .order = 0, .irradianceMinDistance = 1.0f};
	iplSimulatorSetSharedInputs (sp.room, IPL_SIMULATIONFLAGS_REFLECTIONS, &shared);
	atomic_store (&sp.room_working, true);
	return true;
}

void SndSpatial_ReverbWork (void)
{
	if (!atomic_load (&sp.room_working)) return;
	iplSimulatorRunReflections (sp.room);
	IPLSimulationOutputs outputs;
	memset (&outputs, 0, sizeof (outputs));
	iplSourceGetOutputs (sp.room_source, IPL_SIMULATIONFLAGS_REFLECTIONS, &outputs);
	sp.room_next = outputs.reflections;
	atomic_store (&sp.room_found, true);
	atomic_store (&sp.room_working, false);
}

bool SndSpatial_ReverbWorking (void)
{
	return sp.running && atomic_load (&sp.room_working);
}

void SndSpatial_Stats (int *voices, float *clear, float ringing[3])
{
	int count = 0;
	for (int i = 0; i < SND_SPATIAL_VOICES; ++i)
		if (sp.running && sp.voices[i].slot >= 0 && sp.voices[i].used + 8 >= sp.frame) ++count;
	if (voices) *voices = count;
	if (clear) *clear = sp.running ? sp.last_clear : 1;
	if (ringing)
		for (int band = 0; band < 3; ++band)
			ringing[band] = sp.running && sp.room_known ? sp.rings_for[band] : 0;
}

#endif
