/* The engine's mixer with sounds that have places: Quake/snd_mix.c itself,
 * mixing a frame at a time through Quake/snd_spatial.c and Steam Audio, with
 * stand-ins for the rest of the engine. Built only where the SDK is found. */
#include "quakedef.h"
#include "snd_spatial.h"

/* What the mixer asks of the engine. */
client_state_t			cl;
server_t				sv;
server_static_t			svs;
keydest_t				key_dest;
double					host_frametime;
THREAD_LOCAL size_t		thread_stack_alloc_size;
size_t					max_thread_stack_alloc_size = 1 << 20;
channel_t				snd_channels[MAX_CHANNELS];
int						total_channels, soundtime, paintedtime, s_rawend;
portable_samplepair_t	s_rawsamples[MAX_RAW_SAMPLES];
float					snd_channel_gain[MAX_CHANNELS];
byte					snd_channel_placed[MAX_CHANNELS];
byte					snd_channel_began[MAX_CHANNELS];
cvar_t					sfxvolume = {"volume", "1", CVAR_NONE, 1.0f};
cvar_t					sndspeed = {"sndspeed", "44100", CVAR_NONE, 44100.0f};
cvar_t					snd_filterquality = {"snd_filterquality", "5", CVAR_NONE, 5.0f};
cvar_t					snd_pauselooping = {"snd_pauselooping", "0", CVAR_NONE, 0.0f};
cvar_t					snd_waterfx = {"snd_waterfx", "0", CVAR_NONE, 0.0f};
static dma_t			device;
volatile dma_t		   *shm = &device;

void *Mem_Alloc (const size_t size)
{
	return calloc (1, size);
}
void *Mem_AllocNonZero (const size_t size)
{
	return malloc (size);
}
void Mem_Free (const void *ptr)
{
	free ((void *)ptr);
}

/* One sound: noise, 4000 samples of 16 bits, with a loop or without. */
#define LENGTH 4000
static struct
{
	sfxcache_t head;
	short	   more[LENGTH];
} sound;
static sfx_t effect = {"test/noise.wav", NULL};
sfxcache_t	*S_LoadSound (sfx_t *s)
{
	(void)s;
	return &sound.head;
}

#define FRAME  SND_SPATIAL_FRAME
#define PAIRS  8192
static short out[PAIRS * 2];

/* What each ear got between two times. */
static void Heard (int from, int to, double *left, double *right)
{
	*left = *right = 0;
	for (int i = from; i < to; ++i)
	{
		const short *pair = &out[(i & (PAIRS - 1)) * 2];
		*left += (double)pair[0] * pair[0];
		*right += (double)pair[1] * pair[1];
	}
}

static channel_t *Begin (int slot, int looping, int left, int right, float gain, int placed, const float at[3])
{
	channel_t *ch = &snd_channels[slot];
	memset (ch, 0, sizeof (*ch));
	sound.head.loopstart = looping ? 0 : -1;
	ch->sfx = &effect;
	ch->leftvol = left;
	ch->rightvol = right;
	ch->master_vol = 255;
	ch->end = paintedtime + LENGTH;
	if (at) VectorCopy (at, ch->origin);
	snd_channel_gain[slot] = gain;
	snd_channel_placed[slot] = (byte)placed;
	snd_channel_began[slot] = 1;
	return ch;
}

