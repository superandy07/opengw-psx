/*
 * Sound effects on the SPU (sound.cpp, without the SDL software mixer).
 *
 * tools/make_sfx.py turns the WAVs in sounds/ into sfx.bin: SPU ADPCM, mono, at
 * 22,050 Hz for short sounds and 11,025 Hz for long ones (about 100 and
 * 50 kbit/s). The bank is linked into the EXE and copied into SPU RAM once
 * at startup; after that the SPU mixes all 24 voices in hardware and the CPU
 * only writes a few registers when a sound starts or stops.
 *
 * Voices 0-5 are the looping sounds (fire, thrust, background noise, mayfly
 * buzz, black hole hum, repulsor charge), each turned on or off every frame
 * by the game. Voices 6-23 play one-shots: a free voice if there is one,
 * else the one closest to finishing. Bombs kill dozens of enemies in one
 * frame, so each sound has a minimum gap and a cap on voices.
 */
#include <stdint.h>
#include <psxspu.h>
#include <hwregs_c.h>
#include "game.h"

typedef struct {
	uint32_t offset;
	uint32_t bytes;
	uint16_t rate;
	uint8_t  loop;
	uint16_t volume;
	uint16_t frames;
} SfxInfo;

#define SFX_TABLE
#include "sfx_table.h"

extern const uint8_t sfx_bank[], sfx_bank_end[];

#define BANK_ADDR     0x1010        /* after the capture buffers and dummy */
#define FIRST_ONESHOT LOOP_COUNT
#define VOICES        24

static int     frame;
static int     busy_until[VOICES];  /* one-shot voices: frame it finishes */
static uint8_t voice_sfx[VOICES];
static int     last_start[SFX_COUNT];
static int     loop_sfx[LOOP_COUNT];   /* -1: off */
static int     loop_pitch[LOOP_COUNT];

static void voice_start(int v, int id, int pitch, int vol_l, int vol_r)
{
	const SfxInfo *s = &sfx_info[id];
	SPU_CH_FREQ(v)  = (getSPUSampleRate(s->rate) * pitch) >> 12;
	SPU_CH_ADDR(v)  = getSPUAddr(BANK_ADDR + s->offset);
	SPU_CH_VOL_L(v) = vol_l;
	SPU_CH_VOL_R(v) = vol_r;
	SPU_CH_ADSR1(v) = 0x00ff;      /* instant attack, full sustain */
	SPU_CH_ADSR2(v) = 0x0006;      /* quick release: no click on key off */
	SpuSetKey(1, 1 << v);
}

void sound_init(void)
{
	SpuInit();
	SpuSetTransferMode(SPU_TRANSFER_BY_DMA);
	SpuSetTransferStartAddr(BANK_ADDR);
	SpuWrite((const uint32_t *)sfx_bank, sfx_bank_end - sfx_bank);
	SpuIsTransferCompleted(SPU_TRANSFER_WAIT);
	SpuSetCommonMasterVolume(0x3fff, 0x3fff);

	for (int i = 0; i < LOOP_COUNT; i++)
		loop_sfx[i] = -1;
	for (int i = 0; i < SFX_COUNT; i++)
		last_start[i] = -100;
}

/* For the emulator test: voices sounding now (read back from the SPU's
 * envelope levels), the most at once, and one-shots started. */
struct { int now, peak, started; } sound_stats;

/* Called once a frame. */
void sound_update(void)
{
	frame++;

	/* One-shots that just finished sit on their silent loop block: key
	 * them off so their envelope drops and they read as free. */
	uint32_t done = 0;
	for (int v = FIRST_ONESHOT; v < VOICES; v++)
		if (busy_until[v] == frame)
			done |= 1 << v;
	if (done)
		SpuSetKey(0, done);

	int n = 0;
	for (int v = 0; v < VOICES; v++)
		n += SPU_CH_ADSR_VOL(v) != 0;
	sound_stats.now = n;
	if (n > sound_stats.peak)
		sound_stats.peak = n;
}

/* Pan from the sound's distance left or right of the ship: at most 3:1. */
static void pan(int x, int vol, int *l, int *r)
{
	int p = clampi((x - player.x) / 80, -F(.5), F(.5));   /* full at 40 units */
	*l = (vol * (ONE - p)) >> FX;
	*r = (vol * (ONE + p)) >> FX;
	if (*l > 0x3fff) *l = 0x3fff;
	if (*r > 0x3fff) *r = 0x3fff;
}

int sound_mute;

static void play(int id, int vol_l, int vol_r)
{
	if (sound_mute)
		return;

	/* Same sound again within 3 frames adds nothing but noise. */
	if (frame - last_start[id] < 3)
		return;

	/* At most 3 voices on one sound; then restart the oldest of them. */
	int same = 0, oldest = -1, best = -1;
	for (int v = FIRST_ONESHOT; v < VOICES; v++) {
		if (busy_until[v] <= frame) {
			if (best < 0)
				best = v;
			continue;
		}
		if (voice_sfx[v] == id) {
			same++;
			if (oldest < 0 || busy_until[v] < busy_until[oldest])
				oldest = v;
		}
	}
	if (same >= 3)
		best = oldest;
	if (best < 0) {
		/* All busy: take the voice closest to finishing. */
		best = FIRST_ONESHOT;
		for (int v = FIRST_ONESHOT + 1; v < VOICES; v++)
			if (busy_until[v] < busy_until[best])
				best = v;
	}

	last_start[id] = frame;
	sound_stats.started++;
	busy_until[best] = frame + sfx_info[id].frames;
	voice_sfx[best] = id;
	voice_start(best, id, ONE, vol_l, vol_r);
}

void sound_play(int id)
{
	int vol = sfx_info[id].volume;
	play(id, vol, vol);
}

void sound_play_at(int id, int x)
{
	int l, r;
	pan(x, sfx_info[id].volume, &l, &r);
	play(id, l, r);
}

/* Keep a looping sound on (id >= 0) or off (id < 0) on its own voice.
 * pitch is 4.12 fixed point, 1.0 = recorded speed. */
void sound_loop(int slot, int id, int pitch)
{
	if (sound_mute)
		id = -1;
	if (id == loop_sfx[slot]) {
		if (id >= 0 && pitch != loop_pitch[slot]) {
			SPU_CH_FREQ(slot) = (getSPUSampleRate(sfx_info[id].rate) * pitch) >> 12;
			loop_pitch[slot] = pitch;
		}
		return;
	}
	if (id < 0)
		SpuSetKey(0, 1 << slot);
	else
		voice_start(slot, id, pitch, sfx_info[id].volume, sfx_info[id].volume);
	loop_sfx[slot]   = id;
	loop_pitch[slot] = pitch;
}

void sound_stop_loops(void)
{
	for (int i = 0; i < LOOP_COUNT; i++)
		sound_loop(i, -1, ONE);
}
