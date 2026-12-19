/*
 * Music as CD audio tracks (Red Book CD-DA, 44.1 kHz 16-bit stereo, the
 * PC game's WAVs unchanged).
 *
 * Track 1 is data, track 2 the in-game loop (musicloop.wav), track 3 the
 * menu loop (menumusicloop.wav), which the PC plays at game over. The drive
 * plays them on its own and the SPU mixes them with the effects, so music
 * costs no CPU or RAM. With auto-pause the drive stops at the end of a track
 * and raises an interrupt; the main loop then starts it again.
 *
 * Booted as a bare EXE, with no disc, CdInit fails and music stays off.
 */
#include <stdint.h>
#include <psxcd.h>
#include <psxspu.h>
#include "game.h"

#define MAX_TRACKS 99           /* the most a CD can hold */

/* The PC mixes music at 0.2 against effects at 0.3 to 0.9. */
#define MUSIC_VOL   0x1c00         /* CD input, 0x7fff = full */
#define PAUSED_VOL  0x0a00

static int      cd_ok;
static int      num_tracks;
static CdlLOC   toc[MAX_TRACKS + 1];
static int      current = -1;     /* playing track, -1 none */
static volatile int ended;

/* For the emulator test: tracks found, track playing, times looped. */
struct { int tracks, current, loops; } music_stats;

static void on_auto_pause(CdlIntrResult r, uint8_t *result)
{
	(void)r;
	(void)result;
	ended = 1;
}

/* Track start times. CdGetToc() came back empty in PCSX-Redux, so ask the
 * drive directly: GetTN for the track count, GetTD for each start. */
static int read_toc(void)
{
	uint8_t r[4];
	if (!CdControlB(CdlGetTN, 0, r))
		return 0;
	int first = btoi(r[1]), last = btoi(r[2]);
	if (first != 1 || last < first || last > MAX_TRACKS)
		return 0;
	for (int t = first; t <= last; t++) {
		uint8_t bcd = itob(t);
		if (!CdControlB(CdlGetTD, &bcd, r))
			return 0;
		toc[t - 1].minute = r[1];
		toc[t - 1].second = r[2];
		toc[t - 1].sector = 0;
		toc[t - 1].track  = bcd;
	}
	return last;
}

void music_init(void)
{
	cd_ok = CdInit();
	if (!cd_ok)
		return;
	num_tracks = read_toc();
	music_stats.tracks = num_tracks;
	uint8_t mode = CdlModeDA | CdlModeAP;
	CdControlB(CdlSetmode, &mode, 0);
	CdAutoPauseCallback(on_auto_pause);
	SpuSetCommonCDVolume(MUSIC_VOL, MUSIC_VOL);
}

static void start(int track)
{
	ended = 0;
	music_stats.current = track;
	CdControl(CdlSetloc, &toc[track - 1], 0);
	CdControl(CdlPlay, 0, 0);
}

/* Play a track on a loop; 0 stops. Does nothing if it's already playing. */
void music_play(int track)
{
	if (!cd_ok || track == current)
		return;
	current = -1;
	if (track <= 0 || track > num_tracks) {
		CdControl(CdlPause, 0, 0);
		return;
	}
	current = track;
	start(track);
}

/* Quieter while the game is paused. */
void music_duck(int on)
{
	if (cd_ok) {
		int v = on ? PAUSED_VOL : MUSIC_VOL;
		SpuSetCommonCDVolume(v, v);
	}
}

/* Once a frame: loop the track when the drive pauses at its end. */
void music_update(void)
{
	if (ended && current > 0) {
		music_stats.loops++;
		start(current);
	}
	music_stats.tracks = num_tracks;
}