int main (void)
{
	setvbuf (stdout, NULL, _IONBF, 0);
	device.channels = 2;
	device.samples = PAIRS * 2;
	device.samplebits = 16;
	device.speed = 44100;
	device.buffer = (unsigned char *)out;
	sound.head.length = LENGTH;
	sound.head.speed = 44100;
	sound.head.width = 2;
	unsigned seed = 3;
	short	*samples = (short *)sound.head.data;
	for (int i = 0; i < LENGTH; ++i)
	{
		seed = seed * 1664525u + 1013904223u;
		samples[i] = (short)((int)(seed >> 17) - 16384);
	}
	total_channels = NUM_AMBIENTS + MAX_DYNAMIC_CHANNELS;
	const int	slot = NUM_AMBIENTS + 3;
	const float to_right[3] = {0, -300, 0}, origin[3] = {0, 0, 0}, forward[3] = {1, 0, 0}, rightward[3] = {0, -1, 0}, up[3] = {0, 0, 1};
	double		l, r, plain_l, plain_r;

	/* As it always was: a sound as loud in both ears, eight frames' worth of it. */
	channel_t *ch = Begin (slot, 0, 255, 255, 1, 0, NULL);
	S_PaintChannels (8 * FRAME);
	assert (paintedtime == 8 * FRAME && ch->pos == 8 * FRAME && ch->sfx);
	Heard (0, 8 * FRAME, &plain_l, &plain_r);
	assert (plain_l > 1e9 && plain_l == plain_r);

	/* With places: the listener's own sound is in both ears, as loud as it always was to within a hundredth. */
	SndSpatial_Settings (&(snd_spatial_settings_t){1.0f, 0.0f, 0.0254f});
	assert (SndSpatial_Start (44100));
	SndSpatial_Listener (origin, forward, rightward, up);
	int began = paintedtime;
	ch = Begin (slot, 0, 255, 255, 1, 0, NULL);
	S_PaintChannels (began + 8 * FRAME);
	assert (paintedtime == began + 8 * FRAME && ch->pos == 8 * FRAME);
	Heard (began, began + 8 * FRAME, &l, &r);
	printf ("the listener's own sound: %.3f of what it was in each ear\n", l / plain_l);
	assert (l == r && fabs (l / plain_l - 1) < 0.02);

	/* Only whole frames are mixed: what is left over waits. */
	began = paintedtime;
	S_PaintChannels (began + FRAME + 44);
	assert (paintedtime == began + FRAME && ch->pos == 9 * FRAME);
	S_PaintChannels (began + 2 * FRAME - 1);
	assert (paintedtime == began + FRAME);

	/* A sound with a place off to the right is in the right ear, and about as loud in all as it was. */
	began = paintedtime;
	ch = Begin (slot, 1, 60, 255, 1, 1, to_right);
	S_PaintChannels (began + 40 * FRAME);
	assert (paintedtime == began + 40 * FRAME && ch->sfx && !snd_channel_began[slot]);
	Heard (began + 8 * FRAME, began + 16 * FRAME, &l, &r);
	printf ("a sound off to the right: left %.3f, right %.3f of what one ear had\n", l / plain_l, r / plain_l);
	assert (r > 2.5 * l && (l + r) / plain_l > 0.7 && (l + r) / plain_l < 6);
	/* It has a loop and has gone round it: forty frames is more than its length, and it is somewhere within it. */
	assert (ch->pos >= 0 && ch->pos < LENGTH && ch->pos == (40 * FRAME) % LENGTH);

	/* One with no loop stops at its end, in the middle of a frame, and there is silence after. */
	began = paintedtime;
	ch = Begin (slot, 0, 255, 255, 1, 1, to_right);
	S_PaintChannels (began + 24 * FRAME);
	assert (!ch->sfx);
	Heard (began + 18 * FRAME, began + 24 * FRAME, &l, &r);
	assert (l == 0 && r == 0);
	Heard (began, began + 8 * FRAME, &l, &r);
	assert (r > 0);

	/* One that cannot be heard is left where it is. */
	began = paintedtime;
	ch = Begin (slot, 1, 0, 0, 0, 1, to_right);
	S_PaintChannels (began + 4 * FRAME);
	assert (ch->sfx && ch->pos == 0);
	Heard (began, began + 4 * FRAME, &l, &r);
	assert (l == 0 && r == 0);

	/* More sounds at once than are given a place: every one is mixed, the rest as they always were. */
	began = paintedtime;
	for (int i = 0; i < 100; ++i)
		Begin (NUM_AMBIENTS + i, 1, 30, 30, 0.05f, 1, to_right);
	S_PaintChannels (began + 4 * FRAME);
	for (int i = 0; i < 100; ++i)
		assert (snd_channels[NUM_AMBIENTS + i].sfx && snd_channels[NUM_AMBIENTS + i].pos == 4 * FRAME);
	Heard (began, began + 4 * FRAME, &l, &r);
	assert (l > 0 && r > 0);
	int voices;
	SndSpatial_Stats (&voices, NULL, NULL);
	assert (voices == SND_SPATIAL_VOICES);
	for (int i = 0; i < 100; ++i)
		snd_channels[NUM_AMBIENTS + i].sfx = NULL;

	/* An ambience of the place, in the first channels, has no place and is as it always was. */
	began = paintedtime;
	ch = Begin (0, 1, 128, 128, 0, 0, NULL);
	S_PaintChannels (began + 8 * FRAME);
	Heard (began, began + 8 * FRAME, &l, &r);
	assert (l == r && l > 0.2 * plain_l && l < 0.3 * plain_l);
	ch->sfx = NULL;

	/* Turned off again, the mixer is the one it always was, and mixes to the very sample asked for. */
	SndSpatial_Stop ();
	began = paintedtime;
	ch = Begin (slot, 0, 255, 255, 1, 1, to_right);
	S_PaintChannels (began + 300);
	assert (paintedtime == began + 300 && ch->pos == 300);
	puts ("PASS: the mixer with sounds that have places");
	return 0;
}
