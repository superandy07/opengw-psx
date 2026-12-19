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
#include <psxgpu.h>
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

/* For the emulator test: tracks found, track playing, times looped, and
 * where tracks 2 and 3 start (absolute sectors, 75 a second). */
struct { int tracks, current, loops, start[2], play_vblanks; } music_stats;
static int started_at;

static void on_auto_pause(CdlIntrResult r, uint8_t *result)
{
	(void)r;
	(void)result;
	ended = 1;
	music_stats.play_vblanks = VSync(-1) - started_at;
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

static int msf_to_sectors(int m, int s, int f)
{
	return (btoi(m) * 60 + btoi(s)) * 75 + btoi(f);
}

/* GetTD gives a track's start to the second only, so playing from it can
 * begin up to a second early, in the 2-second gap before the music. Seek
 * there and read the drive's position from subchannel Q: inside the gap
 * (index 0) the time relative to the track counts down to where index 1,
 * the music, begins; past it (index 1) it counts up from there. Either way
 * that gives the exact sector. Done once per track at startup. */
static int exact_start(int track)
{
	CdlLOC *loc = &toc[track - 1];
	CdlLOCINFOP q;
	if (!CdControlB(CdlSeekP, loc, 0) || !CdControlB(CdlGetlocP, 0, (uint8_t *)&q))
		return 0;
	if (q.track != loc->track)
		return 0;
	int abs = msf_to_sectors(q.minute, q.second, q.sector);
	int rel = msf_to_sectors(q.track_minute, q.track_second, q.track_sector);
	int start = q.index == 0 ? abs + rel : abs - rel;
	loc->minute = itob(start / 4500);
	loc->second = itob(start / 75 % 60);
	loc->sector = itob(start % 75);
	return start;
}

void music_init(void)
{
	cd_ok = CdInit();
	if (!cd_ok)
		return;
	num_tracks = read_toc();
	music_stats.tracks = num_tracks;
	for (int t = TRACK_GAME; t <= TRACK_MENU && t <= num_tracks; t++)
		music_stats.start[t - TRACK_GAME] = exact_start(t);
	uint8_t mode = CdlModeDA | CdlModeAP;
	CdControlB(CdlSetmode, &mode, 0);
	CdAutoPauseCallback(on_auto_pause);
	SpuSetCommonCDVolume(MUSIC_VOL, MUSIC_VOL);
}

static void start(int track)
{
	ended = 0;
	started_at = VSync(-1);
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
